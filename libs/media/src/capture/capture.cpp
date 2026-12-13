#include "capture.h"

#include <gst/app/gstappsink.h>

#include <algorithm>
#include <memory>
#include <new>
#include <utility>

namespace camstream
{

bool Capture::create(MediaDimensions input)
{
    m_input = input;
    m_queue = gst_element_factory_make("queue", "snapshot-queue");
    m_encoder = gst_element_factory_make("jpegenc", "snapshot-encoder");
    m_sink = gst_element_factory_make("appsink", "snapshot-sink");
    if (m_queue == nullptr || m_encoder == nullptr || m_sink == nullptr)
    {
        return false;
    }

    // clang-format off
    g_object_set(m_queue,
            "max-size-buffers", 1U,
            "max-size-bytes", 0U,
            "max-size-time", G_GUINT64_CONSTANT(0),
            "leaky", 2,
            nullptr);
    g_object_set(m_encoder, "quality", 85, "snapshot", FALSE, nullptr);
    g_object_set(m_sink,
            "sync", FALSE,
            "async", FALSE,
            "max-buffers", 1U,
            "drop", TRUE,
            "wait-on-eos", FALSE,
            "enable-last-sample", FALSE,
            nullptr);
    // clang-format on
    return true;
}

bool Capture::attach(GstBin* bin, GstElement* tee)
{
    m_queueAdded = gst_bin_add(bin, m_queue);
    m_encoderAdded = m_queueAdded && gst_bin_add(bin, m_encoder);
    m_sinkAdded = m_encoderAdded && gst_bin_add(bin, m_sink);
    if (!m_sinkAdded || !gst_element_link_many(m_queue, m_encoder, m_sink, nullptr))
    {
        return false;
    }

    m_teePad = gst_element_request_pad_simple(tee, "src_%u");
    GstPad* sink_pad = gst_element_get_static_pad(m_queue, "sink");
    const bool linked = m_teePad != nullptr && sink_pad != nullptr &&
                        gst_pad_link(m_teePad, sink_pad) == GST_PAD_LINK_OK;
    if (sink_pad != nullptr)
    {
        gst_object_unref(sink_pad);
    }
    if (!linked)
    {
        return false;
    }

    m_gatePad = gst_element_get_static_pad(m_queue, "src");
    if (m_gatePad == nullptr)
    {
        return false;
    }
    m_gate = gst_pad_add_probe(m_gatePad, GST_PAD_PROBE_TYPE_BUFFER, admit_frame, this, nullptr);
    if (m_gate == 0U)
    {
        return false;
    }
    GstAppSinkCallbacks callbacks{};
    callbacks.new_sample = [](GstAppSink* sink, gpointer context) noexcept
    {
        std::unique_ptr<GstSample, decltype(&gst_sample_unref)> sample(
                gst_app_sink_try_pull_sample(sink, 0), gst_sample_unref);
        try
        {
            static_cast<Capture*>(context)->finish_job(sample.get());
            return GST_FLOW_OK;
        }
        catch (...)
        {
            return GST_FLOW_ERROR;
        }
    };
    gst_app_sink_set_callbacks(GST_APP_SINK(m_sink), &callbacks, this, nullptr);
    m_callbackInstalled = true;
    return true;
}

void Capture::open_admission()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_open = true;
}

void Capture::close_admission()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_open = false;
    m_condition.notify_all();
}

void Capture::wake() noexcept
{
    m_condition.notify_all();
}

#ifdef CAMSTREAM_PIPELINE_TESTING
bool Capture::request_pending_for_test()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_request != 0U;
}

GstPad* Capture::encoder_output_pad_for_test() const noexcept
{
    return m_encoder != nullptr ? gst_element_get_static_pad(m_encoder, "src") : nullptr;
}
#endif

SnapshotResult Capture::snapshot(GstElement* pipeline,
        std::chrono::steady_clock::time_point deadline, const std::function<bool()>& cancelled,
        const std::atomic<bool>& bus_fault)
{
    using namespace std::chrono_literals;
    SnapshotResult result;
    std::unique_lock<std::mutex> lock(m_mutex);
    if (!m_open)
    {
        result.code = SnapshotCode::InvalidState;
        return result;
    }
    if (bus_fault.load(std::memory_order_acquire))
    {
        result.code = SnapshotCode::PipelineFault;
        return result;
    }
    if (m_job != 0U || m_request != 0U)
    {
        result.code = SnapshotCode::ResourceExhausted;
        return result;
    }

    // Admission samples the same pipeline-clock domain used by camstreamsrc after HAL dequeue.
    // Check the caller before admitting, then recheck at most every 20 ms while waiting.
    const auto interruption = [&]() noexcept
    {
        if (bus_fault.load(std::memory_order_acquire))
        {
            return SnapshotCode::PipelineFault;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return SnapshotCode::Timeout;
        }
        try
        {
            return cancelled && cancelled() ? SnapshotCode::Cancelled : SnapshotCode::Ok;
        }
        catch (...)
        {
            return SnapshotCode::InternalError;
        }
    };
    // The cancellation predicate is supplied by the serialized operation, not a streaming task.
    lock.unlock();
    result.code = interruption();
    lock.lock();
    if (bus_fault.load(std::memory_order_acquire))
    {
        result.code = SnapshotCode::PipelineFault;
    }
    else if (result.code == SnapshotCode::Ok && std::chrono::steady_clock::now() >= deadline)
    {
        result.code = SnapshotCode::Timeout;
    }
    if (result.code != SnapshotCode::Ok)
    {
        return result;
    }
    if (!m_open || m_job != 0U || m_request != 0U)
    {
        result.code = m_open ? SnapshotCode::ResourceExhausted : SnapshotCode::InvalidState;
        return result;
    }
    m_after = gst_element_get_current_running_time(pipeline);
    if (!GST_CLOCK_TIME_IS_VALID(m_after))
    {
        result.code = SnapshotCode::InternalError;
        return result;
    }
    if (++m_nextRequest == 0U)
    {
        ++m_nextRequest;
    }
    m_request = m_nextRequest;

    for (;;)
    {
        m_condition.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + 20ms),
                [&] { return m_result || !m_open || bus_fault.load(std::memory_order_acquire); });
        lock.unlock();
        result.code = interruption();
        lock.lock();
        // Arbitrate against completion under the same lock that publishes m_result.
        if (bus_fault.load(std::memory_order_acquire))
        {
            result.code = SnapshotCode::PipelineFault;
        }
        else if (result.code == SnapshotCode::Ok && std::chrono::steady_clock::now() >= deadline)
        {
            result.code = SnapshotCode::Timeout;
        }
        if (result.code != SnapshotCode::Ok || !m_open)
        {
            if (result.code == SnapshotCode::Ok)
            {
                result.code = SnapshotCode::Cancelled;
            }
            break;
        }
        if (m_result)
        {
            result = std::move(*m_result);
            break;
        }
    }
    m_request = 0U;
    m_result.reset();
    return result;
}

GstPadProbeReturn Capture::admit_frame(GstPad*, GstPadProbeInfo* info, gpointer context) noexcept
{
    auto* capture = static_cast<Capture*>(context);
    GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    const GstClockTime pts = buffer != nullptr ? GST_BUFFER_PTS(buffer) : GST_CLOCK_TIME_NONE;
    try
    {
        std::lock_guard<std::mutex> lock(capture->m_mutex);
        if (capture->m_open && capture->m_request != 0U && capture->m_job == 0U &&
                !capture->m_result && GST_CLOCK_TIME_IS_VALID(pts) && pts > capture->m_after)
        {
            capture->m_job = capture->m_request;
            capture->m_jobPts = pts;
            return GST_PAD_PROBE_OK;
        }
    }
    catch (...)
    {
        // A callback must never unwind through GStreamer.
    }
    return GST_PAD_PROBE_DROP;
}

void Capture::finish_job(GstSample* sample)
{
    GstBuffer* buffer = sample != nullptr ? gst_sample_get_buffer(sample) : nullptr;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_job == 0U)
    {
        return;
    }
    if (buffer == nullptr || GST_BUFFER_PTS(buffer) != m_jobPts)
    {
        // Ambiguous output cannot retire the tracked job. A matching completion or Stop
        // resolves it before another request can use this branch.
        if (m_request == m_job && !m_result)
        {
            m_result.emplace();
            m_condition.notify_all();
        }
        return;
    }

    const auto job = std::exchange(m_job, 0U);
    if (!m_open || job != m_request || m_result)
    {
        return;
    }

    auto& result = m_result.emplace();
    const GstCaps* caps = gst_sample_get_caps(sample);
    const GstStructure* format =
            caps != nullptr && gst_caps_is_fixed(caps) ? gst_caps_get_structure(caps, 0U) : nullptr;
    gint width = 0;
    gint height = 0;
    if (format != nullptr && gst_structure_has_name(format, "image/jpeg") &&
            gst_structure_get_int(format, "width", &width) && width > 0 &&
            gst_structure_get_int(format, "height", &height) && height > 0 &&
            m_input == MediaDimensions{static_cast<std::uint32_t>(width),
                               static_cast<std::uint32_t>(height)})
    {
        const gsize bytes = gst_buffer_get_size(buffer);
        if (bytes > MAX_SNAPSHOT_BYTES)
        {
            result.code = SnapshotCode::ResourceExhausted;
        }
        else if (bytes != 0U)
        {
            try
            {
                result.jpeg.resize(bytes);
                if (gst_buffer_extract(buffer, 0, result.jpeg.data(), bytes) == bytes)
                {
                    result.size = m_input;
                    result.code = SnapshotCode::Ok;
                }
                else
                {
                    result.jpeg.clear();
                }
            }
            catch (const std::bad_alloc&)
            {
                result.code = SnapshotCode::ResourceExhausted;
            }
        }
    }
    m_condition.notify_all();
}

void Capture::detach(GstElement* tee) noexcept
{
    // Called only after pipeline quiescence, including all appsink and queue callbacks.
    if (m_callbackInstalled)
    {
        GstAppSinkCallbacks callbacks{};
        gst_app_sink_set_callbacks(GST_APP_SINK(m_sink), &callbacks, nullptr, nullptr);
        m_callbackInstalled = false;
    }
    if (m_gatePad != nullptr)
    {
        if (m_gate != 0U)
        {
            gst_pad_remove_probe(m_gatePad, m_gate);
        }
        gst_object_unref(m_gatePad);
        m_gatePad = nullptr;
        m_gate = 0U;
    }
    if (m_teePad != nullptr)
    {
        gst_element_release_request_pad(tee, m_teePad);
        gst_object_unref(m_teePad);
        m_teePad = nullptr;
    }
    m_job = 0U;
    m_request = 0U;
    m_result.reset();
}

void Capture::release_unparented_elements() noexcept
{
    if (m_sink != nullptr && !m_sinkAdded)
    {
        gst_object_unref(m_sink);
    }
    if (m_encoder != nullptr && !m_encoderAdded)
    {
        gst_object_unref(m_encoder);
    }
    if (m_queue != nullptr && !m_queueAdded)
    {
        gst_object_unref(m_queue);
    }
    m_queue = m_encoder = m_sink = nullptr;
    m_queueAdded = m_encoderAdded = m_sinkAdded = false;
}

} // namespace camstream

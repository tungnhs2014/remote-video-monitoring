#include "streaming.h"
#include "../scaler/scaler.h"

#include <initializer_list>

namespace camstream
{

namespace
{

constexpr guint rtp_payload_type = 26U;
constexpr guint rtp_mtu = 1200U;
constexpr guint maximum_queued_frames = 2U;
constexpr gint queue_leak_oldest = 2; // GstQueue's downstream leaky value.

bool has_properties(GstElement* element, std::initializer_list<const char*> names)
{
    for (const char* name : names)
    {
        if (g_object_class_find_property(G_OBJECT_GET_CLASS(element), name) == nullptr)
        {
            return false;
        }
    }
    return true;
}

} // namespace

void Streaming::on_handoff(
        GstElement* sink, GstBuffer* buffer, GstPad* pad, gpointer context) noexcept
{
    (void)sink;
    (void)buffer;
    (void)pad;
    auto* streaming = static_cast<Streaming*>(context);
    streaming->m_frames.fetch_add(1U, std::memory_order_relaxed);
}

GstPadProbeReturn Streaming::on_encoded_frame(
        GstPad* pad, GstPadProbeInfo* info, gpointer context) noexcept
{
    (void)pad;
    if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) != 0U)
    {
        auto* streaming = static_cast<Streaming*>(context);
        streaming->m_frames.fetch_add(1U, std::memory_order_relaxed);
    }
    return GST_PAD_PROBE_OK;
}

bool Streaming::create(MediaOutputMode mode, bool scale, bool split, std::string& error)
{
    const bool network = mode == MediaOutputMode::RtpJpeg;
    if (network)
    {
        m_sink = gst_element_factory_make("udpsink", "network-sink");
        m_queue = gst_element_factory_make("queue", "media-queue");
        m_encoder = gst_element_factory_make("jpegenc", "jpeg-encoder");
        m_payloader = gst_element_factory_make("rtpjpegpay", "jpeg-payloader");
        if (scale)
        {
            m_scaler = gst_element_factory_make("videoscale", "output-scaler");
            m_scaleFilter = gst_element_factory_make("capsfilter", "scaled-output-caps");
            if (m_scaler == nullptr || m_scaleFilter == nullptr)
            {
                error = "required scaler videoscale or capsfilter factory unavailable";
                return false;
            }
        }
        return m_sink != nullptr && m_queue != nullptr && m_encoder != nullptr &&
               m_payloader != nullptr;
    }

    m_sink = gst_element_factory_make("fakesink", "local-sink");
    if (split)
    {
        m_queue = gst_element_factory_make("queue", "media-queue");
    }
    return m_sink != nullptr && (!split || m_queue != nullptr);
}

bool Streaming::configure(
        const MediaOutputConfig& output, const MediaVideoMode& expected, std::string& error)
{
    const bool network = output.mode == MediaOutputMode::RtpJpeg;
    if (network)
    {
        if (!has_properties(
                    m_queue, {"max-size-buffers", "max-size-bytes", "max-size-time", "leaky"}) ||
                !has_properties(m_encoder, {"quality"}) ||
                !has_properties(m_payloader, {"pt", "mtu"}) ||
                !has_properties(m_sink, {"host", "port", "sync", "async"}))
        {
            error = "RTP/JPEG element properties unavailable";
            return false;
        }

        // clang-format off
        g_object_set(m_queue,
                "max-size-buffers", maximum_queued_frames,
                "max-size-bytes", 0U,
                "max-size-time", G_GUINT64_CONSTANT(0),
                "leaky", queue_leak_oldest,
                nullptr);
        // clang-format on

        g_object_set(m_encoder, "quality", 85, nullptr);
        g_object_set(m_payloader, "pt", rtp_payload_type, "mtu", rtp_mtu, nullptr);
        if (m_scaler != nullptr && !configure_scaler(m_scaler, m_scaleFilter, expected, error))
        {
            return false;
        }

        // clang-format off
        g_object_set(m_sink,
                "host", output.host.c_str(),
                "port", static_cast<gint>(output.port),
                "sync", FALSE,
                "async", FALSE,
                nullptr);
        // clang-format on
    }
    else
    {
        if (m_queue != nullptr)
        {
            // clang-format off
            g_object_set(m_queue,
                    "max-size-buffers", maximum_queued_frames,
                    "max-size-bytes", 0U,
                    "max-size-time", G_GUINT64_CONSTANT(0),
                    "leaky", queue_leak_oldest,
                    nullptr);
            // clang-format on
        }
        if (!has_properties(m_sink, {"signal-handoffs", "sync"}))
        {
            error = "fakesink properties unavailable";
            return false;
        }

        g_object_set(m_sink, "signal-handoffs", TRUE, "sync", TRUE, nullptr);
        if (g_signal_connect(m_sink, "handoff", G_CALLBACK(on_handoff), this) == 0U)
        {
            error = "fakesink handoff connection failed";
            return false;
        }
    }
    return true;
}

void Streaming::add_to_pipeline(GstBin* bin, bool network, bool source_added)
{
    if (network)
    {
        m_queueAdded = source_added && gst_bin_add(bin, m_queue);
        bool upstream_added = m_queueAdded;
        if (m_scaler != nullptr)
        {
            m_scalerAdded = upstream_added && gst_bin_add(bin, m_scaler);
            m_scaleFilterAdded = m_scalerAdded && gst_bin_add(bin, m_scaleFilter);
            upstream_added = m_scaleFilterAdded;
        }
        m_encoderAdded = upstream_added && gst_bin_add(bin, m_encoder);
        m_payloaderAdded = m_encoderAdded && gst_bin_add(bin, m_payloader);
        m_sinkAdded = m_payloaderAdded && gst_bin_add(bin, m_sink);
    }
    else
    {
        if (m_queue != nullptr)
        {
            m_queueAdded = source_added && gst_bin_add(bin, m_queue);
        }
        m_sinkAdded =
                (m_queue != nullptr ? m_queueAdded : source_added) && gst_bin_add(bin, m_sink);
    }
}

bool Streaming::link(GstElement* source, bool network, GstPad* tee_pad)
{
    if (!m_sinkAdded)
    {
        return false;
    }
    if (tee_pad != nullptr)
    {
        GstPad* sink_pad = gst_element_get_static_pad(m_queue, "sink");
        if (sink_pad == nullptr)
        {
            return false;
        }
        const bool linked = gst_pad_link(tee_pad, sink_pad) == GST_PAD_LINK_OK;
        gst_object_unref(sink_pad);
        if (!linked)
        {
            return false;
        }
        if (!network)
        {
            return gst_element_link(m_queue, m_sink);
        }
        if (m_scaler != nullptr)
        {
            return gst_element_link_many(
                    m_queue, m_scaler, m_scaleFilter, m_encoder, m_payloader, m_sink, nullptr);
        }
        return gst_element_link_many(m_queue, m_encoder, m_payloader, m_sink, nullptr);
    }
    if (network)
    {
        if (m_scaler != nullptr)
        {
            return gst_element_link_many(source, m_queue, m_scaler, m_scaleFilter, m_encoder,
                    m_payloader, m_sink, nullptr);
        }
        return gst_element_link_many(source, m_queue, m_encoder, m_payloader, m_sink, nullptr);
    }
    return gst_element_link(source, m_sink);
}

std::optional<MediaVideoMode> Streaming::negotiated_output() const noexcept
{
    auto* element = m_encoder != nullptr ? m_encoder : m_sink;
    return element != nullptr && frames() != 0U ? negotiated_raw_mode(element) : std::nullopt;
}

bool Streaming::observe_encoded_frames()
{
    m_encodedPad = gst_element_get_static_pad(m_encoder, "src");
    if (m_encodedPad != nullptr)
    {
        m_encodedProbe = gst_pad_add_probe(
                m_encodedPad, GST_PAD_PROBE_TYPE_BUFFER, on_encoded_frame, this, nullptr);
    }
    return m_encodedProbe != 0U;
}

void Streaming::reset_frames() noexcept
{
    m_frames.store(0U, std::memory_order_relaxed);
}

std::uint64_t Streaming::frames() const noexcept
{
    return m_frames.load(std::memory_order_relaxed);
}

void Streaming::remove_observation() noexcept
{
    if (m_encodedPad != nullptr)
    {
        if (m_encodedProbe != 0U)
        {
            gst_pad_remove_probe(m_encodedPad, m_encodedProbe);
        }
        gst_object_unref(m_encodedPad);
        m_encodedPad = nullptr;
        m_encodedProbe = 0U;
    }
}

void Streaming::release_unparented_elements() noexcept
{
    if (m_sink != nullptr && !m_sinkAdded)
    {
        gst_object_unref(m_sink);
    }
    if (m_payloader != nullptr && !m_payloaderAdded)
    {
        gst_object_unref(m_payloader);
    }
    if (m_encoder != nullptr && !m_encoderAdded)
    {
        gst_object_unref(m_encoder);
    }
    if (m_scaleFilter != nullptr && !m_scaleFilterAdded)
    {
        gst_object_unref(m_scaleFilter);
    }
    if (m_scaler != nullptr && !m_scalerAdded)
    {
        gst_object_unref(m_scaler);
    }
    if (m_queue != nullptr && !m_queueAdded)
    {
        gst_object_unref(m_queue);
    }
    m_sink = nullptr;
    m_queue = nullptr;
    m_encoder = nullptr;
    m_payloader = nullptr;
    m_scaler = nullptr;
    m_scaleFilter = nullptr;
    m_sinkAdded = false;
    m_queueAdded = false;
    m_encoderAdded = false;
    m_payloaderAdded = false;
    m_scalerAdded = false;
    m_scaleFilterAdded = false;
}

} // namespace camstream

#include "capture/capture.h"
#include "jpeg_test_decode.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <future>
#include <thread>

namespace
{

using namespace std::chrono_literals;
using camstream::MAX_SNAPSHOT_BYTES;
using camstream::SnapshotCode;
using camstream::SnapshotResult;

enum class OutputAction
{
    Normal,
    Hold,
    Oversize,
    WrongPts
};

struct OutputHook
{
    std::mutex mutex;
    std::condition_variable condition;
    std::atomic<OutputAction> action{OutputAction::Normal};
    std::atomic<unsigned> encoded{0};
    bool held = false;
    bool released = false;

    static GstPadProbeReturn observe(GstPad*, GstPadProbeInfo* info, gpointer context) noexcept
    {
        auto& hook = *static_cast<OutputHook*>(context);
        hook.encoded.fetch_add(1U);
        try
        {
            const auto action = hook.action.load();
            if (action == OutputAction::Hold)
            {
                std::unique_lock<std::mutex> lock(hook.mutex);
                hook.held = true;
                hook.condition.notify_all();
                return hook.condition.wait_for(lock, 2s, [&] { return hook.released; })
                               ? GST_PAD_PROBE_OK
                               : GST_PAD_PROBE_DROP;
            }
            if (action == OutputAction::Oversize || action == OutputAction::WrongPts)
            {
                GstBuffer* old = GST_PAD_PROBE_INFO_BUFFER(info);
                GstBuffer* replacement = gst_buffer_new_allocate(nullptr,
                        action == OutputAction::Oversize ? MAX_SNAPSHOT_BYTES + 1U : 8U, nullptr);
                if (replacement == nullptr)
                {
                    return GST_PAD_PROBE_DROP;
                }
                GST_BUFFER_PTS(replacement) = action == OutputAction::WrongPts
                                                      ? GST_CLOCK_TIME_NONE
                                                      : GST_BUFFER_PTS(old);
                GST_PAD_PROBE_INFO_DATA(info) = replacement;
                gst_buffer_unref(old);
            }
            return GST_PAD_PROBE_OK;
        }
        catch (...)
        {
            return GST_PAD_PROBE_DROP;
        }
    }

    bool wait_held()
    {
        std::unique_lock<std::mutex> lock(mutex);
        return condition.wait_for(lock, 1s, [&] { return held; });
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        condition.notify_all();
    }
};

struct Branch
{
    camstream::Capture capture;
    OutputHook output;
    GstElement* pipeline = nullptr;
    GstElement* source = nullptr;
    GstElement* tee = nullptr;
    GstPad* observed = nullptr;
    gulong probe = 0U;
    std::atomic<bool> fault{false};

    ~Branch()
    {
        capture.close_admission();
        output.release();
        if (pipeline != nullptr)
        {
            (void)gst_element_set_state(pipeline, GST_STATE_NULL);
        }
        if (observed != nullptr)
        {
            if (probe != 0U)
            {
                gst_pad_remove_probe(observed, probe);
            }
            gst_object_unref(observed);
        }
        capture.detach(tee);
        if (source != nullptr)
        {
            gst_object_unref(source);
        }
        if (tee != nullptr)
        {
            gst_object_unref(tee);
        }
        if (pipeline != nullptr)
        {
            gst_object_unref(pipeline);
        }
        capture.release_unparented_elements();
    }

    bool start()
    {
        pipeline = gst_parse_launch("appsrc name=raw is-live=true format=time "
                                    "caps=video/x-raw,format=YUY2,width=64,height=48,"
                                    "framerate=30/1 ! tee name=split",
                nullptr);
        if (pipeline == nullptr)
        {
            return false;
        }
        source = gst_bin_get_by_name(GST_BIN(pipeline), "raw");
        tee = gst_bin_get_by_name(GST_BIN(pipeline), "split");
        if (source == nullptr || tee == nullptr || !capture.create({64U, 48U}) ||
                !capture.attach(GST_BIN(pipeline), tee))
        {
            return false;
        }
        GstElement* encoder = gst_bin_get_by_name(GST_BIN(pipeline), "snapshot-encoder");
        if (encoder == nullptr)
        {
            return false;
        }
        observed = gst_element_get_static_pad(encoder, "src");
        gst_object_unref(encoder);
        if (observed != nullptr)
        {
            probe = gst_pad_add_probe(
                    observed, GST_PAD_PROBE_TYPE_BUFFER, OutputHook::observe, &output, nullptr);
        }
        if (probe == 0U ||
                gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE ||
                gst_element_get_state(pipeline, nullptr, nullptr, GST_SECOND) !=
                        GST_STATE_CHANGE_SUCCESS)
        {
            return false;
        }
        capture.open_admission();
        return true;
    }

    bool push(GstClockTime pts)
    {
        GstBuffer* raw = gst_buffer_new_allocate(nullptr, 64U * 48U * 2U, nullptr);
        if (raw == nullptr)
        {
            return false;
        }
        gst_buffer_memset(raw, 0, 128, 64U * 48U * 2U);
        GST_BUFFER_PTS(raw) = pts;
        GST_BUFFER_DURATION(raw) = GST_SECOND / 30U;
        return gst_app_src_push_buffer(GST_APP_SRC(source), raw) == GST_FLOW_OK;
    }

    bool push_fresh()
    {
        const GstClockTime now = gst_element_get_current_running_time(pipeline);
        return GST_CLOCK_TIME_IS_VALID(now) && push(now);
    }
};

struct RequestSignal
{
    std::mutex mutex;
    std::condition_variable condition;
    unsigned polls = 0U;
    std::atomic<bool> cancelled{false};

    std::future<SnapshotResult> launch(Branch& branch, std::chrono::milliseconds timeout = 1s)
    {
        return std::async(std::launch::async,
                [this, &branch, timeout]
                {
                    return branch.capture.snapshot(
                            branch.pipeline, std::chrono::steady_clock::now() + timeout,
                            [this]
                            {
                                std::lock_guard<std::mutex> lock(mutex);
                                ++polls;
                                condition.notify_all();
                                return cancelled.load();
                            },
                            branch.fault);
                });
    }

    bool admitted()
    {
        std::unique_lock<std::mutex> lock(mutex);
        // The first check is before admission. The second follows the first bounded wait.
        return condition.wait_for(lock, 500ms, [&] { return polls >= 2U; });
    }
};

bool freshness_and_idle()
{
    Branch branch;
    if (!branch.start() || !branch.push(0U))
    {
        return false;
    }
    for (const GstClockTime ineligible : {GstClockTime{0U}, GST_CLOCK_TIME_NONE})
    {
        RequestSignal rejected;
        auto no_image = rejected.launch(branch, 150ms);
        if (!rejected.admitted() || !branch.push(ineligible) ||
                no_image.get().code != SnapshotCode::Timeout || branch.output.encoded.load() != 0U)
        {
            return false;
        }
    }
    RequestSignal request;
    auto future = request.launch(branch);
    if (!request.admitted() || !branch.push_fresh())
    {
        return false;
    }
    const auto result = future.get();
    return branch.output.encoded.load() == 1U && result.code == SnapshotCode::Ok &&
           decode_jpeg(result.jpeg.data(), result.jpeg.size(), 64, 48);
}

bool late_completion(bool cancel)
{
    Branch branch;
    if (!branch.start())
    {
        return false;
    }
    branch.output.action.store(OutputAction::Hold);
    RequestSignal request;
    auto future = request.launch(branch, 350ms);
    if (!request.admitted() || !branch.push_fresh() || !branch.output.wait_held())
    {
        return false;
    }
    request.cancelled.store(cancel);
    branch.capture.wake();
    if (future.get().code != (cancel ? SnapshotCode::Cancelled : SnapshotCode::Timeout) ||
            branch.capture.snapshot(branch.pipeline, std::chrono::steady_clock::now() + 1s, {},
                                  branch.fault)
                            .code != SnapshotCode::ResourceExhausted)
    {
        return false;
    }

    branch.output.action.store(OutputAction::Normal);
    branch.output.release();
    const auto limit = std::chrono::steady_clock::now() + 1s;
    while (std::chrono::steady_clock::now() < limit)
    {
        const auto retry = branch.capture.snapshot(
                branch.pipeline, limit, [] { return true; }, branch.fault);
        if (retry.code == SnapshotCode::Cancelled)
        {
            RequestSignal fresh;
            auto next = fresh.launch(branch);
            return fresh.admitted() && branch.push_fresh() && next.get().code == SnapshotCode::Ok &&
                   branch.output.encoded.load() == 2U;
        }
        if (retry.code != SnapshotCode::ResourceExhausted)
        {
            return false;
        }
        std::this_thread::yield();
    }
    return false;
}

bool invalid_output(OutputAction action, SnapshotCode wanted)
{
    Branch branch;
    if (!branch.start())
    {
        return false;
    }
    branch.output.action.store(action);
    RequestSignal request;
    auto future = request.launch(branch);
    if (!request.admitted() || !branch.push_fresh())
    {
        return false;
    }
    const auto result = future.get();
    return result.code == wanted && result.jpeg.empty();
}

bool pending_interrupt(bool fault)
{
    Branch branch;
    if (!branch.start())
    {
        return false;
    }
    RequestSignal request;
    auto future = request.launch(branch);
    if (!request.admitted())
    {
        return false;
    }
    if (fault)
    {
        branch.fault.store(true);
        branch.capture.wake();
    }
    else
    {
        branch.capture.close_admission();
    }
    return future.get().code == (fault ? SnapshotCode::PipelineFault : SnapshotCode::Cancelled);
}

bool expect(bool ok, const char* stage)
{
    if (!ok)
    {
        std::fprintf(stderr, "capture request: %s failed\n", stage);
    }
    return ok;
}

} // namespace

int main()
{
    gst_init(nullptr, nullptr);
    return expect(freshness_and_idle(), "idle gate and freshness") &&
                           expect(late_completion(false),
                                   "timeout, busy slot and late retirement") &&
                           expect(late_completion(true), "cancellation and fresh retry") &&
                           expect(invalid_output(
                                          OutputAction::Oversize, SnapshotCode::ResourceExhausted),
                                   "oversized JPEG") &&
                           expect(invalid_output(
                                          OutputAction::WrongPts, SnapshotCode::InternalError),
                                   "wrong PTS") &&
                           expect(pending_interrupt(true), "pipeline fault notification") &&
                           expect(pending_interrupt(false), "close admission while pending")
                   ? 0
                   : 1;
}

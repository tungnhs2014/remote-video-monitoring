#ifndef CAMSTREAM_MEDIA_CAPTURE_H
#define CAMSTREAM_MEDIA_CAPTURE_H

#include <camstream/media/media_types.h>

#include <gst/gst.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>

namespace camstream
{

// The controller sequences branch construction and cleanup against pipeline state. Callbacks
// share only the request mutex. Bin-added elements are borrowed until the bin is released.
class Capture final
{
  public:
    bool create(MediaDimensions input);
    bool attach(GstBin* bin, GstElement* tee);
    void open_admission();
    void close_admission();
    void wake() noexcept;
    void detach(GstElement* tee) noexcept;
    void release_unparented_elements() noexcept;

    /** @brief Wait for one owned JPEG. Caller serializes requests and pipeline lifecycle.
     * @param[in] pipeline Borrowed PLAYING pipeline, alive until this operation returns.
     * @param[in] deadline Absolute monotonic deadline, bounded by the caller.
     * @param[in] cancelled Polled only by the requesting thread and outside the request lock.
     * @param[in] bus_fault Latched pipeline ERROR/EOS.
     * @return Owned bytes on success, empty bytes on failure.
     */
    SnapshotResult snapshot(GstElement* pipeline, std::chrono::steady_clock::time_point deadline,
            const std::function<bool()>& cancelled, const std::atomic<bool>& bus_fault);
#ifdef CAMSTREAM_PIPELINE_TESTING
    bool request_pending_for_test();
    /** @return Owned pad reference from the active capture branch, or null. */
    GstPad* encoder_output_pad_for_test() const noexcept;
#endif

  private:
    static GstPadProbeReturn admit_frame(
            GstPad* pad, GstPadProbeInfo* info, gpointer context) noexcept;
    void finish_job(GstSample* sample);

    GstElement* m_queue = nullptr;
    GstElement* m_encoder = nullptr;
    GstElement* m_sink = nullptr;
    GstPad* m_teePad = nullptr;  // Owned reference and request on the controller's tee.
    GstPad* m_gatePad = nullptr; // Owned queue source pad reference.
    gulong m_gate = 0;
    bool m_queueAdded = false;
    bool m_encoderAdded = false;
    bool m_sinkAdded = false;
    bool m_callbackInstalled = false;
    MediaDimensions m_input;

    std::mutex m_mutex;
    std::condition_variable m_condition;
    bool m_open = false;
    std::uint64_t m_nextRequest = 0;
    std::uint64_t m_request = 0;
    std::uint64_t m_job = 0; // Retained after timeout/cancellation until matching completion.
    GstClockTime m_after = GST_CLOCK_TIME_NONE;
    GstClockTime m_jobPts = GST_CLOCK_TIME_NONE;
    std::optional<SnapshotResult> m_result;
};

} // namespace camstream

#endif

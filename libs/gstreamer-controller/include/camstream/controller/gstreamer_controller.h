#ifndef CAMSTREAM_CONTROLLER_GSTREAMER_CONTROLLER_H
#define CAMSTREAM_CONTROLLER_GSTREAMER_CONTROLLER_H

#include <camstream/camera/camera_hal.h>
#include <camstream/gst/camstreamsrc.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace camstream
{

enum class MediaOutputMode
{
    Local,
    RtpJpeg
};

/** @brief Output selection stored by the controller at construction. RTP/JPEG sends UDP to one
 * configured IPv4 host and port. */
struct MediaOutputConfig
{
    MediaOutputMode mode = MediaOutputMode::Local;
    std::string host;
    std::uint16_t port = 0U;
};

/** @brief Owns one local or RTP/JPEG pipeline and its bus. The HAL camera is borrowed.
 * The caller serializes start/stop with HAL session operations and keeps the camera alive until
 * stop succeeds.
 */
class GStreamerController final
{
  public:
    GStreamerController() = default;
    explicit GStreamerController(MediaOutputConfig media);
    ~GStreamerController() noexcept;
    GStreamerController(const GStreamerController&) = delete;
    GStreamerController& operator=(const GStreamerController&) = delete;

    /** @brief Starts a pipeline for an already started HAL camera; plugin_path names the
     * camstreamsrc module. Returns false with an error string on failure. A failed cleanup can
     * retain the pipeline and borrowed HAL camera; the owner must resolve that state before
     * destroying the camera.
     * @param[in] camera Borrowed started HAL camera, kept alive through successful stop().
     * @param[in] active Backend-confirmed mode copied by the source at binding.
     * @param[in] plugin_path Local camstreamsrc module path.
     * @param[out] error Failure detail; a failed cleanup may append its diagnostic.
     * @return True when the pipeline reaches the required state; false on construction/state error.
     */
    bool start(camstream_camera* camera, const camstream_camera_stream_config_v1& active,
            const std::string& plugin_path, std::string& error);

    /** @brief Checks the active HAL mode against camstreamsrc's YUYV/caps/size limits and, for
     * RTP/JPEG, RFC 2435 limits. Returns false with an error string for a known mode
     * incompatibility; start checks pipeline availability.
     * @param[in] active Backend-confirmed mode, not merely the requested configuration.
     * @param[out] error Reason for a rejected mode.
     * @return True for a mode the selected pipeline can represent.
     */
    bool accepts(const camstream_camera_stream_config_v1& active, std::string& error) const;

    /** @brief Quiesces callbacks, resolves pending HAL release, then drops the borrowed camera and
     * owned Gst objects. Returns false when quiescence or release fails; the owner must retain the
     * HAL camera for another cleanup attempt. A completed teardown may return true with a nonempty
     * error from a preceding bus fault.
     * @param[out] error Cleanup or previously observed bus diagnostic.
     * @return True when ownership is fully detached; false when dependent context must remain.
     */
    bool stop(std::string& error);

    /** @brief Drains this controller's bus; no other consumer may drain it.
     * @param[out] error ERROR or EOS diagnostic on failure.
     * @return False when an ERROR or EOS has been observed; true otherwise.
     */
    bool poll_bus(std::string& error);
    /** @brief Counts local sink handoffs or JPEG frames before RTP packetization, not receiver
     * delivery. A successful source binding during start() resets the counter. Completed Stop
     * retains the last count until the next binding; failed Stop can leave capture active and the
     * count changing. A failed start before binding also retains the old count.
     * @return Local pipeline frame count for the latest bound session; not decoded receiver FPS.
     */
    std::uint64_t frames() const noexcept;
    /** @brief Reports whether a pipeline object remains owned, including one retained after failed
     * teardown.
     * @return True while this controller retains a pipeline and therefore may still borrow HAL.
     */
    bool active() const noexcept;
#ifdef CAMSTREAM_PIPELINE_TESTING
    /** Test-only failure injection after element creation. */
    void fail_next_link_for_test() noexcept
    {
        fail_link_for_test_ = true;
    }
    void fail_next_state_for_test() noexcept
    {
        fail_state_for_test_ = true;
    }
#endif
#ifdef CAMSTREAM_CONTROLLER_TESTING
    /** Test-only observation of Stop entering pipeline quiescence. */
    bool quiescence_started_for_test() const noexcept
    {
        return quiescence_started_.load(std::memory_order_acquire);
    }
#endif

  private:
    static void on_handoff(
            GstElement* sink, GstBuffer* buffer, GstPad* pad, gpointer context) noexcept;
    static GstPadProbeReturn on_encoded_frame(
            GstPad* pad, GstPadProbeInfo* info, gpointer context) noexcept;
    static GstBusSyncReply on_bus_message(
            GstBus* bus, GstMessage* message, gpointer context) noexcept;
    bool create_elements(std::string& error);
    bool configure_elements(std::string& error);
    bool build_graph(std::string& error);
    bool enter_playing(std::string& error);
    void release_objects() noexcept;

    const MediaOutputConfig media_{};
    GstPlugin* plugin_ = nullptr;
    GstElement* pipeline_ = nullptr;
    CamstreamSrc* source_ = nullptr; // Borrowed from pipeline after gst_bin_add.
    GstElement* sink_ = nullptr;     // Borrowed from pipeline after gst_bin_add.
    GstElement* queue_ = nullptr;
    GstElement* encoder_ = nullptr;
    GstElement* payloader_ = nullptr;
    GstPad* encoded_pad_ = nullptr; // Owned pad reference until pipeline release.
    gulong encoded_probe_ = 0U;
    GstBus* bus_ = nullptr; // Owned reference from gst_element_get_bus.
    bool source_added_ = false;
    bool sink_added_ = false;
    bool queue_added_ = false;
    bool encoder_added_ = false;
    bool payloader_added_ = false;
    bool bound_ = false;
#ifdef CAMSTREAM_PIPELINE_TESTING
    bool fail_link_for_test_ = false;
    bool fail_state_for_test_ = false;
#endif
    std::atomic<std::uint64_t> frames_{0};
#ifdef CAMSTREAM_CONTROLLER_TESTING
    std::atomic<bool> quiescence_started_{false};
#endif
    std::mutex bus_error_mutex_;
    std::atomic<bool> bus_fault_{false};
    char bus_error_[256] = {0};
};

} // namespace camstream

#endif

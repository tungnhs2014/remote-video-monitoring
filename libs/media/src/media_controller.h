#ifndef CAMSTREAM_MEDIA_MEDIA_CONTROLLER_H
#define CAMSTREAM_MEDIA_MEDIA_CONTROLLER_H

#include "capture/capture.h"
#include "streaming/streaming.h"

#include <camstream/camera/camera_hal.h>
#include <camstream/gst/camstreamsrc.h>
#include <camstream/media/media_types.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace camstream
{

/** @brief Owns one local or RTP/JPEG pipeline and its bus. The HAL camera is borrowed.
 * This internal source-tree interface is shared with CameraService and the network tests.
 * The nonmovable controller and its Streaming member provide stable callback contexts.
 * Serialize lifecycle and bus operations with each other and with HAL session operations.
 * Keep the camera alive until stop succeeds.
 */
class MediaController final
{
  public:
    /** @brief Selects the local diagnostic pipeline. */
    MediaController();
    /** @brief Selects the output for the controller lifetime.
     * @param[in] media Output mode and, for network mode, the operator's destination.
     * @throws std::invalid_argument If the output selection is invalid.
     */
    explicit MediaController(MediaOutputConfig media);
    ~MediaController() noexcept;
    MediaController(const MediaController&) = delete;
    MediaController& operator=(const MediaController&) = delete;

    /** @brief Starts a pipeline for an already started HAL camera; plugin_path names the
     * camstreamsrc module. Returns false with an error string on failure. A failed cleanup can
     * retain the pipeline and borrowed HAL camera; the owner must resolve that state before
     * destroying the camera.
     * @param[in] camera Borrowed started HAL camera, kept alive through successful stop().
     * @param[in] active Backend-confirmed mode copied by the source at binding.
     * @param[in] plugin_path Local camstreamsrc module path.
     * @param[out] error Failure detail; a failed cleanup may append its diagnostic.
     * @param[in] processing Validated per-session scaling and capture settings.
     * @return True when the pipeline reaches the required state; false on construction/state error.
     */
    bool start(camstream_camera* camera, const camstream_camera_stream_config_v1& active,
            const std::string& plugin_path, std::string& error,
            const MediaProcessingConfig& processing = {});

    /** @brief Checks the active HAL mode against camstreamsrc's YUYV/caps/size limits and, for
     * RTP/JPEG, RFC 2435 limits on the output dimensions. Returns false for a known mode
     * incompatibility; start checks pipeline availability.
     * @param[in] active Backend-confirmed mode, not merely the requested configuration.
     * @param[out] error Reason for a rejected mode.
     * @param[in] processing Requested scaler dimensions and capture enablement.
     * @return True for a mode the selected pipeline can represent.
     */
    bool accepts(const camstream_camera_stream_config_v1& active, std::string& error,
            const MediaProcessingConfig& processing = {}) const;

    /** @brief Validates media request syntax and operator output mode without acquiring HAL. */
    bool validate_processing(const MediaProcessingConfig& processing, std::string& error) const;

    /** @brief Returns observed raw output caps after the first sender frame. */
    std::optional<MediaVideoMode> negotiated_output() const noexcept;

    /** @brief Capture one fresh JPEG from the current PLAYING session within the given deadline. */
    SnapshotResult snapshot(std::chrono::steady_clock::time_point deadline,
            const std::function<bool()>& cancelled = {});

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
     * @return Sender frame count for the latest bound session.
     */
    std::uint64_t frames() const noexcept;
    /** @brief Reports whether a pipeline object remains owned, including one retained after failed
     * teardown.
     * @return True while this controller retains a pipeline and therefore may still borrow HAL.
     */
    bool active() const noexcept;
#ifdef CAMSTREAM_PIPELINE_TESTING
    /** Test-only failure injection after element creation. */
    void fail_next_link_for_test() noexcept;
    void fail_next_state_for_test() noexcept;
    bool snapshot_pending_for_test()
    {
        return m_capture.request_pending_for_test();
    }
    GstPad* snapshot_encoder_pad_for_test() const noexcept
    {
        return m_capture.encoder_output_pad_for_test();
    }
#endif
#ifdef CAMSTREAM_CONTROLLER_TESTING
    /** Test-only observation of Stop entering pipeline quiescence. */
    bool quiescence_started_for_test() const noexcept;
#endif

  private:
    static GstBusSyncReply on_bus_message(
            GstBus* bus, GstMessage* message, gpointer context) noexcept;
    bool create_elements(bool scale, bool capture, MediaDimensions input, std::string& error);
    bool build_graph(std::string& error);
    bool enter_playing(std::string& error);
    bool wait_for_scaled_output(const MediaVideoMode& expected, std::string& error);
    void release_objects() noexcept;

    const MediaOutputConfig m_media;
    Streaming m_streaming;
    Capture m_capture;
    GstPlugin* m_plugin = nullptr;
    GstElement* m_pipeline = nullptr;
    CamstreamSrc* m_source = nullptr; // Borrowed from pipeline after gst_bin_add.
    GstBus* m_bus = nullptr;          // Owned reference from gst_element_get_bus.
    GstElement* m_tee = nullptr;
    GstPad* m_outputPad = nullptr; // Owned streaming request pad.
    bool m_teeAdded = false;
    bool m_sourceAdded = false;
    bool m_bound = false;
#ifdef CAMSTREAM_PIPELINE_TESTING
    bool m_failLinkForTest = false;
    bool m_failStateForTest = false;
#endif
#ifdef CAMSTREAM_CONTROLLER_TESTING
    std::atomic<bool> m_quiescenceStarted{false};
#endif
    // The bus sync handler may run on a posting thread outside service serialization.
    std::mutex m_busErrorMutex;
    std::atomic<bool> m_busFault{false};
    char m_busError[256] = {0};
};

} // namespace camstream

#endif

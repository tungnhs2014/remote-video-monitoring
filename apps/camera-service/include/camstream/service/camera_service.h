#ifndef CAMSTREAM_SERVICE_CAMERA_SERVICE_H
#define CAMSTREAM_SERVICE_CAMERA_SERVICE_H

#include "media_controller.h"
#include <camstream/camera/camera_hal.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace camstream
{

enum class CameraServiceState
{
    Idle,
    Configured,
    Streaming,
    Faulted
};

enum class CameraServiceOperation
{
    None,
    Configure,
    Start,
    Stop,
    Discover
};

/** @brief Snapshot of the authoritative session and most recent service operation.
 * requested is the mode last copied into service state after validation; it can describe a failed
 * setup attempt. active is the backend-confirmed mode when populated. Zero width denotes an absent
 * mode. A failed Configure does not commit a new Configured state.
 * generation advances on state changes within this process; it is not a persistent session ID.
 * frames counts the controller's local sender observation point, not remote receipt or decoding.
 * last_operation_status is the service's HAL-compatible outcome for the last attempted operation;
 * detail describes a failed operation or fault and may be replaced by a later call.
 */
struct CameraServiceStatus
{
    CameraServiceState state;
    camstream_camera_stream_config_v1 requested;
    camstream_camera_stream_config_v1 active;
    std::uint64_t frames;
    std::uint64_t generation;
    CameraServiceOperation last_operation;
    bool last_operation_success;
    camstream_camera_status_t last_operation_status;
    std::string detail;
    std::optional<MediaProcessingConfig> media;
    std::optional<MediaVideoMode> effective_output;
};

/** @brief Result of one serialized service operation.
 * hal_status carries a HAL status or the service's mapping for validation/controller failures;
 * it does not imply that every failure originated in HAL. committed_status is populated only on
 * success and represents the state after the operation. On failure, call status() to reconcile
 * state, especially after cleanup failure or a lost RPC reply.
 */
struct CameraServiceResult
{
    bool success;
    camstream_camera_status_t hal_status;
    std::string detail;
    std::optional<CameraServiceStatus> committed_status = std::nullopt;
};

/** @brief Indexed HAL discovery result from a temporary camera session.
 * maximum_plane_count and modes are valid for use only when result.success is true. They describe
 * reported capabilities, not proof that a later Configure or target capture will succeed.
 */
struct CameraServiceCapabilities
{
    CameraServiceResult result;
    std::uint32_t maximum_plane_count;
    std::vector<camstream_camera_stream_config_v1> modes;
};

/**
 * Owns one HAL camera and backend module client reference per configured session.
 * Configure -> Start -> Stop releases the context; Restart requires Configure again.
 * Public calls are serialized internally. The source borrows HAL only while the controller is
 * active.
 */
class CameraService final
{
  public:
    CameraService() = default;
    /** Fixes the operator-selected media output for this service lifetime; no RPC can change it. */
    explicit CameraService(MediaOutputConfig media);
    ~CameraService() noexcept;
    CameraService(const CameraService&) = delete;
    CameraService& operator=(const CameraService&) = delete;

    /** @brief Loads one backend, opens the requested source and commits a confirmed active mode.
     * Requires Idle, or an identical request while Configured. A supplied expected_generation must
     * match the current snapshot. If a post-load step fails, cleanup is attempted before Configured
     * is committed. The request includes a caller-initialized HAL ABI header and source identifier;
     * the active mode is available through committed_status on success.
     * @param[in] backend_path Backend module selected by the local operator.
     * @param[in] plugin_path GStreamer plugin selected by the local operator.
     * @param[in] requested Desired mode and source; copied for the attempt and retained in the
     *            service snapshot even if backend setup later fails.
     * @param[in] expected_generation Optional optimistic concurrency precondition.
     * @param[in] processing Per-session options, validated against the confirmed active mode.
     * @return Success with committed snapshot, or a failure with HAL-compatible status and detail.
     */
    CameraServiceResult configure(const std::string& backend_path, const std::string& plugin_path,
            const camstream_camera_stream_config_v1& requested,
            std::optional<std::uint64_t> expected_generation = std::nullopt,
            const MediaProcessingConfig& processing = {});

    /** @brief Starts HAL before the source pipeline.
     * @param[in] expected_generation Optional generation precondition; requires Configured state.
     * @return Success with Streaming snapshot, or a failure with status and cleanup detail.
     */
    CameraServiceResult start(std::optional<std::uint64_t> expected_generation = std::nullopt);

    /** @brief Quiesces the pipeline before HAL cleanup and final module unload.
     * Safe to repeat from Idle.
     * A failed quiescence retains the borrowed camera; expected_generation is checked when
     * supplied.
     * @param[in] expected_generation Optional generation precondition.
     * @return Success with committed snapshot, or failure with retained ownership as applicable.
     */
    CameraServiceResult stop(std::optional<std::uint64_t> expected_generation = std::nullopt);

    /** @brief Enumerates HAL-reported modes while Idle using a temporary service-owned camera, then
     * attempts cleanup. This does not prove physical device availability after the call returns.
     * @param[in] backend_path Backend module selected by the local operator.
     * @param[in] source_identifier Bounded source identifier used for temporary Open.
     * @return Operation result and capability fields; fields are meaningful only on success.
     */
    CameraServiceCapabilities discover(
            const std::string& backend_path, const std::string& source_identifier);

    /** @brief Returns current state and drains bus errors without touching HAL during streaming.
     * This call is serialized with control operations and may transition Streaming to Faulted.
     * @return Current session snapshot, including the most recent operation outcome.
     */
    CameraServiceStatus status();

    /** @brief Capture one owned JPEG from the specified Streaming generation.
     * Serializes with Status and Stop for up to the shorter of 1 second and the caller deadline
     * after admission. The cancellation predicate must not call back into CameraService.
     */
    SnapshotResult snapshot(std::uint64_t expected_generation,
            std::chrono::steady_clock::time_point deadline,
            const std::function<bool()>& cancelled = {});
#ifdef CAMSTREAM_CONTROL_TESTING
    void set_before_configure_hook(std::function<void()> hook);
    /** Observe the capture request without waiting for the operation mutex held by Snapshot. */
    bool snapshot_pending_for_test()
    {
        return m_controller.snapshot_pending_for_test();
    }
    /** Obtain a referenced pad to install a fault probe before sending a snapshot request. */
    GstPad* snapshot_encoder_pad_for_test()
    {
        std::lock_guard<std::mutex> lock(m_operationMutex);
        return m_controller.snapshot_encoder_pad_for_test();
    }
#endif
#ifdef CAMSTREAM_CONTROLLER_TESTING
    /** Test-only observation; does not enter the serialized control-call mutex. */
    bool quiescence_started_for_test() const noexcept
    {
        return m_controller.quiescence_started_for_test();
    }
#endif

  private:
    CameraServiceResult configure_locked(const std::string& backend_path,
            const std::string& plugin_path, const camstream_camera_stream_config_v1& requested,
            const MediaProcessingConfig& processing);
    CameraServiceResult start_locked();
    CameraServiceResult stop_locked();
    CameraServiceResult hal_failure(const char* operation, camstream_camera_status_t code) const;
    CameraServiceResult finish_locked(CameraServiceOperation operation,
            CameraServiceState previous_state, CameraServiceResult result);
    CameraServiceResult check_generation_locked(
            std::optional<std::uint64_t> expected_generation) const;
    CameraServiceStatus status_locked() const;
    void observe_pipeline_fault_locked();

    std::mutex m_operationMutex;
    MediaController m_controller;
    camstream_camera* m_camera = nullptr;
    bool m_moduleLoaded = false;
    bool m_opened = false;
    bool m_started = false;
    CameraServiceState m_state = CameraServiceState::Idle;
    std::uint64_t m_generation = 0U;
    CameraServiceOperation m_lastOperation = CameraServiceOperation::None;
    bool m_lastOperationSuccess = true;
    camstream_camera_status_t m_lastOperationStatus = CAMSTREAM_CAMERA_STATUS_OK;
    camstream_camera_stream_config_v1 m_requested{};
    camstream_camera_stream_config_v1 m_active{};
    std::optional<MediaProcessingConfig> m_processing;
    std::string m_backendPath;
    std::string m_pluginPath;
    std::string m_lastError;
#ifdef CAMSTREAM_CONTROL_TESTING
    std::function<void()> m_beforeConfigureHook;
#endif
};

} // namespace camstream

#endif

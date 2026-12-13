#ifndef CAMSTREAM_GRPC_CAMERA_CONTROL_ADAPTER_H
#define CAMSTREAM_GRPC_CAMERA_CONTROL_ADAPTER_H

#include <camstream/service/camera_service.h>

#include "camera_control.grpc.pb.h"

#ifdef CAMSTREAM_CONTROL_TESTING
#include <functional>
#endif
#include <mutex>
#include <string>

namespace camstream
{

/** @brief Operator-selected server mapping; no RPC client chooses these paths or source identifier.
 */
struct CameraControlSettings
{
    std::string backend_path;
    std::string plugin_path;
    std::string source_identifier;
};

/** @brief Implements the single-camera control RPCs for logical ID camera0.
 * Borrows one process-owned CameraService; the server drains handlers before destroying that
 * service. The adapter validates each request before forwarding to serialized service operations.
 * Mutating calls require presence of expected_generation, including a value of zero; a stale value
 * fails before mutation. A deadline/cancellation observed before action prevents execution, while
 * cancellation after service commit cannot undo that operation. A lost/cancelled reply therefore
 * requires GetStatus reconciliation before retry. CameraStatus reports the local sender counter,
 * not receiver-decoded frames. CaptureSnapshot alone returns a bounded JPEG payload.
 */
class CameraControlAdapter final : public control::v1::CameraControl::Service
{
  public:
    /** @brief Validates the operator mapping.
     * @param[in] service Process-owned service, which must outlive the adapter and RPC handlers.
     * @param[in] settings Backend, plugin and source paths selected locally by the operator.
     * @throws std::invalid_argument if a required mapping field is missing or oversized.
     */
    CameraControlAdapter(CameraService& service, CameraControlSettings settings);

    grpc::Status ListCameras(grpc::ServerContext* context,
            const control::v1::ListCamerasRequest* request,
            control::v1::ListCamerasReply* reply) override;
    grpc::Status GetCapabilities(grpc::ServerContext* context,
            const control::v1::CameraRequest* request,
            control::v1::GetCapabilitiesReply* reply) override;
    /** @brief Returns the current local service snapshot; may also observe a queued bus fault. */
    grpc::Status GetStatus(grpc::ServerContext* context, const control::v1::CameraRequest* request,
            control::v1::CameraStatus* reply) override;
    /** @brief Commits a requested mode only after HAL and controller compatibility checks succeed.
     * On a successful service operation, a subsequent cancellation can still suppress this RPC's
     * reply; GetStatus reveals the committed generation and backend-confirmed active mode.
     */
    grpc::Status ConfigureCamera(grpc::ServerContext* context,
            const control::v1::ConfigureCameraRequest* request,
            control::v1::CameraStatus* reply) override;
    /** @brief Starts the configured session with the required generation precondition. */
    grpc::Status StartStream(grpc::ServerContext* context,
            const control::v1::TransitionRequest* request,
            control::v1::CameraStatus* reply) override;
    /** @brief Stops the session with the required generation precondition. */
    grpc::Status StopStream(grpc::ServerContext* context,
            const control::v1::TransitionRequest* request,
            control::v1::CameraStatus* reply) override;
    /** @brief Captures one fresh original-resolution JPEG for the supplied generation. */
    grpc::Status CaptureSnapshot(grpc::ServerContext* context,
            const control::v1::CaptureSnapshotRequest* request,
            control::v1::SnapshotReply* reply) override;

#ifdef CAMSTREAM_CONTROL_TESTING
    enum class SnapshotStage
    {
        Entered,
        ReplyReady,
        Finished
    };
    void set_after_commit_hook(std::function<void(const char*)> hook);
    /** Test seam. Install with no outstanding snapshot handlers. */
    void set_snapshot_hook_for_test(std::function<void(SnapshotStage, grpc::StatusCode)> hook);
#endif

  private:
    grpc::Status validate_camera_id(const std::string& camera_id) const;
    grpc::Status map_result(const CameraServiceResult& result) const;
    void fill_status(const CameraServiceStatus& status, control::v1::CameraStatus* reply) const;

    CameraService& m_service;
    CameraControlSettings m_settings;
    // Serializes application snapshot handling through reply validation, without queuing callers.
    std::mutex m_snapshotAdmission;
#ifdef CAMSTREAM_CONTROL_TESTING
    std::function<void(const char*)> m_afterCommitHook;
    std::function<void(SnapshotStage, grpc::StatusCode)> m_snapshotHook;
#endif
};

} // namespace camstream

#endif

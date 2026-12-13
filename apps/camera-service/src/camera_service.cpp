#include <camstream/service/camera_service.h>

#define CAMSTREAM_LOG_MODULE "camera-service"
#include <camstream/common/log.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace camstream
{

namespace
{

bool same_request(const camstream_camera_stream_config_v1& left,
        const camstream_camera_stream_config_v1& right)
{
    if (std::strcmp(left.source_identifier, right.source_identifier) != 0)
    {
        return false;
    }
    return left.width == right.width && left.height == right.height &&
           left.pixel_format == right.pixel_format &&
           left.frame_rate_numerator == right.frame_rate_numerator &&
           left.frame_rate_denominator == right.frame_rate_denominator;
}

CameraServiceResult success()
{
    return {true, CAMSTREAM_CAMERA_STATUS_OK, {}};
}

MediaProcessingConfig normalize_processing(
        MediaProcessingConfig processing, const camstream_camera_stream_config_v1& active)
{
    if (processing.scale == MediaDimensions{active.width, active.height})
    {
        processing.scale.reset();
    }
    return processing;
}

} // namespace

CameraService::CameraService(MediaOutputConfig media) : m_controller(std::move(media))
{
}

CameraService::~CameraService() noexcept
{
    try
    {
        const CameraServiceResult result = stop();
        if (!result.success)
        {
            CAM_LOGE("shutdown cleanup failed: %s", result.detail.c_str());
            if (m_controller.active())
            {
                std::abort(); // Cannot free a camera while source callbacks may still borrow it.
            }
        }
    }
    catch (...)
    {
        std::abort();
    }
}

CameraServiceResult CameraService::hal_failure(
        const char* operation, camstream_camera_status_t code) const
{
    char detail[256] = {0};
    if (m_camera == nullptr)
    {
        (void)camstream_camera_hal_get_last_error(detail, sizeof(detail));
    }
    else
    {
        (void)camstream_camera_get_last_error(m_camera, detail, sizeof(detail));
    }
    return {false, code, std::string(operation) + " failed: " + detail};
}

CameraServiceResult CameraService::check_generation_locked(
        std::optional<std::uint64_t> expected_generation) const
{
    if (expected_generation && *expected_generation != m_generation)
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_STATE,
                "stale camera generation; query GetStatus"};
    }
    return success();
}

CameraServiceResult CameraService::finish_locked(CameraServiceOperation operation,
        CameraServiceState previous_state, CameraServiceResult result)
{
    if (m_state != previous_state && m_generation != std::numeric_limits<std::uint64_t>::max())
    {
        ++m_generation;
    }
    m_lastOperation = operation;
    m_lastOperationSuccess = result.success;
    m_lastOperationStatus = result.hal_status;
    m_lastError = result.success ? std::string{} : result.detail;
    if (result.success)
    {
        result.committed_status = status_locked();
    }
    return result;
}

CameraServiceResult CameraService::configure(const std::string& backend_path,
        const std::string& plugin_path, const camstream_camera_stream_config_v1& requested,
        std::optional<std::uint64_t> expected_generation, const MediaProcessingConfig& processing)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
#ifdef CAMSTREAM_CONTROL_TESTING
    if (m_beforeConfigureHook)
    {
        m_beforeConfigureHook();
    }
#endif

    const CameraServiceState previous_state = m_state;
    CameraServiceResult generation_check = check_generation_locked(expected_generation);
    if (!generation_check.success)
    {
        return finish_locked(
                CameraServiceOperation::Configure, previous_state, std::move(generation_check));
    }

    const bool rollback_on_exception = m_state == CameraServiceState::Idle && !m_moduleLoaded;
    try
    {
        CameraServiceResult operation_result =
                configure_locked(backend_path, plugin_path, requested, processing);
        return finish_locked(
                CameraServiceOperation::Configure, previous_state, std::move(operation_result));
    }
    catch (...)
    {
        if (rollback_on_exception && m_state != CameraServiceState::Configured)
        {
            try
            {
                (void)stop_locked();
            }
            catch (...)
            {
                // Ownership stays in the service for a later cleanup attempt.
            }
        }
        throw;
    }
}

#ifdef CAMSTREAM_CONTROL_TESTING
void CameraService::set_before_configure_hook(std::function<void()> hook)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
    m_beforeConfigureHook = std::move(hook);
}
#endif

CameraServiceResult CameraService::configure_locked(const std::string& backend_path,
        const std::string& plugin_path, const camstream_camera_stream_config_v1& requested,
        const MediaProcessingConfig& processing)
{
    if (backend_path.empty() || plugin_path.empty() ||
            std::memchr(requested.source_identifier, '\0', sizeof(requested.source_identifier)) ==
                    nullptr ||
            requested.source_identifier[0] == '\0')
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_ARGUMENT,
                "invalid backend, plugin or camera request"};
    }
    if (requested.abi_version != CAMSTREAM_CAMERA_ABI_VERSION_V1 ||
            requested.struct_size < sizeof(requested))
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_ARGUMENT,
                "invalid backend, plugin or camera request"};
    }
    std::string media_error;
    if (!m_controller.validate_processing(processing, media_error))
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_ARGUMENT, std::move(media_error)};
    }
    if (m_state == CameraServiceState::Configured && backend_path == m_backendPath &&
            plugin_path == m_pluginPath && same_request(requested, m_requested) &&
            m_processing == normalize_processing(processing, m_active))
    {
        return success();
    }
    if (m_state != CameraServiceState::Idle || m_moduleLoaded)
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_STATE,
                "Configure requires Idle or an identical configuration"};
    }

    m_backendPath = backend_path;
    m_pluginPath = plugin_path;
    m_requested = requested;
    camstream_camera_status_t code = camstream_camera_hal_load_backend(m_backendPath.c_str());
    if (code != CAMSTREAM_CAMERA_STATUS_OK)
    {
        const CameraServiceResult result = hal_failure("load_backend", code);
        m_lastError = result.detail;
        return result;
    }
    m_moduleLoaded = true;

    code = camstream_camera_create(&m_camera);
    if (code == CAMSTREAM_CAMERA_STATUS_OK)
    {
        code = camstream_camera_open(m_camera, requested.source_identifier);
        if (code == CAMSTREAM_CAMERA_STATUS_OK)
        {
            m_opened = true;
            m_active = {};
            m_active.abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1;
            m_active.struct_size = sizeof(m_active);
            code = camstream_camera_configure(m_camera, &m_requested, &m_active);
        }
    }
    if (code == CAMSTREAM_CAMERA_STATUS_OK &&
            !m_controller.accepts(m_active, media_error, processing))
    {
        code = CAMSTREAM_CAMERA_STATUS_NOT_SUPPORTED;
    }
    if (code != CAMSTREAM_CAMERA_STATUS_OK)
    {
        const CameraServiceResult primary = media_error.empty()
                                                    ? hal_failure("Configure", code)
                                                    : CameraServiceResult{false, code, media_error};
        const CameraServiceResult cleanup = stop_locked();
        m_lastError = primary.detail;
        if (!cleanup.success)
        {
            m_lastError += "; cleanup: " + cleanup.detail;
        }
        CAM_LOGE("%s", m_lastError.c_str());
        return {false, primary.hal_status, m_lastError};
    }

    m_processing = normalize_processing(processing, m_active);
    m_state = CameraServiceState::Configured;
    m_lastError.clear();
    CAM_LOGI("configured source=%s active=%ux%u fps=%u/%u", m_active.source_identifier,
            m_active.width, m_active.height, m_active.frame_rate_numerator,
            m_active.frame_rate_denominator);
    return success();
}

CameraServiceResult CameraService::start(std::optional<std::uint64_t> expected_generation)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);

    const CameraServiceState previous_state = m_state;
    CameraServiceResult generation_check = check_generation_locked(expected_generation);
    if (!generation_check.success)
    {
        return finish_locked(
                CameraServiceOperation::Start, previous_state, std::move(generation_check));
    }

    const bool rollback_on_exception =
            m_state == CameraServiceState::Configured && m_camera != nullptr;
    try
    {
        CameraServiceResult operation_result = start_locked();
        return finish_locked(
                CameraServiceOperation::Start, previous_state, std::move(operation_result));
    }
    catch (...)
    {
        if (rollback_on_exception && m_state != CameraServiceState::Streaming)
        {
            try
            {
                (void)stop_locked();
            }
            catch (...)
            {
                // Ownership stays in the service for a later cleanup attempt.
            }
        }
        throw;
    }
}

CameraServiceResult CameraService::start_locked()
{
    if (m_state != CameraServiceState::Configured || m_camera == nullptr)
    {
        return {false, CAMSTREAM_CAMERA_STATUS_INVALID_STATE, "Start requires Configured"};
    }
    const camstream_camera_status_t code = camstream_camera_start(m_camera);
    if (code != CAMSTREAM_CAMERA_STATUS_OK)
    {
        const CameraServiceResult result = hal_failure("start", code);
        m_state = CameraServiceState::Faulted;
        m_lastError = result.detail;
        return result;
    }
    m_started = true;

    std::string error;
    if (!m_controller.start(m_camera, m_active, m_pluginPath, error, *m_processing))
    {
        const CameraServiceResult cleanup = stop_locked();
        m_lastError = "pipeline start failed: " + error;
        if (!cleanup.success)
        {
            m_lastError += "; cleanup: " + cleanup.detail;
        }
        CAM_LOGE("%s", m_lastError.c_str());
        return {false, CAMSTREAM_CAMERA_STATUS_INTERNAL_ERROR, m_lastError};
    }
    m_state = CameraServiceState::Streaming;
    m_lastError.clear();
    return success();
}

CameraServiceResult CameraService::stop_locked()
{
    std::string pipeline_error;
    if (!m_controller.stop(pipeline_error))
    {
        m_state = CameraServiceState::Faulted;
        m_lastError = pipeline_error;
        return {false, CAMSTREAM_CAMERA_STATUS_INTERNAL_ERROR, pipeline_error};
    }

    CameraServiceResult first = success();
    if (!pipeline_error.empty())
    {
        first = {false, CAMSTREAM_CAMERA_STATUS_INTERNAL_ERROR, pipeline_error};
    }
    else if (m_state == CameraServiceState::Faulted && !m_lastError.empty())
    {
        first = {false, CAMSTREAM_CAMERA_STATUS_INTERNAL_ERROR, m_lastError};
    }
    if (m_camera != nullptr)
    {
        if (m_started)
        {
            const camstream_camera_status_t code = camstream_camera_stop(m_camera);
            if (code != CAMSTREAM_CAMERA_STATUS_OK)
            {
                if (first.success)
                {
                    first = hal_failure("stop", code);
                }
            }
            else
            {
                m_started = false;
            }
        }
        if (!m_started && m_opened)
        {
            const camstream_camera_status_t code = camstream_camera_close(m_camera);
            if (code != CAMSTREAM_CAMERA_STATUS_OK && first.success)
            {
                first = hal_failure("close", code);
            }
        }
        camstream_camera_destroy(m_camera); // Best effort after all source callbacks have quiesced.
        m_camera = nullptr;
        m_opened = false;
        m_started = false;
    }
    if (m_moduleLoaded)
    {
        const camstream_camera_status_t code = camstream_camera_hal_unload_backend();
        if (code != CAMSTREAM_CAMERA_STATUS_OK)
        {
            if (first.success)
            {
                first = hal_failure("unload_backend", code);
            }
        }
        else
        {
            m_moduleLoaded = false;
        }
    }
    m_state = m_moduleLoaded ? CameraServiceState::Faulted : CameraServiceState::Idle;
    m_active = {};
    m_processing.reset();
    if (!first.success)
    {
        m_lastError = first.detail;
    }
    return first;
}

CameraServiceResult CameraService::stop(std::optional<std::uint64_t> expected_generation)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
    const CameraServiceState previous_state = m_state;

    CameraServiceResult generation_check = check_generation_locked(expected_generation);
    if (!generation_check.success)
    {
        return finish_locked(
                CameraServiceOperation::Stop, previous_state, std::move(generation_check));
    }

    CameraServiceResult operation_result = stop_locked();
    return finish_locked(CameraServiceOperation::Stop, previous_state, std::move(operation_result));
}

CameraServiceCapabilities CameraService::discover(
        const std::string& backend_path, const std::string& source_identifier)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
    const CameraServiceState previous_state = m_state;

    if (m_state != CameraServiceState::Idle || m_moduleLoaded)
    {
        CameraServiceResult rejected{
                false, CAMSTREAM_CAMERA_STATUS_INVALID_STATE, "capability discovery requires Idle"};
        return {finish_locked(
                        CameraServiceOperation::Discover, previous_state, std::move(rejected)),
                0U, {}};
    }
    if (backend_path.empty() || source_identifier.empty() ||
            source_identifier.size() >= CAMSTREAM_CAMERA_MAX_SOURCE_ID_SIZE)
    {
        CameraServiceResult rejected{false, CAMSTREAM_CAMERA_STATUS_INVALID_ARGUMENT,
                "invalid backend or source identifier"};
        return {finish_locked(
                        CameraServiceOperation::Discover, previous_state, std::move(rejected)),
                0U, {}};
    }

    CameraServiceCapabilities discovered{success(), 0U, {}};
    try
    {
        // The temporary camera uses the same service ownership and operation lock as Configure.
        m_backendPath = backend_path;
        camstream_camera_status_t code = camstream_camera_hal_load_backend(m_backendPath.c_str());
        if (code == CAMSTREAM_CAMERA_STATUS_OK)
        {
            m_moduleLoaded = true;
            code = camstream_camera_create(&m_camera);
        }
        if (code == CAMSTREAM_CAMERA_STATUS_OK)
        {
            code = camstream_camera_open(m_camera, source_identifier.c_str());
            m_opened = code == CAMSTREAM_CAMERA_STATUS_OK;
        }

        if (code == CAMSTREAM_CAMERA_STATUS_OK)
        {
            camstream_camera_capabilities_v1 capabilities{};
            capabilities.abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1;
            capabilities.struct_size = sizeof(capabilities);
            code = camstream_camera_get_capabilities(m_camera, &capabilities);
            if (code == CAMSTREAM_CAMERA_STATUS_OK)
            {
                if (capabilities.stream_config_count > 128U)
                {
                    discovered.result = {
                            false, CAMSTREAM_CAMERA_STATUS_RESOURCE_ERROR, "too many camera modes"};
                }
                else
                {
                    discovered.maximum_plane_count = capabilities.maximum_plane_count;
                    discovered.modes.reserve(capabilities.stream_config_count);
                    for (std::uint32_t index = 0U; index < capabilities.stream_config_count;
                            ++index)
                    {
                        camstream_camera_stream_config_v1 mode{};
                        mode.abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1;
                        mode.struct_size = sizeof(mode);
                        code = camstream_camera_get_stream_configuration(m_camera, index, &mode);
                        if (code != CAMSTREAM_CAMERA_STATUS_OK)
                        {
                            break;
                        }
                        discovered.modes.push_back(mode);
                    }
                }
            }
        }

        if (code != CAMSTREAM_CAMERA_STATUS_OK)
        {
            discovered.result = hal_failure("discover", code);
        }

        if (m_moduleLoaded)
        {
            const CameraServiceResult cleanup = stop_locked();
            if (!cleanup.success && discovered.result.success)
            {
                discovered.result = cleanup;
            }
            else if (!cleanup.success)
            {
                discovered.result.detail += "; cleanup: " + cleanup.detail;
            }
        }

        discovered.result = finish_locked(
                CameraServiceOperation::Discover, previous_state, std::move(discovered.result));
        return discovered;
    }
    catch (...)
    {
        if (m_moduleLoaded)
        {
            try
            {
                (void)stop_locked();
            }
            catch (...)
            {
                // Retain ownership for the service destructor's cleanup attempt.
            }
        }
        throw;
    }
}

SnapshotResult CameraService::snapshot(std::uint64_t expected_generation,
        std::chrono::steady_clock::time_point deadline, const std::function<bool()>& cancelled)
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
    const auto now = std::chrono::steady_clock::now();
    SnapshotResult result;
    if (now >= deadline)
    {
        result.code = SnapshotCode::Timeout;
        return result;
    }
    if (cancelled && cancelled())
    {
        result.code = SnapshotCode::Cancelled;
        return result;
    }
    if (expected_generation != m_generation)
    {
        result.code = SnapshotCode::StaleGeneration;
        return result;
    }
    if (m_state != CameraServiceState::Streaming || !m_processing || !m_processing->capture_enabled)
    {
        result.code = SnapshotCode::InvalidState;
        return result;
    }

    result = m_controller.snapshot(std::min(deadline, now + std::chrono::seconds(1)), cancelled);
    if (result.code == SnapshotCode::PipelineFault)
    {
        observe_pipeline_fault_locked();
    }
    if (result.code == SnapshotCode::Ok)
    {
        result.generation = m_generation;
    }
    return result;
}

void CameraService::observe_pipeline_fault_locked()
{
    if (m_state == CameraServiceState::Streaming)
    {
        std::string bus_error;
        if (!m_controller.poll_bus(bus_error))
        {
            m_state = CameraServiceState::Faulted;
            m_lastError = bus_error;
            if (m_generation != std::numeric_limits<std::uint64_t>::max())
            {
                ++m_generation;
            }
        }
    }
}

CameraServiceStatus CameraService::status_locked() const
{
    return {m_state, m_requested, m_active, m_controller.frames(), m_generation, m_lastOperation,
            m_lastOperationSuccess, m_lastOperationStatus, m_lastError, m_processing,
            m_state == CameraServiceState::Streaming ? m_controller.negotiated_output()
                                                     : std::nullopt};
}

CameraServiceStatus CameraService::status()
{
    std::lock_guard<std::mutex> operation_lock(m_operationMutex);
    observe_pipeline_fault_locked();
    return status_locked();
}

} // namespace camstream

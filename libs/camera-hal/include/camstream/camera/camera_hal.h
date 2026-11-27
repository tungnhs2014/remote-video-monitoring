#ifndef CAMSTREAM_CAMERA_CAMERA_HAL_H
#define CAMSTREAM_CAMERA_CAMERA_HAL_H

/**
 * @file camera_hal.h
 * @brief Platform-independent Camera HAL public C operations.
 *
 * This header is the C-compatible boundary presented to upper layers. It
 * deliberately contains no Linux, V4L2, GStreamer, or backend-loader types.
 */

#include <camstream/camera/camera_types.h>

/* Clang-format 14 mis-indents declarations when C++ linkage braces are conditional. */
#ifdef __cplusplus
extern "C"
{
#endif
    // clang-format off

/**
 * @brief Acquires one process-wide reference to an explicit backend module.
 *
 * The first reference loads the module and validates its constructor
 * binding injection. Further references to the same path reuse that module. A
 * runtime fault caused by failed module cleanup rejects later load requests.
 * @param[in] backend_path Path to the ELF module; it must remain accessible through this call.
 * @return OK on acquisition; INVALID_ARGUMENT for an empty path; INVALID_STATE for a different active module
 * or a same-thread loader transition; RESOURCE_ERROR for loader failure or a faulted runtime;
 * INTERNAL_ERROR if path storage cannot be allocated.
 */
camstream_camera_status_t camstream_camera_hal_load_backend(const char* backend_path);

/**
 * @brief Releases one backend-module reference.
 *
 * A nonfinal release succeeds even while a camera exists. The final release
 * fails while a camera or create reservation remains; the reference is then
 * retained. Otherwise it unloads the module after all instances are destroyed.
 * A failed module close leaves the runtime faulted and unavailable.
 * @return OK on release; INVALID_STATE when no reference exists, final unload is protected, or this thread
 * recursively enters a loader transition; RESOURCE_ERROR if module cleanup fails.
 */
camstream_camera_status_t camstream_camera_hal_unload_backend(void);

/**
 * @brief Copies the last process-wide backend-loader diagnostic.
 * @param[out] buffer Caller-owned destination, including space for NUL.
 * @param[in] buffer_size Capacity of buffer in bytes.
 * @return OK when copied, or INVALID_ARGUMENT for a null or zero-capacity destination.
 * A later runtime operation may replace the diagnostic; callers must copy it before relying on it.
 */
camstream_camera_status_t camstream_camera_hal_get_last_error(char* buffer, uint32_t buffer_size);

/**
 * @brief Creates one opaque HAL camera through the active backend.
 * @param[out] camera Receives the caller-owned instance on success; set to NULL on failure.
 * @return OK on success, or a status describing missing runtime state, backend failure, or resource exhaustion.
 * The runtime reserves module lifetime across the backend create callback.
 */
camstream_camera_status_t camstream_camera_create(camstream_camera** camera);

/**
 * @brief Destroys one HAL camera and its backend instance.
 *
 * Destruction performs best-effort frame release, stop, and close before the
 * backend instance is destroyed. The module reference remains caller-owned
 * and must be released separately after all cameras are destroyed.
 */
void camstream_camera_destroy(camstream_camera* camera);

/** @brief Copies the validated backend name into caller-owned NUL-terminated storage.
 * @return OK, INVALID_ARGUMENT for invalid storage, or RESOURCE_ERROR if the buffer is too small.
 */
camstream_camera_status_t camstream_camera_get_backend_name(camstream_camera* camera, char* buffer, uint32_t buffer_size);

/** @brief Writes the active backend SPI version (v2 for push binding) to abi_version. */
camstream_camera_status_t camstream_camera_get_backend_abi_version(camstream_camera* camera, uint32_t* abi_version);

/** @brief Opens one bounded backend-specific source identifier from Created state.
 * @return OK on Open; INVALID_ARGUMENT for an invalid identifier, INVALID_STATE outside Created,
 * or the backend status on device failure.
 */
camstream_camera_status_t camstream_camera_open(camstream_camera* camera, const char* source_identifier);

/** @brief Closes an Open, Configured or Stopped source after all frames are released.
 * Created is already closed and returns OK. On callback failure the HAL keeps its state;
 * consult the backend diagnostic before deciding whether cleanup can be retried.
 */
camstream_camera_status_t camstream_camera_close(camstream_camera* camera);

/** @brief Reports bounded capabilities in Open or Configured state.
 * The caller initializes capabilities->abi_version and struct_size. Output is copied only on success.
 */
camstream_camera_status_t camstream_camera_get_capabilities(camstream_camera* camera, camstream_camera_capabilities_v1* capabilities);

/** @brief Returns one supported configuration by zero-based index while Open.
 * The caller initializes configuration->abi_version and struct_size. Output is copied only on success.
 */
camstream_camera_status_t camstream_camera_get_stream_configuration(
        camstream_camera* camera, uint32_t index, camstream_camera_stream_config_v1* configuration);

/** @brief Applies a request while Open and reports the backend-confirmed active mode.
 * Both structures carry valid ABI headers; active->abi_version and struct_size must be initialized
 * by the caller. The HAL enters Configured and copies active only on success.
 */
camstream_camera_status_t camstream_camera_configure(
        camstream_camera* camera, const camstream_camera_stream_config_v1* requested, camstream_camera_stream_config_v1* active);

/** @brief Starts frame delivery from Configured state; enters Started only on success. */
camstream_camera_status_t camstream_camera_start(camstream_camera* camera);

/** @brief Waits up to timeout_ms milliseconds while Started.
 * TIMEOUT means no frame became available within the bound; it is not a frame ownership transfer.
 */
camstream_camera_status_t camstream_camera_wait_frame(camstream_camera* camera, uint32_t timeout_ms);

/**
 * @brief Acquires temporary access to one backend-owned frame.
 *
 * The HAL validates backend metadata, assigns a HAL ownership token, and
 * rolls the backend acquisition back if the frame cannot be safely tracked.
 * @param[in] camera Started instance; calls on this instance are caller-serialized.
 * @param[out] frame Receives borrowed plane views and an opaque HAL token on success.
 * @return OK on success, or the backend/validation failure status. No token is published on failure.
 */
camstream_camera_status_t camstream_camera_acquire_frame(camstream_camera* camera, camstream_camera_frame_v1* frame);

/**
 * @brief Returns an outstanding frame token and invalidates its plane views.
 *
 * Unknown, stale, already-released, and different-camera tokens are rejected.
 * If backend release fails, the token and plane ownership remain outstanding
 * for a serialized retry or best-effort destruction.
 * @param[in] camera Owning instance; calls on this instance are caller-serialized.
 * @param[in] frame_token Token returned by a successful acquisition on this instance.
 * @return OK when ownership is returned; INVALID_ARGUMENT for an invalid token, INVALID_STATE outside Started,
 * or the backend failure status.
 */
camstream_camera_status_t camstream_camera_release_frame(camstream_camera* camera, uint64_t frame_token);

/** @brief Stops Started delivery after every outstanding frame is released.
 * A repeated call in Stopped returns OK. A failed backend stop leaves the HAL in Started.
 */
camstream_camera_status_t camstream_camera_stop(camstream_camera* camera);

/** @brief Copies the latest HAL or backend-instance diagnostic into caller-owned storage.
 * buffer_size includes the terminating NUL; later operations may replace the diagnostic.
 */
camstream_camera_status_t camstream_camera_get_last_error(camstream_camera* camera, char* buffer, uint32_t buffer_size);

// clang-format on
#ifdef __cplusplus
}
#endif

#endif

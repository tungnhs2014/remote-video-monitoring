#ifndef CAMSTREAM_CAMERA_CAMERA_HAL_H
#define CAMSTREAM_CAMERA_CAMERA_HAL_H

/**
 * @file camera_hal.h
 * @brief Platform-independent Camera HAL public C operations.
 *
 * This header is the C-compatible boundary presented to upper layers. It
 * deliberately contains no Linux, V4L2, GStreamer, or backend-loader types.
 * Calls on the same camera instance are serialized by its caller; module references are separate
 * from camera ownership. Callers provide live objects and accessible storage. Applicable NULL
 * arguments and ABI headers are validated as described per operation; the HAL cannot detect an
 * arbitrary dangling or inaccessible non-NULL pointer. Destroy accepts NULL as a no-op.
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
 * @param[in,out] camera Caller-owned instance, or NULL for a no-op. No status is returned for
 * best-effort cleanup, so a warning must not be interpreted as checked release success.
 */
void camstream_camera_destroy(camstream_camera* camera);

/** @brief Copies the validated backend name into caller-owned NUL-terminated storage.
 * @param[in] camera Owning HAL instance.
 * @param[out] buffer Caller-owned destination, including the terminating NUL.
 * @param[in] buffer_size Destination capacity in bytes.
 * @return OK, INVALID_ARGUMENT for invalid storage, or RESOURCE_ERROR if the buffer is too small.
 */
camstream_camera_status_t camstream_camera_get_backend_name(camstream_camera* camera, char* buffer, uint32_t buffer_size);

/** @brief Writes the active backend SPI version (v2 for push binding).
 * @param[in] camera Owning HAL instance.
 * @param[out] abi_version Receives the SPI version only on success.
 * @return OK or INVALID_ARGUMENT for a null argument.
 */
camstream_camera_status_t camstream_camera_get_backend_abi_version(camstream_camera* camera, uint32_t* abi_version);

/** @brief Opens one bounded backend-specific source identifier from Created state.
 * @param[in,out] camera Instance to transition to Open on success.
 * @param[in] source_identifier Nonempty, NUL-terminated identifier shorter than
 * CAMSTREAM_CAMERA_MAX_SOURCE_ID_SIZE; it is copied by the backend when needed.
 * @return OK on Open; INVALID_ARGUMENT for an invalid identifier, INVALID_STATE outside Created,
 * or the backend status on device failure.
 */
camstream_camera_status_t camstream_camera_open(camstream_camera* camera, const char* source_identifier);

/** @brief Closes an Open, Configured or Stopped source after all frames are released.
 * Created is already closed and returns OK. On callback failure the HAL keeps its state;
 * consult the backend diagnostic before deciding whether cleanup can be retried.
 * @param[in,out] camera Owning instance; Started must be stopped before checked Close.
 * @return OK on successful close, or the state/backend failure status.
 */
camstream_camera_status_t camstream_camera_close(camstream_camera* camera);

/** @brief Reports bounded capabilities in Open or Configured state.
 * The caller initializes capabilities->abi_version and struct_size. Output is copied only on success.
 * @param[in] camera Open or Configured instance.
 * @param[in,out] capabilities Caller-owned v1 storage with ABI version and at least its full size.
 * @return OK on success, INVALID_ARGUMENT for invalid storage, or state/backend failure.
 */
camstream_camera_status_t camstream_camera_get_capabilities(camstream_camera* camera, camstream_camera_capabilities_v1* capabilities);

/** @brief Returns one supported configuration by zero-based index while Open.
 * The caller initializes configuration->abi_version and struct_size. Output is copied only on success.
 * @param[in] camera Open instance.
 * @param[in] index Zero-based mode index from the reported capabilities.
 * @param[in,out] configuration Caller-owned v1 storage with ABI version and at least its full size.
 * @return OK on success, or argument/state/backend failure.
 */
camstream_camera_status_t camstream_camera_get_stream_configuration(
        camstream_camera* camera, uint32_t index, camstream_camera_stream_config_v1* configuration);

/** @brief Applies a request while Open and reports the backend-confirmed active mode.
 * Both structures carry valid ABI headers; active->abi_version and struct_size must be initialized
 * by the caller. The HAL enters Configured and copies active only on success.
 * @param[in,out] camera Open instance; transitions to Configured only on success.
 * @param[in] requested Valid v1 requested mode and source identifier.
 * @param[in,out] active Caller-owned v1 storage; receives driver-confirmed mode only on success.
 * @return OK on success, or argument/state/backend failure without a committed active output.
 */
camstream_camera_status_t camstream_camera_configure(
        camstream_camera* camera, const camstream_camera_stream_config_v1* requested, camstream_camera_stream_config_v1* active);

/** @brief Starts frame delivery from Configured state; enters Started only on success.
 * @param[in,out] camera Configured instance.
 * @return OK on success, or the state/backend failure status.
 */
camstream_camera_status_t camstream_camera_start(camstream_camera* camera);

/** @brief Waits up to timeout_ms milliseconds while Started.
 * TIMEOUT means no frame became available within the bound; it is not a frame ownership transfer.
 * @param[in] camera Started instance without unresolved ownership cleanup.
 * @param[in] timeout_ms Maximum wait in milliseconds.
 * @return OK when a frame may be available, TIMEOUT on the bound, or state/backend failure.
 */
camstream_camera_status_t camstream_camera_wait_frame(camstream_camera* camera, uint32_t timeout_ms);

/**
 * @brief Acquires temporary access to one backend-owned frame.
 *
 * The HAL validates backend metadata, assigns a HAL ownership token, and
 * rolls the backend acquisition back if the frame cannot be safely tracked.
 * @param[in] camera Started instance; calls on this instance are caller-serialized.
 * @param[in,out] frame Caller-owned output storage. Before calling, set abi_version to
 * CAMSTREAM_CAMERA_ABI_VERSION_V1 and struct_size to at least sizeof(camstream_camera_frame_v1).
 * On success, receives borrowed plane views and an opaque HAL token. The HAL does not modify this
 * storage or publish a token on failure; any previous contents remain the caller's responsibility.
 * @return OK on success, INVALID_ARGUMENT for an invalid ABI header or pointer, INVALID_STATE
 * outside Started or while ownership cleanup is unresolved, or the backend/validation failure status.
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
 * @param[in,out] camera Started or already Stopped instance; caller serializes this call.
 * @return OK on completed Stop, or a state/backend/ownership failure.
 */
camstream_camera_status_t camstream_camera_stop(camstream_camera* camera);

/** @brief Copies the latest HAL or backend-instance diagnostic into caller-owned storage.
 * buffer_size includes the terminating NUL; later operations may replace the diagnostic.
 * @param[in] camera Instance whose diagnostic is copied.
 * @param[out] buffer Caller-owned bounded destination.
 * @param[in] buffer_size Capacity in bytes, including the terminating NUL.
 * @return OK on a successful copy, or INVALID_ARGUMENT for invalid storage.
 */
camstream_camera_status_t camstream_camera_get_last_error(camstream_camera* camera, char* buffer, uint32_t buffer_size);

// clang-format on
#ifdef __cplusplus
}
#endif

#endif

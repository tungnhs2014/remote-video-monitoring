#ifndef CAMSTREAM_CAMERA_BACKEND_RUNTIME_H
#define CAMSTREAM_CAMERA_BACKEND_RUNTIME_H

#include <camstream/camera/camera_backend.h>

/* Keep the HAL's internal coordination symbols out of its public ELF ABI. */
#define CAMSTREAM_RUNTIME_PRIVATE __attribute__((visibility("hidden")))

CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_load_backend(
        const char* backend_path);

CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_unload_backend(void);

CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_copy_error(
        char* buffer, uint32_t buffer_size);

CAMSTREAM_RUNTIME_PRIVATE void camstream_runtime_set_error(const char* error);

/** @brief Pins the published backend binding across an unlocked camera_create callback.
 * @param[out] binding Receives the runtime-owned table on success; NULL on failure. Valid while
 * the reservation remains held and later while its committed HAL instance is live.
 * @return OK, INVALID_ARGUMENT for null output, INVALID_STATE without a loaded client reference,
 * or RESOURCE_ERROR when reservations are exhausted.
 * A successful reservation must be committed once after a HAL instance is ready, or canceled once
 * after any partially created backend instance has been destroyed. Final unload rejects active
 * reservations or live instances and retains the client reference for a later retry; it does not
 * wait for them. The runtime mutex is not held during backend callbacks.
 */
CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_reserve_create(
        const camstream_camera_binding_v2** binding);

/** Converts one create reservation into one live-instance reference. */
CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_commit_create(void);

/** Cancels a reservation only after partial backend cleanup has completed. */
CAMSTREAM_RUNTIME_PRIVATE camstream_camera_status_t camstream_runtime_cancel_create(void);

/** Drops the live-instance reference after backend destruction; the client reference remains. */
CAMSTREAM_RUNTIME_PRIVATE void camstream_runtime_record_destroy(void);

#undef CAMSTREAM_RUNTIME_PRIVATE

#endif

#ifndef CAMSTREAM_CAMERA_CAMERA_TYPES_H
#define CAMSTREAM_CAMERA_CAMERA_TYPES_H

/**
 * @file camera_types.h
 * @brief Platform-independent Camera HAL data types and constants.
 *
 * These definitions form the C-compatible data boundary used by the public
 * Camera HAL operations and the backend SPI. No backend or platform type is
 * exposed here.
 */

#include <stdint.h>

#define CAMSTREAM_CAMERA_ABI_VERSION_V1 UINT32_C(1)
#define CAMSTREAM_CAMERA_MAX_SOURCE_ID_SIZE UINT32_C(128)
#define CAMSTREAM_CAMERA_MAX_PLANES UINT32_C(4)

#define CAMSTREAM_CAMERA_FOURCC(a, b, c, d)                                                                                                \
    ((uint32_t)(uint8_t)(a) | ((uint32_t)(uint8_t)(b) << UINT32_C(8)) | ((uint32_t)(uint8_t)(c) << UINT32_C(16)) |                         \
            ((uint32_t)(uint8_t)(d) << UINT32_C(24)))

#define CAMSTREAM_CAMERA_PIXEL_FORMAT_YUYV CAMSTREAM_CAMERA_FOURCC('Y', 'U', 'Y', 'V')

/** @brief C-compatible status returned across the Camera HAL boundary. */
typedef int32_t camstream_camera_status_t;

#define CAMSTREAM_CAMERA_STATUS_OK ((camstream_camera_status_t)0)
#define CAMSTREAM_CAMERA_STATUS_TIMEOUT ((camstream_camera_status_t)1)
#define CAMSTREAM_CAMERA_STATUS_INVALID_ARGUMENT ((camstream_camera_status_t)-1)
#define CAMSTREAM_CAMERA_STATUS_INVALID_STATE ((camstream_camera_status_t)-2)
#define CAMSTREAM_CAMERA_STATUS_NOT_SUPPORTED ((camstream_camera_status_t)-3)
#define CAMSTREAM_CAMERA_STATUS_RESOURCE_ERROR ((camstream_camera_status_t)-4)
#define CAMSTREAM_CAMERA_STATUS_INTERNAL_ERROR ((camstream_camera_status_t)-5)

/**
 * @brief Platform-neutral stream configuration exchanged through the HAL.
 *
 * Callers initialize abi_version and struct_size before exchanging this
 * structure through the HAL. source_identifier is a bounded, NUL-terminated
 * backend-specific identifier and is not a platform device structure.
 * Width and height are pixels; frame_rate_numerator / frame_rate_denominator
 * express frames per second. Configure returns the backend-confirmed active
 * values, which may differ from the request.
 */
typedef struct camstream_camera_stream_config_v1
{
    uint32_t abi_version;
    uint32_t struct_size;
    char source_identifier[CAMSTREAM_CAMERA_MAX_SOURCE_ID_SIZE];
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint32_t frame_rate_numerator;
    uint32_t frame_rate_denominator;
    uint32_t reserved[4];
} camstream_camera_stream_config_v1;

/** @brief Bounded capability summary for indexed configuration discovery.
 * stream_config_count is the number of zero-based modes available while Open;
 * maximum_plane_count is bounded by CAMSTREAM_CAMERA_MAX_PLANES.
 */
typedef struct camstream_camera_capabilities_v1
{
    uint32_t abi_version;
    uint32_t struct_size;
    uint32_t stream_config_count;
    uint32_t maximum_plane_count;
    uint32_t reserved[4];
} camstream_camera_capabilities_v1;

/**
 * @brief One implementation-owned image plane borrowed by an acquired frame.
 *
 * data remains valid only until the enclosing frame is successfully released
 * through the HAL. The upper layer must not free or modify the storage.
 * allocation_size, bytes_used and stride are byte counts; stride is one row.
 */
typedef struct camstream_camera_plane_v1
{
    uint32_t abi_version;
    uint32_t struct_size;
    const uint8_t* data;
    uint64_t allocation_size;
    uint64_t bytes_used;
    uint32_t stride;
    uint32_t reserved[3];
} camstream_camera_plane_v1;

/**
 * @brief Temporary multi-plane frame access transferred by acquire_frame().
 *
 * frame_token is an opaque, process-unique HAL ownership token. It identifies
 * both the acquired frame and its originating camera, so another camera cannot
 * release it even when two backends use the same private token value. An
 * implementation may have multiple outstanding frames. All plane storage
 * remains implementation-owned and valid until the matching HAL release
 * operation succeeds. monotonic_timestamp_ns is in nanoseconds in the
 * backend's monotonic clock domain; it is not directly a GStreamer PTS.
 */
typedef struct camstream_camera_frame_v1
{
    uint32_t abi_version;
    uint32_t struct_size;
    uint64_t frame_token;
    uint64_t sequence_number;
    uint64_t monotonic_timestamp_ns;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint32_t plane_count;
    camstream_camera_plane_v1 planes[CAMSTREAM_CAMERA_MAX_PLANES];
    uint32_t reserved[4];
} camstream_camera_frame_v1;

/**
 * @brief Opaque Camera HAL instance owned by the caller after create().
 *
 * One instance owns its backend instance, lifecycle state, and every acquired
 * frame token. Calls on one instance must be serialized by the caller.
 */
typedef struct camstream_camera camstream_camera;

#endif

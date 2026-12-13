#ifndef CAMSTREAM_MEDIA_MEDIA_TYPES_H
#define CAMSTREAM_MEDIA_MEDIA_TYPES_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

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

struct MediaDimensions
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

inline bool operator==(MediaDimensions left, MediaDimensions right) noexcept
{
    return left.width == right.width && left.height == right.height;
}

/** @brief Per-session media processing. Missing dimensions bypass scaling. */
struct MediaProcessingConfig
{
    std::optional<MediaDimensions> scale;
    bool capture_enabled = false;
};

/** @brief Compare normalized committed processing requests. */
inline bool operator==(
        const MediaProcessingConfig& left, const MediaProcessingConfig& right) noexcept
{
    return left.scale == right.scale && left.capture_enabled == right.capture_enabled;
}

/** @brief Negotiated YUY2 output immediately before the sink or JPEG encoder. */
struct MediaVideoMode
{
    MediaDimensions size;
    std::uint32_t fps_numerator = 0;
    std::uint32_t fps_denominator = 0;
};

inline constexpr std::size_t MAX_SNAPSHOT_BYTES = 1024U * 1024U;
inline constexpr int MAX_SNAPSHOT_MESSAGE_BYTES = static_cast<int>(MAX_SNAPSHOT_BYTES) + 4096;

enum class SnapshotCode
{
    Ok,
    InvalidState,
    StaleGeneration,
    Timeout,
    Cancelled,
    ResourceExhausted,
    PipelineFault,
    InternalError
};

/** @brief On success owns one JPEG and reports its original dimensions and service generation. */
struct SnapshotResult
{
    SnapshotCode code = SnapshotCode::InternalError;
    MediaDimensions size;
    std::uint64_t generation = 0;
    std::vector<std::uint8_t> jpeg;
};

} // namespace camstream

#endif

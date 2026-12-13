#ifndef CAMSTREAM_MEDIA_SCALER_H
#define CAMSTREAM_MEDIA_SCALER_H

#include <camstream/media/media_types.h>

#include <gst/gst.h>

namespace camstream
{

bool valid_scale_size(MediaDimensions size) noexcept;
bool validate_downscale(MediaDimensions input, MediaDimensions output, std::string& error);
bool configure_scaler(
        GstElement* scaler, GstElement* filter, const MediaVideoMode& output, std::string& error);
std::optional<MediaVideoMode> negotiated_raw_mode(GstElement* element) noexcept;
bool same_video_mode(const MediaVideoMode& left, const MediaVideoMode& right) noexcept;

} // namespace camstream

#endif

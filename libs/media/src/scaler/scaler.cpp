#include "scaler.h"

#include <cstring>

namespace camstream
{

bool valid_scale_size(MediaDimensions size) noexcept
{
    return size.width >= 2U && size.width % 2U == 0U && size.width <= G_MAXINT &&
           size.height > 0U && size.height <= G_MAXINT &&
           static_cast<guint64>(size.width) * 2U * size.height <= G_MAXSIZE;
}

bool validate_downscale(MediaDimensions input, MediaDimensions output, std::string& error)
{
    if (!valid_scale_size(output) || output.width > input.width || output.height > input.height)
    {
        error = "Scaler requires representable YUY2 dimensions no larger than the active mode";
        return false;
    }
    // Each factor fits in 32 bits, so multiplying after promotion fits in uint64_t.
    if (static_cast<std::uint64_t>(input.width) * output.height !=
            static_cast<std::uint64_t>(input.height) * output.width)
    {
        error = "Scaler requires the active camera aspect ratio";
        return false;
    }
    return true;
}

bool configure_scaler(
        GstElement* scaler, GstElement* filter, const MediaVideoMode& output, std::string& error)
{
    // An explicit PAR propagates upstream through videoscale. camstreamsrc accepts only its
    // exact source caps, where omitted PAR means square pixels. Verify PAR after negotiation.
    // clang-format off
    GstCaps* caps = gst_caps_new_simple("video/x-raw",
            "format", G_TYPE_STRING, "YUY2",
            "width", G_TYPE_INT, static_cast<gint>(output.size.width),
            "height", G_TYPE_INT, static_cast<gint>(output.size.height),
            "framerate", GST_TYPE_FRACTION, static_cast<gint>(output.fps_numerator),
                    static_cast<gint>(output.fps_denominator),
            nullptr);
    // clang-format on
    if (caps == nullptr)
    {
        error = "Scaler could not allocate output caps";
        return false;
    }
    g_object_set(scaler, "add-borders", FALSE, nullptr);
    g_object_set(filter, "caps", caps, nullptr);
    gst_caps_unref(caps);
    return true;
}

std::optional<MediaVideoMode> negotiated_raw_mode(GstElement* element) noexcept
{
    GstPad* pad = gst_element_get_static_pad(element, "sink");
    if (pad == nullptr)
    {
        return std::nullopt;
    }
    GstCaps* caps = gst_pad_get_current_caps(pad);
    gst_object_unref(pad);
    if (caps == nullptr)
    {
        return std::nullopt;
    }

    const GstStructure* structure =
            gst_caps_is_fixed(caps) ? gst_caps_get_structure(caps, 0U) : nullptr;
    gint width = 0;
    gint height = 0;
    gint numerator = 0;
    gint denominator = 0;
    gint par_numerator = 1;
    gint par_denominator = 1;
    const char* format = structure ? gst_structure_get_string(structure, "format") : nullptr;
    const bool valid =
            format && std::strcmp(format, "YUY2") == 0 &&
            gst_structure_has_name(structure, "video/x-raw") &&
            gst_structure_get_int(structure, "width", &width) && width > 0 &&
            gst_structure_get_int(structure, "height", &height) && height > 0 &&
            gst_structure_get_fraction(structure, "framerate", &numerator, &denominator) &&
            numerator > 0 && denominator > 0 &&
            (!gst_structure_has_field(structure, "pixel-aspect-ratio") ||
                    (gst_structure_get_fraction(
                             structure, "pixel-aspect-ratio", &par_numerator, &par_denominator) &&
                            par_numerator == 1 && par_denominator == 1));
    gst_caps_unref(caps);
    if (!valid)
    {
        return std::nullopt;
    }
    return MediaVideoMode{{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)},
            static_cast<std::uint32_t>(numerator), static_cast<std::uint32_t>(denominator)};
}

bool same_video_mode(const MediaVideoMode& left, const MediaVideoMode& right) noexcept
{
    return left.size == right.size &&
           static_cast<std::uint64_t>(left.fps_numerator) * right.fps_denominator ==
                   static_cast<std::uint64_t>(right.fps_numerator) * left.fps_denominator;
}

} // namespace camstream

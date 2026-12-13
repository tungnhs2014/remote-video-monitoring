#ifndef CAMSTREAM_TEST_JPEG_DECODE_H
#define CAMSTREAM_TEST_JPEG_DECODE_H

#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>

#include <cstddef>
#include <memory>

inline bool decode_jpeg(const void* bytes, std::size_t size, int width, int height)
{
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> pipeline(
            gst_parse_launch("appsrc name=jpeg-in caps=image/jpeg ! jpegdec ! "
                             "appsink name=decoded sync=false async=false",
                    nullptr),
            gst_object_unref);
    if (!pipeline)
    {
        return false;
    }
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> source(
            gst_bin_get_by_name(GST_BIN(pipeline.get()), "jpeg-in"), gst_object_unref);
    std::unique_ptr<GstElement, decltype(&gst_object_unref)> sink(
            gst_bin_get_by_name(GST_BIN(pipeline.get()), "decoded"), gst_object_unref);
    if (!source || !sink)
    {
        return false;
    }
    bool decoded = false;
    if (gst_element_set_state(pipeline.get(), GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE)
    {
        GstBuffer* buffer = gst_buffer_new_allocate(nullptr, size, nullptr);
        if (buffer != nullptr)
        {
            gst_buffer_fill(buffer, 0, bytes, size);
            if (gst_app_src_push_buffer(GST_APP_SRC(source.get()), buffer) == GST_FLOW_OK)
            {
                std::unique_ptr<GstSample, decltype(&gst_sample_unref)> sample(
                        gst_app_sink_try_pull_sample(GST_APP_SINK(sink.get()), GST_SECOND),
                        gst_sample_unref);
                if (sample)
                {
                    const GstCaps* caps = gst_sample_get_caps(sample.get());
                    const GstStructure* mode = caps != nullptr && gst_caps_is_fixed(caps)
                                                       ? gst_caps_get_structure(caps, 0U)
                                                       : nullptr;
                    int actual_width = 0;
                    int actual_height = 0;
                    decoded = mode != nullptr && gst_structure_has_name(mode, "video/x-raw") &&
                              gst_structure_get_int(mode, "width", &actual_width) &&
                              gst_structure_get_int(mode, "height", &actual_height) &&
                              actual_width == width && actual_height == height;
                }
            }
        }
    }
    (void)gst_element_set_state(pipeline.get(), GST_STATE_NULL);
    return decoded;
}

#endif

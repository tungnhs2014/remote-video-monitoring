#ifndef CAMSTREAM_TEST_RTP_RECEIVER_H
#define CAMSTREAM_TEST_RTP_RECEIVER_H

#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <chrono>
#include <cstdint>
#include <cstdio>

namespace camstream::test
{

struct Receiver
{
    GstElement* pipeline = nullptr;
    GstElement* source = nullptr;
    GstElement* sink = nullptr;
    std::uint16_t port = 0U;

    ~Receiver()
    {
        close();
    }

    void close()
    {
        if (pipeline != nullptr)
        {
            (void)gst_element_set_state(pipeline, GST_STATE_NULL);
            (void)gst_element_get_state(pipeline, nullptr, nullptr, 2 * GST_SECOND);
        }
        if (source != nullptr)
        {
            gst_object_unref(source);
        }
        if (sink != nullptr)
        {
            gst_object_unref(sink);
        }
        if (pipeline != nullptr)
        {
            gst_object_unref(pipeline);
        }
        pipeline = nullptr;
        source = nullptr;
        sink = nullptr;
        port = 0U;
    }

    bool open(std::uint16_t requested_port = 0U)
    {
        close();
        GError* error = nullptr;
        pipeline = gst_parse_launch(
                "udpsrc name=network-in port=0 ! rtpjitterbuffer latency=100 drop-on-latency=true "
                "! "
                "rtpjpegdepay ! jpegdec ! appsink name=received sync=false max-buffers=4 drop=true",
                &error);
        if (error != nullptr)
        {
            std::fprintf(stderr, "receiver construction: %s\n", error->message);
            g_clear_error(&error);
            return false;
        }
        if (pipeline == nullptr)
        {
            return false;
        }
        source = gst_bin_get_by_name(GST_BIN(pipeline), "network-in");
        sink = gst_bin_get_by_name(GST_BIN(pipeline), "received");
        if (source == nullptr || sink == nullptr)
        {
            return false;
        }
        GstCaps* caps = gst_caps_from_string("application/"
                                             "x-rtp,media=(string)video,encoding-name=(string)JPEG,"
                                             "payload=(int)26,clock-rate=(int)90000");
        if (caps == nullptr)
        {
            return false;
        }
        g_object_set(source, "port", static_cast<gint>(requested_port), "reuse", FALSE, "caps",
                caps, nullptr);
        gst_caps_unref(caps);
        if (gst_element_set_state(pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE)
        {
            return false;
        }
        (void)gst_element_get_state(pipeline, nullptr, nullptr, 2 * GST_SECOND);
        gint allocated_port = 0;
        g_object_get(source, "port", &allocated_port, nullptr);
        if (allocated_port <= 0 || allocated_port > UINT16_MAX ||
                gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        {
            return false;
        }
        port = static_cast<std::uint16_t>(allocated_port);
        return true;
    }

    bool pull_frames(unsigned minimum, gint expected_width = 64, gint expected_height = 48)
    {
        GstClockTime previous = GST_CLOCK_TIME_NONE;
        for (unsigned index = 0U; index < minimum; ++index)
        {
            GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 4 * GST_SECOND);
            if (sample == nullptr)
            {
                return false;
            }
            GstBuffer* buffer = gst_sample_get_buffer(sample);
            GstCaps* caps = gst_sample_get_caps(sample);
            const GstStructure* structure = caps == nullptr || gst_caps_is_empty(caps)
                                                    ? nullptr
                                                    : gst_caps_get_structure(caps, 0U);
            gint width = 0;
            gint height = 0;
            const bool valid =
                    buffer != nullptr && gst_buffer_get_size(buffer) > 0U &&
                    GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer)) &&
                    (!GST_CLOCK_TIME_IS_VALID(previous) || GST_BUFFER_PTS(buffer) >= previous) &&
                    structure != nullptr && gst_structure_has_name(structure, "video/x-raw") &&
                    gst_structure_get_int(structure, "width", &width) &&
                    gst_structure_get_int(structure, "height", &height) &&
                    width == expected_width && height == expected_height;
            if (buffer != nullptr)
            {
                previous = GST_BUFFER_PTS(buffer);
            }
            gst_sample_unref(sample);
            if (!valid)
            {
                return false;
            }
        }
        return true;
    }

    bool measure(unsigned seconds)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
        GstClockTime first_pts = GST_CLOCK_TIME_NONE;
        GstClockTime last_pts = GST_CLOCK_TIME_NONE;
        unsigned frames = 0U;
        bool valid = true;
        gint width = 0;
        gint height = 0;
        while (std::chrono::steady_clock::now() < deadline)
        {
            GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 500 * GST_MSECOND);
            if (sample == nullptr)
            {
                continue;
            }
            GstBuffer* buffer = gst_sample_get_buffer(sample);
            GstCaps* caps = gst_sample_get_caps(sample);
            const GstStructure* structure = caps == nullptr || gst_caps_is_empty(caps)
                                                    ? nullptr
                                                    : gst_caps_get_structure(caps, 0U);
            if (buffer == nullptr || gst_buffer_get_size(buffer) == 0U ||
                    !GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer)) || structure == nullptr ||
                    !gst_structure_has_name(structure, "video/x-raw") ||
                    !gst_structure_get_int(structure, "width", &width) ||
                    !gst_structure_get_int(structure, "height", &height) ||
                    (GST_CLOCK_TIME_IS_VALID(last_pts) && GST_BUFFER_PTS(buffer) < last_pts))
            {
                valid = false;
            }
            else
            {
                if (!GST_CLOCK_TIME_IS_VALID(first_pts))
                {
                    first_pts = GST_BUFFER_PTS(buffer);
                }
                last_pts = GST_BUFFER_PTS(buffer);
                ++frames;
            }
            gst_sample_unref(sample);
        }
        std::printf("receiver_decoded_frames=%u interval_s=%u width=%d height=%d first_pts_ns=%llu "
                    "last_pts_ns=%llu\n",
                frames, seconds, width, height, static_cast<unsigned long long>(first_pts),
                static_cast<unsigned long long>(last_pts));
        return valid && frames > 0U;
    }
};

} // namespace camstream::test

#endif

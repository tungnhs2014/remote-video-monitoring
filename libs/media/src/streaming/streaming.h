#ifndef CAMSTREAM_MEDIA_STREAMING_H
#define CAMSTREAM_MEDIA_STREAMING_H

#include <camstream/media/media_types.h>

#include <gst/gst.h>

#include <atomic>

namespace camstream
{

// Owns output elements until bin insertion, then borrows them. The controller must quiesce the
// pipeline before removing observation and release the pipeline before clearing element handles.
class Streaming final
{
  public:
    bool create(MediaOutputMode mode, bool scale, bool split, std::string& error);
    bool configure(
            const MediaOutputConfig& output, const MediaVideoMode& expected, std::string& error);
    void add_to_pipeline(GstBin* bin, bool network, bool source_added);
    bool link(GstElement* source, bool network, GstPad* tee_pad);
    bool observe_encoded_frames();
    std::optional<MediaVideoMode> negotiated_output() const noexcept;

    void reset_frames() noexcept;
    std::uint64_t frames() const noexcept;
    void remove_observation() noexcept;
    void release_unparented_elements() noexcept;

  private:
    static void on_handoff(
            GstElement* sink, GstBuffer* buffer, GstPad* pad, gpointer context) noexcept;
    static GstPadProbeReturn on_encoded_frame(
            GstPad* pad, GstPadProbeInfo* info, gpointer context) noexcept;

    GstElement* m_sink = nullptr;
    GstElement* m_queue = nullptr;
    GstElement* m_encoder = nullptr;
    GstElement* m_payloader = nullptr;
    GstElement* m_scaler = nullptr;
    GstElement* m_scaleFilter = nullptr;
    GstPad* m_encodedPad = nullptr; // Owned reference until observation is removed.
    gulong m_encodedProbe = 0U;
    bool m_sinkAdded = false;
    bool m_queueAdded = false;
    bool m_encoderAdded = false;
    bool m_payloaderAdded = false;
    bool m_scalerAdded = false;
    bool m_scaleFilterAdded = false;
    // Callbacks count frames independently of the service operation mutex.
    std::atomic<std::uint64_t> m_frames{0};
};

} // namespace camstream

#endif

#include "media_controller.h"
#include "scaler/scaler.h"

#define CAMSTREAM_LOG_MODULE "controller"
#include <camstream/common/log.h>

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <thread>
#include <utility>

namespace camstream
{

namespace
{

bool valid_ipv4_destination(const std::string& host) noexcept
{
    in_addr address{};
    if (inet_pton(AF_INET, host.c_str(), &address) != 1)
    {
        return false;
    }
    const std::uint32_t value = ntohl(address.s_addr);
    return value >= UINT32_C(0x01000000) && value < UINT32_C(0xe0000000);
}

} // namespace

MediaController::MediaController() : MediaController(MediaOutputConfig{})
{
}

MediaController::MediaController(MediaOutputConfig media) : m_media(std::move(media))
{
    if ((m_media.mode != MediaOutputMode::Local && m_media.mode != MediaOutputMode::RtpJpeg) ||
            (m_media.mode == MediaOutputMode::Local &&
                    (!m_media.host.empty() || m_media.port != 0U)) ||
            (m_media.mode == MediaOutputMode::RtpJpeg &&
                    (!valid_ipv4_destination(m_media.host) || m_media.port == 0U)))
    {
        throw std::invalid_argument("invalid media output configuration");
    }
}

MediaController::~MediaController() noexcept
{
    std::string error;
    if (!stop(error))
    {
        CAM_LOGE("unsafe pipeline teardown: %s", error.c_str());
        std::abort(); // A borrowed HAL pointer must not survive its owning service.
    }
}

std::uint64_t MediaController::frames() const noexcept
{
    return m_streaming.frames();
}

bool MediaController::active() const noexcept
{
    return m_pipeline != nullptr;
}

#ifdef CAMSTREAM_PIPELINE_TESTING
void MediaController::fail_next_link_for_test() noexcept
{
    m_failLinkForTest = true;
}

void MediaController::fail_next_state_for_test() noexcept
{
    m_failStateForTest = true;
}
#endif

#ifdef CAMSTREAM_CONTROLLER_TESTING
bool MediaController::quiescence_started_for_test() const noexcept
{
    return m_quiescenceStarted.load(std::memory_order_acquire);
}
#endif

GstBusSyncReply MediaController::on_bus_message(
        GstBus* bus, GstMessage* message, gpointer context) noexcept
{
    (void)bus;
    auto* controller = static_cast<MediaController*>(context);
    if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_ERROR &&
            GST_MESSAGE_TYPE(message) != GST_MESSAGE_EOS)
    {
        return GST_BUS_PASS;
    }
    GError* detail = nullptr;
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
    {
        gst_message_parse_error(message, &detail, nullptr);
    }
    try
    {
        std::lock_guard<std::mutex> lock(controller->m_busErrorMutex);
        if (!controller->m_busFault.load(std::memory_order_relaxed))
        {
            std::snprintf(controller->m_busError, sizeof(controller->m_busError), "%s",
                    detail == nullptr ? "GStreamer EOS or error" : detail->message);
            controller->m_busFault.store(true, std::memory_order_release);
        }
    }
    catch (...)
    {
        controller->m_busFault.store(true, std::memory_order_release);
    }
    controller->m_capture.wake();
    g_clear_error(&detail);
    return GST_BUS_PASS;
}

bool MediaController::accepts(const camstream_camera_stream_config_v1& active, std::string& error,
        const MediaProcessingConfig& processing) const
{
    if (!validate_processing(processing, error))
    {
        return false;
    }
    constexpr const char* incompatible_mode =
            "camstreamsrc requires active YUYV, even width, representable dimensions and positive "
            "GStreamer framerate";
    if (active.abi_version != CAMSTREAM_CAMERA_ABI_VERSION_V1 ||
            active.struct_size < sizeof(active))
    {
        error = incompatible_mode;
        return false;
    }
    if (active.pixel_format != CAMSTREAM_CAMERA_PIXEL_FORMAT_YUYV || active.width < 2U ||
            (active.width & 1U) != 0U || active.width > G_MAXINT || active.height == 0U ||
            active.height > G_MAXINT)
    {
        error = incompatible_mode;
        return false;
    }
    if (active.frame_rate_numerator == 0U || active.frame_rate_numerator > G_MAXINT ||
            active.frame_rate_denominator == 0U || active.frame_rate_denominator > G_MAXINT)
    {
        error = incompatible_mode;
        return false;
    }
    if (static_cast<guint64>(active.width) * 2U * active.height > G_MAXSIZE)
    {
        error = incompatible_mode;
        return false;
    }
    const MediaDimensions input{active.width, active.height};
    if (processing.capture_enabled && (input.width > 1920U || input.height > 1080U))
    {
        error = "Snapshot input exceeds 1920x1080";
        return false;
    }
    if (processing.scale && !validate_downscale(input, *processing.scale, error))
    {
        return false;
    }
    const MediaDimensions output = processing.scale.value_or(input);
    if (m_media.mode == MediaOutputMode::RtpJpeg &&
            (output.width > 2040U || output.height > 2040U || output.width % 8U != 0U ||
                    output.height % 8U != 0U))
    {
        error = "RTP/JPEG requires active YUYV dimensions divisible by eight and no greater than "
                "2040";
        return false;
    }
    return true;
}

bool MediaController::validate_processing(
        const MediaProcessingConfig& processing, std::string& error) const
{
    error.clear();
    if (processing.scale && m_media.mode != MediaOutputMode::RtpJpeg)
    {
        error = "Scaler is supported only in RTP/JPEG mode";
        return false;
    }
    if (processing.scale && !valid_scale_size(*processing.scale))
    {
        error = "Invalid scaler dimensions";
        return false;
    }
    if (processing.scale &&
            (processing.scale->width > 2040U || processing.scale->height > 2040U ||
                    processing.scale->width % 8U != 0U || processing.scale->height % 8U != 0U))
    {
        error = "RTP/JPEG scaler output requires dimensions divisible by eight and at most 2040";
        return false;
    }
    return true;
}

std::optional<MediaVideoMode> MediaController::negotiated_output() const noexcept
{
    return m_pipeline == nullptr ? std::nullopt : m_streaming.negotiated_output();
}

SnapshotResult MediaController::snapshot(
        std::chrono::steady_clock::time_point deadline, const std::function<bool()>& cancelled)
{
    if (m_tee == nullptr)
    {
        SnapshotResult result;
        result.code = SnapshotCode::InvalidState;
        return result;
    }
    return m_capture.snapshot(m_pipeline, deadline, cancelled, m_busFault);
}

bool MediaController::create_elements(
        bool scale, bool capture, MediaDimensions input, std::string& error)
{
    m_pipeline = gst_pipeline_new("camstream-m5-session");
    m_source = CAMSTREAM_SRC(gst_element_factory_make("camstreamsrc", "camera"));
    const bool output_created = m_streaming.create(m_media.mode, scale, capture, error);
    if (m_pipeline == nullptr || m_source == nullptr || !output_created)
    {
        if (error.empty())
        {
            error = "required GStreamer pipeline or element factory unavailable";
        }
        return false;
    }
    if (capture)
    {
        m_tee = gst_element_factory_make("tee", "raw-media-tee");
        if (m_tee == nullptr || !m_capture.create(input))
        {
            error = "Required snapshot branch factory unavailable";
            return false;
        }
    }
    return true;
}

bool MediaController::wait_for_scaled_output(const MediaVideoMode& expected, std::string& error)
{
    // A no-preroll UDP sink can reach PLAYING before the first buffer negotiates the scaler.
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 1s;
    for (;;)
    {
        if (!poll_bus(error))
        {
            return false;
        }
        if (m_streaming.frames() != 0U)
        {
            const auto actual = negotiated_output();
            if (actual && same_video_mode(*actual, expected))
            {
                return true;
            }
            error = "Negotiated scaler output does not match the configured YUY2 mode";
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline)
        {
            error = "Timed out waiting for the first scaled JPEG";
            return false;
        }
        std::this_thread::sleep_for(10ms);
    }
}

bool MediaController::build_graph(std::string& error)
{
    const bool network = m_media.mode == MediaOutputMode::RtpJpeg;
    m_sourceAdded = gst_bin_add(GST_BIN(m_pipeline), GST_ELEMENT(m_source));
    if (m_tee != nullptr)
    {
        m_teeAdded = m_sourceAdded && gst_bin_add(GST_BIN(m_pipeline), m_tee);
    }
    m_streaming.add_to_pipeline(
            GST_BIN(m_pipeline), network, m_tee != nullptr ? m_teeAdded : m_sourceAdded);

    bool force_link_failure = false;
#ifdef CAMSTREAM_PIPELINE_TESTING
    force_link_failure = std::exchange(m_failLinkForTest, false);
#endif
    bool linked = false;
    if (!force_link_failure && m_sourceAdded)
    {
        if (m_tee == nullptr)
        {
            linked = m_streaming.link(GST_ELEMENT(m_source), network, nullptr);
        }
        else if (m_teeAdded && gst_element_link(GST_ELEMENT(m_source), m_tee))
        {
            m_outputPad = gst_element_request_pad_simple(m_tee, "src_%u");
            linked = m_outputPad != nullptr &&
                     m_streaming.link(GST_ELEMENT(m_source), network, m_outputPad) &&
                     m_capture.attach(GST_BIN(m_pipeline), m_tee);
        }
    }
    if (!linked)
    {
        error = "GStreamer media graph construction or link failed";
        return false;
    }
    if (network && !m_streaming.observe_encoded_frames())
    {
        error = "JPEG encoder frame observation could not be installed";
    }
    m_bus = gst_element_get_bus(m_pipeline);
    if (m_bus != nullptr)
    {
        gst_bus_set_sync_handler(m_bus, on_bus_message, this, nullptr);
    }
    // Linking completed; later startup checks still run when probe setup reported an error.
    return true;
}

bool MediaController::enter_playing(std::string& error)
{
    bool force_state_failure = false;
#ifdef CAMSTREAM_PIPELINE_TESTING
    force_state_failure = std::exchange(m_failStateForTest, false);
#endif
    if (!error.empty())
    {
        return false;
    }
    if (m_bus == nullptr || force_state_failure ||
            gst_element_set_state(m_pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    {
        error = "GStreamer pipeline could not enter PLAYING";
        return false;
    }
    GstState state = GST_STATE_VOID_PENDING;
    if (gst_element_get_state(m_pipeline, &state, nullptr, 5 * GST_SECOND) !=
                    GST_STATE_CHANGE_SUCCESS ||
            state != GST_STATE_PLAYING)
    {
        error = "GStreamer pipeline did not reach PLAYING";
        return false;
    }
    return poll_bus(error);
}

bool MediaController::start(camstream_camera* camera,
        const camstream_camera_stream_config_v1& active, const std::string& plugin_path,
        std::string& error, const MediaProcessingConfig& processing)
{
    error.clear();
    if (m_pipeline != nullptr || camera == nullptr || plugin_path.empty())
    {
        error = "pipeline start requires an idle controller, camera and plugin path";
        return false;
    }
    if (!accepts(active, error, processing))
    {
        return false;
    }

    if (!gst_is_initialized())
    {
        GError* init_error = nullptr;
        if (!gst_init_check(nullptr, nullptr, &init_error))
        {
            error = init_error == nullptr ? "GStreamer initialization failed" : init_error->message;
            g_clear_error(&init_error);
            return false;
        }
    }
    GError* plugin_error = nullptr;
    m_plugin = gst_plugin_load_file(plugin_path.c_str(), &plugin_error);
    if (m_plugin == nullptr)
    {
        error = plugin_error == nullptr ? "camstreamsrc plugin load failed" : plugin_error->message;
        g_clear_error(&plugin_error);
        return false;
    }

    const MediaDimensions input{active.width, active.height};
    const MediaVideoMode expected{processing.scale.value_or(input), active.frame_rate_numerator,
            active.frame_rate_denominator};
    const bool scale = !(expected.size == input);
    if (create_elements(scale, processing.capture_enabled, input, error))
    {
        if (!camstream_src_bind(m_source, camera, &active))
        {
            error = "camstreamsrc rejected the active HAL session";
        }
        else
        {
            m_bound = true;
            m_streaming.reset_frames();
#ifdef CAMSTREAM_CONTROLLER_TESTING
            m_quiescenceStarted.store(false, std::memory_order_release);
#endif
            m_busFault.store(false, std::memory_order_relaxed);
            m_busError[0] = '\0';
            if (m_streaming.configure(m_media, expected, error) && build_graph(error) &&
                    enter_playing(error) && (!scale || wait_for_scaled_output(expected, error)))
            {
                if (processing.capture_enabled)
                {
                    m_capture.open_admission();
                }
                return true;
            }
        }
    }

    std::string cleanup_error;
    if (!stop(cleanup_error))
    {
        error += "; cleanup: " + cleanup_error;
    }
    CAM_LOGE("start failed: %s", error.c_str());
    return false;
}

bool MediaController::stop(std::string& error)
{
    if (m_pipeline == nullptr)
    {
        release_objects();
        return true;
    }
    std::string bus_error;
    if (!poll_bus(bus_error))
    {
        error = bus_error;
    }
    if (m_tee != nullptr)
    {
        m_capture.close_admission();
    }
    if (m_source != nullptr)
    {
        camstream_src_request_stop(m_source);
    }
#ifdef CAMSTREAM_CONTROLLER_TESTING
    m_quiescenceStarted.store(true, std::memory_order_release);
#endif
    if (gst_element_set_state(m_pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE)
    {
        error = "pipeline could not enter NULL; HAL context retained";
        return false;
    }
    GstState final_state = GST_STATE_VOID_PENDING;
    if (gst_element_get_state(m_pipeline, &final_state, nullptr, 5 * GST_SECOND) !=
                    GST_STATE_CHANGE_SUCCESS ||
            final_state != GST_STATE_NULL)
    {
        error = "pipeline did not quiesce; HAL context retained";
        return false;
    }
    bus_error.clear();
    if (!poll_bus(bus_error) && error.empty())
    {
        error = bus_error;
    }
    if (m_bound && (!camstream_src_retry_pending_release(m_source) ||
                           !camstream_src_bind(m_source, nullptr, nullptr)))
    {
        error = "pending HAL frame release or source unbind failed; HAL context retained";
        return false;
    }
    m_bound = false;
    release_objects();
    return true;
}

bool MediaController::poll_bus(std::string& error)
{
    if (m_bus == nullptr)
    {
        return true;
    }
    bool healthy = true;
    GstMessage* message = nullptr;
    while ((message = gst_bus_pop(m_bus)) != nullptr)
    {
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
        {
            GError* detail = nullptr;
            gchar* debug = nullptr;
            gst_message_parse_error(message, &detail, &debug);
            if (healthy)
            {
                error = detail == nullptr ? "GStreamer error" : detail->message;
            }
            healthy = false;
            CAM_LOGE("bus error: %s; debug=%s", detail == nullptr ? "unknown" : detail->message,
                    debug == nullptr ? "" : debug);
            g_clear_error(&detail);
            g_free(debug);
        }
        else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS && healthy)
        {
            error = "GStreamer EOS";
            healthy = false;
        }
        gst_message_unref(message);
    }
    if (m_busFault.load(std::memory_order_acquire))
    {
        std::lock_guard<std::mutex> lock(m_busErrorMutex);
        if (healthy)
        {
            error = m_busError[0] == '\0' ? "GStreamer bus fault" : m_busError;
        }
        healthy = false;
    }
    return healthy;
}

void MediaController::release_objects() noexcept
{
    m_capture.detach(m_tee);
    if (m_outputPad != nullptr)
    {
        gst_element_release_request_pad(m_tee, m_outputPad);
        gst_object_unref(m_outputPad);
        m_outputPad = nullptr;
    }
    m_streaming.remove_observation();
    if (m_bus != nullptr)
    {
        gst_bus_set_sync_handler(m_bus, nullptr, nullptr, nullptr);
        gst_object_unref(m_bus);
        m_bus = nullptr;
    }
    if (m_pipeline != nullptr)
    {
        gst_object_unref(m_pipeline);
        m_pipeline = nullptr;
    }
    if (m_source != nullptr && !m_sourceAdded)
    {
        gst_object_unref(m_source);
    }
    m_streaming.release_unparented_elements();
    m_capture.release_unparented_elements();
    if (m_tee != nullptr && !m_teeAdded)
    {
        gst_object_unref(m_tee);
    }
    m_tee = nullptr;
    m_teeAdded = false;
    m_source = nullptr;
    m_sourceAdded = false;
    if (m_plugin != nullptr)
    {
        gst_object_unref(m_plugin);
        m_plugin = nullptr;
    }
}

} // namespace camstream

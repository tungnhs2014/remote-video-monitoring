#include <camstream/service/camera_service.h>

#include "../media/jpeg_test_decode.h"
#include "../media/rtp_test_receiver.h"
#include "media_controller.h"

#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace
{

using camstream::test::Receiver;

bool expect(bool condition, const char* step)
{
    if (!condition)
    {
        std::fprintf(stderr, "Network pipeline test failed: %s\n", step);
    }
    return condition;
}

bool expect_stage(bool condition, const char* scenario, unsigned cycle, const char* stage)
{
    if (!condition)
    {
        std::fprintf(
                stderr, "Network pipeline test failed: %s cycle %u: %s\n", scenario, cycle, stage);
    }
    return condition;
}

bool parse_number(const char* text, unsigned long maximum, unsigned long& value)
{
    if (text == nullptr || *text == '\0')
    {
        return false;
    }
    for (const char* digit = text; *digit != '\0'; ++digit)
    {
        if (*digit < '0' || *digit > '9')
        {
            return false;
        }
    }
    errno = 0;
    char* end = nullptr;
    value = std::strtoul(text, &end, 10);
    return errno == 0 && *end == '\0' && value > 0UL && value <= maximum;
}

camstream_camera_stream_config_v1 request()
{
    camstream_camera_stream_config_v1 config{};
    config.abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1;
    config.struct_size = sizeof(config);
    std::memcpy(config.source_identifier, "simulated0", sizeof("simulated0"));
    config.width = 64U;
    config.height = 48U;
    config.pixel_format = CAMSTREAM_CAMERA_PIXEL_FORMAT_YUYV;
    config.frame_rate_numerator = 30U;
    config.frame_rate_denominator = 1U;
    return config;
}

camstream::MediaOutputConfig network_output(std::uint16_t port)
{
    return {camstream::MediaOutputMode::RtpJpeg, "127.0.0.1", port};
}

bool wait_for_frames(camstream::CameraService& service, std::uint64_t minimum)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < deadline)
    {
        const camstream::CameraServiceStatus status = service.status();
        if (status.state == camstream::CameraServiceState::Faulted)
        {
            return false;
        }
        if (status.state == camstream::CameraServiceState::Streaming && status.frames >= minimum)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

struct HalSession
{
    camstream_camera* camera = nullptr;
    camstream_camera_stream_config_v1 active{};
    bool loaded = false;
    bool opened = false;
    bool started = false;

    bool open(const std::string& backend)
    {
        if (camstream_camera_hal_load_backend(backend.c_str()) != CAMSTREAM_CAMERA_STATUS_OK)
        {
            return false;
        }
        loaded = true;
        if (camstream_camera_create(&camera) != CAMSTREAM_CAMERA_STATUS_OK ||
                camstream_camera_open(camera, "simulated0") != CAMSTREAM_CAMERA_STATUS_OK)
        {
            return false;
        }
        opened = true;
        active.abi_version = CAMSTREAM_CAMERA_ABI_VERSION_V1;
        active.struct_size = sizeof(active);
        const camstream_camera_stream_config_v1 requested = request();
        if (camstream_camera_configure(camera, &requested, &active) != CAMSTREAM_CAMERA_STATUS_OK ||
                camstream_camera_start(camera) != CAMSTREAM_CAMERA_STATUS_OK)
        {
            return false;
        }
        started = true;
        return true;
    }

    bool close()
    {
        bool clean = true;
        if (started)
        {
            if (camstream_camera_stop(camera) == CAMSTREAM_CAMERA_STATUS_OK)
            {
                started = false;
            }
            else
            {
                clean = false;
            }
        }
        if (!started && opened)
        {
            clean = camstream_camera_close(camera) == CAMSTREAM_CAMERA_STATUS_OK && clean;
            opened = false;
        }
        if (camera != nullptr)
        {
            camstream_camera_destroy(camera);
            camera = nullptr;
        }
        if (loaded)
        {
            clean = camstream_camera_hal_unload_backend() == CAMSTREAM_CAMERA_STATUS_OK && clean;
            loaded = false;
        }
        return clean;
    }

    ~HalSession()
    {
        (void)close();
    }
};

bool invalid_settings()
{
    auto rejected = [](camstream::MediaOutputConfig media)
    {
        try
        {
            camstream::CameraService service(std::move(media));
            (void)service;
        }
        catch (const std::invalid_argument&)
        {
            return true;
        }
        return false;
    };
    return rejected({camstream::MediaOutputMode::Local, "127.0.0.1", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "not-an-ip", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "0.0.0.1", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "224.0.0.1", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "240.0.0.1", 5004U}) &&
           rejected({camstream::MediaOutputMode::RtpJpeg, "127.0.0.1", 0U});
}

bool active_mode_contract()
{
    camstream::MediaController local;
    camstream::MediaController network(network_output(50085U));
    std::string error;
    camstream_camera_stream_config_v1 valid = request();
    valid.width = 640U;
    valid.height = 480U;
    valid.frame_rate_numerator = 15U;
    if (!local.accepts(valid, error) || !network.accepts(valid, error))
    {
        return false;
    }

    const auto rejected_by_both = [&](const camstream_camera_stream_config_v1& active)
    { return !local.accepts(active, error) && !network.accepts(active, error); };
    camstream_camera_stream_config_v1 invalid = valid;
    invalid.abi_version = 0U;
    if (!rejected_by_both(invalid))
    {
        return false;
    }
    invalid = valid;
    invalid.struct_size = static_cast<std::uint32_t>(sizeof(invalid) - 1U);
    if (!rejected_by_both(invalid))
    {
        return false;
    }
    invalid = valid;
    invalid.pixel_format = CAMSTREAM_CAMERA_FOURCC('N', 'V', '1', '2');
    if (!rejected_by_both(invalid))
    {
        return false;
    }
    for (std::uint32_t width : {0U, 1U, 3U, static_cast<std::uint32_t>(G_MAXINT) + 1U})
    {
        invalid = valid;
        invalid.width = width;
        if (!rejected_by_both(invalid))
        {
            return false;
        }
    }
    for (std::uint32_t height : {0U, static_cast<std::uint32_t>(G_MAXINT) + 1U})
    {
        invalid = valid;
        invalid.height = height;
        if (!rejected_by_both(invalid))
        {
            return false;
        }
    }
    for (std::uint32_t rate : {0U, static_cast<std::uint32_t>(G_MAXINT) + 1U})
    {
        invalid = valid;
        invalid.frame_rate_numerator = rate;
        if (!rejected_by_both(invalid))
        {
            return false;
        }
        invalid = valid;
        invalid.frame_rate_denominator = rate;
        if (!rejected_by_both(invalid))
        {
            return false;
        }
    }
    invalid = valid;
    invalid.width = 66U;
    if (!local.accepts(invalid, error) || network.accepts(invalid, error))
    {
        return false;
    }
    invalid = valid;
    invalid.width = 65536U;
    invalid.height = 32768U;
    const bool representable = sizeof(gsize) > sizeof(std::uint32_t);
    return local.accepts(invalid, error) == representable && !network.accepts(invalid, error);
}

bool local_regression(const std::string& backend, const std::string& plugin)
{
    camstream::CameraService service;
    return expect_stage(service.configure(backend, plugin, request()).success, "local", 1U,
                   "Configure") &&
           expect_stage(service.start().success, "local", 1U, "Start") &&
           expect_stage(wait_for_frames(service, 3U), "local", 1U, "wait") &&
           expect_stage(service.stop().success, "local", 1U, "Stop") &&
           expect_stage(service.status().state == camstream::CameraServiceState::Idle, "local", 1U,
                   "final Status");
}

bool network_loopback(const std::string& backend, const std::string& plugin)
{
    Receiver receiver;
    if (!receiver.open())
    {
        return expect_stage(false, "RTP/JPEG", 1U, "receiver setup");
    }
    const std::uint16_t port = receiver.port;
    camstream::CameraService service(network_output(port));
    for (unsigned cycle = 0U; cycle < 2U; ++cycle)
    {
        const unsigned cycle_number = cycle + 1U;
        if (!expect_stage(service.configure(backend, plugin, request()).success, "RTP/JPEG",
                    cycle_number, "Configure") ||
                !expect_stage(service.start().success, "RTP/JPEG", cycle_number, "Start") ||
                !expect_stage(wait_for_frames(service, 3U), "RTP/JPEG", cycle_number, "wait") ||
                !expect_stage(
                        receiver.pull_frames(2U), "RTP/JPEG", cycle_number, "receive/decode") ||
                !expect_stage(service.stop().success, "RTP/JPEG", cycle_number, "Stop") ||
                !expect_stage(service.status().state == camstream::CameraServiceState::Idle,
                        "RTP/JPEG", cycle_number, "final Status"))
        {
            return false;
        }
        if (cycle == 0U)
        {
            receiver.close(); // Discard jitterbuffer and decoder state from the previous RTP
                              // session.
            if (!receiver.open(port))
            {
                return expect_stage(false, "RTP/JPEG", cycle_number, "receiver restart");
            }
        }
    }
    return true;
}

bool no_receiver(const std::string& backend, const std::string& plugin)
{
    camstream::CameraService service(network_output(50082U));
    return expect_stage(service.configure(backend, plugin, request()).success, "no receiver", 1U,
                   "Configure") &&
           expect_stage(service.start().success, "no receiver", 1U, "Start") &&
           expect_stage(wait_for_frames(service, 3U), "no receiver", 1U, "wait") &&
           expect_stage(service.stop().success, "no receiver", 1U, "Stop");
}

bool fault_cleanup(const std::string& backend, const std::string& plugin)
{
    HalSession session;
    if (!session.open(backend))
    {
        return false;
    }
    camstream::MediaController controller(network_output(50083U));
    std::string error;
    camstream_camera_stream_config_v1 unsupported = session.active;
    unsupported.width = 66U;
    if (controller.accepts(unsupported, error) ||
            controller.start(session.camera, unsupported, plugin, error))
    {
        return false;
    }
    controller.fail_next_link_for_test();
    if (controller.start(session.camera, session.active, plugin, error) || controller.active())
    {
        return false;
    }
    controller.fail_next_state_for_test();
    if (controller.start(session.camera, session.active, plugin, error) || controller.active())
    {
        return false;
    }
    if (!controller.start(session.camera, session.active, plugin, error))
    {
        return false;
    }
    const bool stopped = controller.stop(error) && !controller.active();
    return stopped && session.close();
}

void remove_factory(const char* name)
{
    GstRegistry* registry = gst_registry_get();
    GstPluginFeature* factory = gst_registry_lookup_feature(registry, name);
    if (factory != nullptr)
    {
        gst_registry_remove_feature(registry, factory);
        gst_object_unref(factory);
    }
}

bool missing_encoder(const std::string& backend, const std::string& plugin)
{
    remove_factory("jpegenc");
    camstream::CameraService service(network_output(50084U));
    return service.configure(backend, plugin, request()).success && !service.start().success &&
           service.status().state == camstream::CameraServiceState::Idle && service.stop().success;
}

bool optional_branch_rollback(const std::string& backend, const std::string& plugin, bool capture)
{
    remove_factory(capture ? "appsink" : "videoscale");
    camstream::CameraService service(
            capture ? camstream::MediaOutputConfig{} : network_output(50086U));
    camstream::MediaProcessingConfig processing;
    processing.capture_enabled = capture;
    if (!capture)
    {
        processing.scale = camstream::MediaDimensions{32U, 24U};
    }
    if (!service.configure(backend, plugin, request(), std::nullopt, processing).success)
    {
        return false;
    }
    const auto failure = service.start();
    return !failure.success &&
           failure.detail.find(capture ? "snapshot branch factory" : "scaler videoscale") !=
                   std::string::npos &&
           service.status().state == camstream::CameraServiceState::Idle &&
           service.configure(backend, plugin, request()).success && service.start().success &&
           service.stop().success;
}

bool scaler_timeout(const std::string& backend, const std::string& plugin)
{
    camstream::CameraService service(network_output(50087U));
    auto mode = request();
    std::strcpy(mode.source_identifier, "scaled-wait-timeout");
    const camstream::MediaProcessingConfig scaled{camstream::MediaDimensions{32U, 24U}};
    if (!service.configure(backend, plugin, mode, std::nullopt, scaled).success)
    {
        return false;
    }
    const auto failed = service.start();
    const auto status = service.status();
    return !failed.success &&
           failed.detail.find("Timed out waiting for the first scaled JPEG") != std::string::npos &&
           status.state == camstream::CameraServiceState::Idle && !status.media &&
           !status.effective_output;
}

bool scaler_regression(const std::string& backend, const std::string& plugin)
{
    Receiver receiver;
    HalSession session;
    if (!receiver.open() || !session.open(backend))
    {
        return false;
    }
    camstream::MediaController network(network_output(receiver.port));
    camstream::MediaController local;
    const camstream::MediaProcessingConfig scaled{camstream::MediaDimensions{32U, 24U}};
    const camstream::MediaProcessingConfig equal{camstream::MediaDimensions{64U, 48U}};
    std::string error;
    for (const auto invalid :
            {camstream::MediaDimensions{0U, 24U}, {31U, 24U}, {128U, 96U}, {32U, 32U}, {16U, 12U}})
    {
        if (!expect(!network.accepts(session.active, error, {invalid}), "reject scale dimensions"))
        {
            return false;
        }
    }
    auto large = session.active;
    large.width = 4096U;
    large.height = 3072U;
    if (!expect(!local.accepts(session.active, error, scaled), "reject Local scaler") ||
            !expect(!network.accepts(large, error), "reject unscaled oversized RTP output") ||
            !expect(network.accepts(large, error, {camstream::MediaDimensions{1024U, 768U}}),
                    "allow scaled RTP output from a larger camera mode"))
    {
        return false;
    }
    network.fail_next_link_for_test();
    if (!expect(!network.start(session.camera, session.active, plugin, error, scaled) &&
                        !network.active(),
                "scaled branch link rollback") ||
            !expect(network.start(session.camera, session.active, plugin, error, scaled),
                    "start scaled branch") ||
            !expect(receiver.pull_frames(3U, 32, 24), "decode scaled 32x24 RTP/JPEG"))
    {
        return false;
    }
    const auto negotiated = network.negotiated_output();
    if (!expect(negotiated && negotiated->size == *scaled.scale, "observed scaled encoder input") ||
            !expect(network.stop(error), "stop scaled branch"))
    {
        return false;
    }
    receiver.close();
    if (!receiver.open())
    {
        return false;
    }
    camstream::MediaController bypass(network_output(receiver.port));
    return expect(bypass.start(session.camera, session.active, plugin, error, equal),
                   "start equal-dimension bypass") &&
           expect(receiver.pull_frames(2U), "decode bypassed 64x48 RTP/JPEG") &&
           expect(bypass.stop(error), "stop bypass branch") && session.close();
}

bool capture_regression(const std::string& backend, const std::string& plugin)
{
    using namespace std::chrono_literals;
    const auto deadline = [] { return std::chrono::steady_clock::now() + 1s; };
    Receiver receiver;
    HalSession session;
    if (!receiver.open() || !session.open(backend))
    {
        return false;
    }
    camstream::MediaController local;
    std::string error;
    const camstream::MediaProcessingConfig capture_only{std::nullopt, true};
    if (!expect(local.snapshot(deadline()).code == camstream::SnapshotCode::InvalidState,
                "capture before Start") ||
            !expect(local.start(session.camera, session.active, plugin, error),
                    "start capture-disabled local") ||
            !expect(local.snapshot(deadline()).code == camstream::SnapshotCode::InvalidState,
                    "capture disabled") ||
            !expect(local.stop(error), "stop capture-disabled local") ||
            !expect(local.start(session.camera, session.active, plugin, error, capture_only),
                    "start capture-enabled local"))
    {
        return false;
    }
    auto check_snapshot = [&](camstream::MediaController& controller)
    {
        const auto result = controller.snapshot(deadline());
        return expect(result.code == camstream::SnapshotCode::Ok &&
                              result.size == camstream::MediaDimensions{64U, 48U} &&
                              decode_jpeg(result.jpeg.data(), result.jpeg.size(), 64, 48),
                "decode original 64x48 snapshot");
    };
    if (!check_snapshot(local) || !check_snapshot(local) ||
            !expect(local.stop(error), "stop capture-enabled local") ||
            !expect(local.snapshot(deadline()).code == camstream::SnapshotCode::InvalidState,
                    "capture after Stop"))
    {
        return false;
    }

    {
        camstream::MediaController capture_network(network_output(receiver.port));
        if (!expect(capture_network.start(
                            session.camera, session.active, plugin, error, capture_only),
                    "start unscaled network capture") ||
                !expect(receiver.pull_frames(3U), "decode original network dimensions") ||
                !check_snapshot(capture_network) ||
                !expect(receiver.pull_frames(8U), "decode unscaled network video after capture") ||
                !expect(capture_network.stop(error), "stop unscaled network capture"))
        {
            return false;
        }
    }
    receiver.close();
    if (!receiver.open())
    {
        return false;
    }
    camstream::MediaController network(network_output(receiver.port));
    const camstream::MediaProcessingConfig combined{camstream::MediaDimensions{32U, 24U}, true};
    return expect(network.start(session.camera, session.active, plugin, error, combined),
                   "start combined scaler and capture") &&
           expect(receiver.pull_frames(3U, 32, 24), "decode scaled video before snapshot") &&
           check_snapshot(network) &&
           expect(receiver.pull_frames(8U, 32, 24), "decode scaled video after snapshot") &&
           expect(network.stop(error), "stop combined pipeline") && session.close();
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc == 4 && std::strcmp(argv[1], "--receive") == 0)
    {
        unsigned long port = 0UL;
        unsigned long seconds = 0UL;
        if (!parse_number(argv[2], UINT16_MAX, port) || !parse_number(argv[3], 600UL, seconds))
        {
            return 2;
        }
        gst_init(nullptr, nullptr);

        Receiver receiver;
        if (!receiver.open(static_cast<std::uint16_t>(port)) ||
                !receiver.measure(static_cast<unsigned>(seconds)))
        {
            return 1;
        }
        return 0;
    }
    if (argc != 3 && argc != 4)
    {
        return 2;
    }
    gst_init(nullptr, nullptr);

    const std::string backend = argv[1];
    const std::string plugin = argv[2];
    if (argc == 4)
    {
        if (std::strcmp(argv[3], "--scaler") == 0)
        {
            return expect(scaler_regression(backend, plugin), "scaler regression") ? 0 : 1;
        }
        if (std::strcmp(argv[3], "--capture") == 0)
        {
            return expect(capture_regression(backend, plugin), "capture regression") ? 0 : 1;
        }
        if (std::strcmp(argv[3], "--capture-missing-sink") == 0)
        {
            return expect(optional_branch_rollback(backend, plugin, true),
                           "missing appsink with partial capture elements")
                           ? 0
                           : 1;
        }
        if (std::strcmp(argv[3], "--scaler-missing") == 0)
        {
            return expect(optional_branch_rollback(backend, plugin, false),
                           "missing videoscale with partial output elements")
                           ? 0
                           : 1;
        }
        if (std::strcmp(argv[3], "--scaler-timeout") == 0)
        {
            return expect(scaler_timeout(backend, plugin), "scaled caps timeout rollback") ? 0 : 1;
        }
        if (std::strcmp(argv[3], "--missing-encoder") != 0 ||
                !expect(missing_encoder(backend, plugin), "missing encoder cleanup"))
        {
            return 1;
        }
        return 0;
    }

    if (!expect(invalid_settings(), "media settings validation") ||
            !expect(active_mode_contract(), "active mode contract") ||
            !expect(local_regression(backend, plugin), "default local mode") ||
            !expect(network_loopback(backend, plugin), "RTP/JPEG loopback and restart") ||
            !expect(no_receiver(backend, plugin), "sender status without receiver") ||
            !expect(fault_cleanup(backend, plugin), "caps/link/state cleanup"))
    {
        return 1;
    }
    return 0;
}

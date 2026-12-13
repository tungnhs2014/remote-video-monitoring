#include <camstream/grpc/camera_control_adapter.h>

#include "jpeg_test_decode.h"

#include <grpcpp/grpcpp.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

namespace
{

using namespace std::chrono_literals;
using namespace camstream::control::v1;
using Stage = camstream::CameraControlAdapter::SnapshotStage;
using Code = grpc::StatusCode;

bool expect(bool passed, const char* step)
{
    if (!passed)
    {
        std::fprintf(stderr, "Snapshot RPC failed: %s\n", step);
    }
    return passed;
}

template <typename Predicate> bool await(Predicate predicate)
{
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

class Gate final
{
  public:
    void hold()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_held = true;
        m_changed.notify_all();
        (void)m_changed.wait_for(lock, 4s, [&] { return m_released; });
    }

    bool held()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, 2s, [&] { return m_held; });
    }

    void release()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_released = true;
        m_changed.notify_all();
    }

  private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_held = false;
    bool m_released = false;
};

class Trace final
{
  public:
    explicit Trace(Gate* reply_gate = nullptr) : m_replyGate(reply_gate)
    {
    }

    void observe(Stage stage, Code code)
    {
        if (stage == Stage::ReplyReady && m_replyGate != nullptr)
        {
            m_replyGate->hold();
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        if (stage == Stage::Entered)
        {
            ++m_entered;
        }
        if (stage == Stage::Finished)
        {
            ++m_finished;
            m_code = code;
        }
        m_changed.notify_all();
    }

    bool entered(unsigned count)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, 2s, [&] { return m_entered >= count; });
    }

    bool finished(unsigned count, Code code)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        return m_changed.wait_for(lock, 2s, [&] { return m_finished >= count; }) &&
               m_finished == count && m_code == code;
    }

    bool expired(unsigned count)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        // The gRPC deadline can be observed as transport cancellation just before the
        // service's monotonic deadline. Neither result may admit a capture.
        return m_changed.wait_for(lock, 2s, [&] { return m_finished >= count; }) &&
               m_finished == count &&
               (m_code == Code::DEADLINE_EXCEEDED || m_code == Code::CANCELLED);
    }

    unsigned calls()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_entered;
    }

  private:
    Gate* m_replyGate;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    unsigned m_entered = 0;
    unsigned m_finished = 0;
    Code m_code = Code::UNKNOWN;
};

struct Fixture
{
    camstream::CameraService service;
    camstream::CameraControlAdapter adapter;
    std::unique_ptr<grpc::Server> server;
    std::unique_ptr<CameraControl::Stub> client;
    std::string endpoint;

    Fixture(const char* backend, const char* plugin, const char* source, Trace& trace)
        : adapter(service, {backend, plugin, source})
    {
        adapter.set_snapshot_hook_for_test(
                [&trace](Stage stage, Code code) { trace.observe(stage, code); });
        grpc::ServerBuilder builder;
        int port = 0;
        builder.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(&adapter);
        builder.SetMaxReceiveMessageSize(4096);
        builder.SetMaxSendMessageSize(camstream::MAX_SNAPSHOT_MESSAGE_BYTES);
        server = builder.BuildAndStart();
        if (server && port != 0)
        {
            endpoint = "127.0.0.1:" + std::to_string(port);
            client = connect();
        }
    }

    ~Fixture()
    {
        if (server)
        {
            server->Shutdown();
            server->Wait();
        }
        (void)service.stop();
    }

    std::unique_ptr<CameraControl::Stub> connect() const
    {
        grpc::ChannelArguments options;
        options.SetMaxReceiveMessageSize(camstream::MAX_SNAPSHOT_MESSAGE_BYTES);
        return CameraControl::NewStub(
                grpc::CreateCustomChannel(endpoint, grpc::InsecureChannelCredentials(), options));
    }

    grpc::Status configure(std::uint64_t generation, unsigned width, unsigned height)
    {
        ConfigureCameraRequest request;
        request.set_camera_id("camera0");
        request.set_expected_generation(generation);
        auto* mode = request.mutable_requested();
        mode->set_width(width);
        mode->set_height(height);
        mode->set_pixel_format(PIXEL_FORMAT_YUYV);
        mode->mutable_frame_rate()->set_numerator(30U);
        mode->mutable_frame_rate()->set_denominator(1U);
        request.mutable_media()->set_capture_enabled(true);
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + 5s);
        CameraStatus reply;
        return client->ConfigureCamera(&context, request, &reply);
    }

    bool transition(bool start, std::uint64_t generation)
    {
        TransitionRequest request;
        request.set_camera_id("camera0");
        request.set_expected_generation(generation);
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + 6s);
        CameraStatus reply;
        const auto status = start ? client->StartStream(&context, request, &reply)
                                  : client->StopStream(&context, request, &reply);
        return status.ok() && reply.generation() == generation + 1U &&
               reply.state() == (start ? CAMERA_STATE_STREAMING : CAMERA_STATE_IDLE);
    }
};

grpc::Status snapshot(CameraControl::Stub& client, grpc::ClientContext& context,
        SnapshotReply& reply, std::uint64_t generation = 2U)
{
    CaptureSnapshotRequest request;
    request.set_camera_id("camera0");
    request.set_expected_generation(generation);
    return client.CaptureSnapshot(&context, request, &reply);
}

bool good_snapshot(Fixture& fixture)
{
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + 2s);
    SnapshotReply reply;
    return snapshot(*fixture.client, context, reply).ok() && reply.generation() == 2U &&
           reply.width() == 64U && reply.height() == 48U &&
           decode_jpeg(reply.jpeg().data(), reply.jpeg().size(), 64, 48);
}

bool overlapping_clients(const char* backend, const char* plugin)
{
    Gate held_reply;
    Trace trace(&held_reply);
    Fixture fixture(backend, plugin, "simulated0", trace);
    if (!fixture.client || !fixture.configure(0U, 64U, 48U).ok() || !fixture.transition(true, 1U))
    {
        return false;
    }
    auto first = std::async(std::launch::async, [&] { return good_snapshot(fixture); });
    const bool at_reply = held_reply.held();
    auto another = fixture.connect();
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + 1s);
    SnapshotReply second;
    const auto busy = snapshot(*another, context, second);
    CameraRequest id;
    id.set_camera_id("camera0");
    CameraStatus observed;
    grpc::ClientContext status_context;
    status_context.set_deadline(std::chrono::system_clock::now() + 1s);
    const bool control_responsive =
            another->GetStatus(&status_context, id, &observed).ok() && observed.generation() == 2U;
    held_reply.release();
    return expect(at_reply && busy.error_code() == Code::RESOURCE_EXHAUSTED &&
                           busy.error_message() == "another snapshot RPC is active" &&
                           second.jpeg().empty() && control_responsive && first.get(),
                   "independent channel rejects overlap during populated reply") &&
           expect(good_snapshot(fixture) && fixture.transition(false, 2U),
                   "slot reopens and Stop remains usable");
}

bool expired_before_admission(Fixture& fixture, Trace& trace)
{
    grpc::ClientContext expired;
    expired.set_deadline(std::chrono::system_clock::now() - 1s);
    SnapshotReply response;
    if (!expect(snapshot(*fixture.client, expired, response).error_code() ==
                                Code::DEADLINE_EXCEEDED &&
                        response.jpeg().empty(),
                "already expired deadline"))
    {
        return false;
    }
    grpc::ClientContext cancelled;
    cancelled.TryCancel();
    return expect(snapshot(*fixture.client, cancelled, response).error_code() == Code::CANCELLED &&
                          response.jpeg().empty() && trace.calls() == 0U,
            "pre-cancelled call does not enter application admission");
}

bool expired_waiting_for_service(Fixture& fixture, Trace& trace)
{
    Gate operation;
    fixture.service.set_before_configure_hook([&] { operation.hold(); });
    auto holder = std::async(std::launch::async, [&] { return fixture.configure(2U, 64U, 48U); });
    const bool locked = operation.held();
    auto client = std::async(std::launch::async,
            [&]
            {
                grpc::ClientContext context;
                context.set_deadline(std::chrono::system_clock::now() + 350ms);
                SnapshotReply reply;
                return snapshot(*fixture.client, context, reply).error_code() ==
                               Code::DEADLINE_EXCEEDED &&
                       reply.jpeg().empty();
            });
    const bool handler_entered = trace.entered(1U);
    const bool expired = client.get();
    operation.release();
    const auto invalid_configure = holder.get();
    fixture.service.set_before_configure_hook({});
    return expect(locked && handler_entered && expired &&
                          invalid_configure.error_code() == Code::FAILED_PRECONDITION &&
                          trace.expired(1U) && !fixture.service.snapshot_pending_for_test() &&
                          fixture.service.status().generation == 2U,
            "expired mutex waiter finishes server path without capture admission");
}

GstPadProbeReturn hold_encoded(GstPad*, GstPadProbeInfo*, gpointer context) noexcept
{
    try
    {
        static_cast<Gate*>(context)->hold();
        return GST_PAD_PROBE_OK;
    }
    catch (...)
    {
        return GST_PAD_PROBE_DROP;
    }
}

bool encoder_timeout(const char* backend, const char* plugin)
{
    Gate encoded;
    Trace trace;
    Fixture fixture(backend, plugin, "simulated0", trace);
    if (!fixture.client || !fixture.configure(0U, 64U, 48U).ok() || !fixture.transition(true, 1U) ||
            !expired_before_admission(fixture, trace) ||
            !expired_waiting_for_service(fixture, trace))
    {
        return false;
    }
    std::unique_ptr<GstPad, decltype(&gst_object_unref)> pad(
            fixture.service.snapshot_encoder_pad_for_test(), gst_object_unref);
    if (!pad)
    {
        return false;
    }
    const gulong probe = gst_pad_add_probe(
            pad.get(), GST_PAD_PROBE_TYPE_BUFFER, hold_encoded, &encoded, nullptr);
    if (probe == 0U)
    {
        return false;
    }
    // A longer RPC deadline lets the client's status distinguish the application's 1 s cap.
    auto pending = std::async(std::launch::async,
            [&]
            {
                grpc::ClientContext context;
                context.set_deadline(std::chrono::system_clock::now() + 3s);
                SnapshotReply reply;
                return snapshot(*fixture.client, context, reply).error_code() ==
                               Code::DEADLINE_EXCEEDED &&
                       reply.jpeg().empty();
            });
    const bool entered_encoder = encoded.held();
    const bool timed_out = pending.get() && trace.finished(2U, Code::DEADLINE_EXCEEDED);
    grpc::ClientContext retry_context;
    retry_context.set_deadline(std::chrono::system_clock::now() + 2s);
    SnapshotReply reply;
    const auto busy = snapshot(*fixture.client, retry_context, reply);
    encoded.release();
    gst_pad_remove_probe(pad.get(), probe);
    const bool retry = await(
            [&]
            {
                grpc::ClientContext context;
                context.set_deadline(std::chrono::system_clock::now() + 2s);
                return snapshot(*fixture.client, context, reply).ok() && reply.generation() == 2U &&
                       decode_jpeg(reply.jpeg().data(), reply.jpeg().size(), 64, 48);
            });
    return expect(entered_encoder && timed_out && busy.error_code() == Code::RESOURCE_EXHAUSTED &&
                          busy.error_message().find("encoder busy") != std::string::npos && retry &&
                          fixture.transition(false, 2U),
            "encoder timeout, retained job, fresh retry and Stop");
}

template <typename Pointer> Pointer fault_symbol(void* module, const char* name)
{
    const void* address = dlsym(module, name);
    Pointer result = nullptr;
    static_assert(sizeof(address) == sizeof(result), "POSIX dlsym pointer width");
    std::memcpy(&result, &address, sizeof(result));
    return result;
}

bool waiting_for_frame(const char* backend, const char* plugin, bool inject_fault)
{
    Trace trace;
    Fixture fixture(backend, plugin, inject_fault ? "gated-release" : "blocked-wait", trace);
    if (!fixture.client || !fixture.configure(0U, 2U, 2U).ok())
    {
        return false;
    }
    const auto close_module = [](void* handle) { (void)dlclose(handle); };
    std::unique_ptr<void, decltype(close_module)> module(
            dlopen(backend, RTLD_NOW | RTLD_NOLOAD), close_module);
    if (!module)
    {
        return false;
    }
    auto waiting = fault_symbol<bool (*)()>(module.get(), "camstream_test_wait_active");
    auto release = fault_symbol<void (*)()>(module.get(), "camstream_test_release_wait");
    if (!waiting || !release || !fixture.transition(true, 1U) || !await(waiting))
    {
        if (release)
        {
            release();
        }
        return false;
    }
    grpc::ClientContext context;
    context.set_deadline(std::chrono::system_clock::now() + 3s);
    SnapshotReply reply;
    auto pending = std::async(
            std::launch::async, [&] { return snapshot(*fixture.client, context, reply); });
    const bool armed = await([&] { return fixture.service.snapshot_pending_for_test(); });
    if (inject_fault)
    {
        release();
    }
    else
    {
        context.TryCancel();
    }
    const auto wanted = inject_fault ? Code::INTERNAL : Code::CANCELLED;
    const auto result = pending.get();
    const bool finished = trace.finished(1U, wanted);
    bool new_request_admitted = true;
    if (!inject_fault)
    {
        grpc::ClientContext retry;
        retry.set_deadline(std::chrono::system_clock::now() + 3s);
        SnapshotReply next;
        new_request_admitted =
                snapshot(*fixture.client, retry, next).error_code() == Code::DEADLINE_EXCEEDED &&
                next.jpeg().empty() && trace.finished(2U, Code::DEADLINE_EXCEEDED);
    }
    release();
    const auto state = fixture.service.status();
    bool cleanup = false;
    if (inject_fault)
    {
        const auto stopped = fixture.service.stop(3U);
        cleanup = !stopped.success &&
                  fixture.service.status().state == camstream::CameraServiceState::Idle;
    }
    else
    {
        cleanup = fixture.transition(false, 2U);
    }
    return expect(
            armed && result.error_code() == wanted && finished && new_request_admitted &&
                    reply.jpeg().empty() && state.generation == (inject_fault ? 3U : 2U) &&
                    state.state == (inject_fault ? camstream::CameraServiceState::Faulted
                                                 : camstream::CameraServiceState::Streaming) &&
                    cleanup,
            inject_fault ? "real bus fault during pending RPC and cleanup"
                         : "cancel pending RPC, confirm server completion and Stop");
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 5)
    {
        return 2;
    }
    gst_init(nullptr, nullptr);
    if (std::strcmp(argv[4], "admission") == 0)
    {
        return overlapping_clients(argv[1], argv[2]) ? 0 : 1;
    }
    return encoder_timeout(argv[1], argv[2]) && waiting_for_frame(argv[3], argv[2], false) &&
                           waiting_for_frame(argv[3], argv[2], true)
                   ? 0
                   : 1;
}

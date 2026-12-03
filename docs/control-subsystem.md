# Control subsystem

The control plane lets an Ubuntu client inspect and change one server-owned camera session without transporting video in Remote Procedure Calls (RPCs). [Protocol Buffers](../apps/grpc-control/proto/camera_control.proto) defines message fields and service method names on the wire; gRPC generates a client stub and server interface, transports requests/replies and reports transport status. The [gRPC adapter](../apps/grpc-control/src/grpc_adapter.cpp) validates requests and translates domain results; [CameraService](../apps/camera-service/src/camera_service.cpp) owns the session state and HAL resources. The [server](../apps/grpc-control/src/server_main.cpp) creates one long-lived service and synchronous adapter. The [client](../apps/grpc-control/src/client_main.cpp) is an operator tool, not a second capture process.

```mermaid
flowchart LR
    C["Ubuntu CLI"] --> ST["generated gRPC client stub"]
    ST <-->|"protobuf RPC request / response"| SV["BBB or Pi gRPC server"]
    SV --> A["gRPC adapter: validation and status mapping"] --> S["CameraService: domain state"]
    S -->|"camera and pipeline operations"| H["HAL and GStreamerController"]
```

For the [illustrative C270 session](architecture.md#purpose-and-example), `ConfigureCamera` carries a **requested** YUYV 640×480, 30/1 FPS mode. CameraService reports the driver's **active** mode only after HAL negotiation and controller validation. `StartStream` changes local session state; it cannot report **delivered** Ubuntu FPS because the video goes over a separate UDP media plane.

## Identity, state and API

The implemented service is `camstream.control.v1.CameraControl` with `ListCameras`, `GetCapabilities`, `GetStatus`, `ConfigureCamera`, `StartStream` and `StopStream`. `ListCameras` reports one configured logical mapping, `camera0`; it is not a USB scan or proof that the source is present. `GetCapabilities` temporarily opens the configured source while Idle and reports bounded backend modes. Requested and active configurations differ when the driver negotiates a supported adjustment. Neither specifies delivered frame rate.

CameraService's states are Idle, Configured, Streaming and Faulted. The process-local `generation` starts at zero after server startup and increments on authoritative state changes. Every mutating RPC contains a present `expected_generation` oneof; a stale value fails without applying the operation. The adapter maps malformed modes to `INVALID_ARGUMENT`, unknown logical ID to `NOT_FOUND`, state/generation conflicts to `FAILED_PRECONDITION`, unavailable device/backend to `UNAVAILABLE`, and unexpected internal errors to `INTERNAL`. The [module gRPC contract](../apps/grpc-control/README.md) records exact duplicate and limit behavior.

CameraService holds `operation_mutex_` across serialized operations, including same-instance HAL calls. This is intentional: a generation check under a short lock would not serialize subsequent HAL work. Streaming callbacks use a separate source in-flight gate, coordinated with Stop. No RPC handler directly owns the device FD or GStreamer frame bytes.

## Configure, Start, Stop and failure

```mermaid
sequenceDiagram
    participant C as Ubuntu client
    participant R as gRPC server
    participant A as gRPC adapter
    participant S as CameraService
    participant H as HAL / backend
    participant G as GStreamerController
    C->>R: ConfigureCamera(mode, expected_generation)
    R->>A: dispatch RPC
    A->>A: validate ID, mode and generation presence
    A->>S: configure(mode)
    S->>H: load, create, open, configure
    H-->>S: driver-confirmed active mode
    S->>G: accepts(active mode)
    G-->>S: compatible with selected pipeline
    S-->>A: Configured and new generation
    A-->>R: mapped Configure result
    R-->>C: Configure reply
    C->>R: StartStream(expected_generation)
    R->>A: dispatch RPC
    A->>S: start()
    S->>H: start stream
    S->>G: bind borrowed HAL and start pipeline
    S-->>A: Streaming and new generation
    A-->>R: mapped Start result
    R-->>C: Start reply
    C->>R: StopStream(expected_generation)
    R->>A: dispatch RPC
    A->>S: stop()
    S->>G: flush, NULL, quiesce, pending-token retry, unbind
    S->>H: stop, close, destroy, unload
    S-->>A: Idle or cleanup error and generation
    A-->>R: mapped Stop result
    R-->>C: Stop reply
```

Configure commits Configured only after HAL negotiation and `GStreamerController::accepts()` validate the **active** mode. If it fails, Service attempts rollback; a failed final cleanup retains ownership in Faulted. Start begins HAL streaming before starting the pipeline. If pipeline startup fails, Service attempts Stop and reports the original failure; cleanup may reach Idle or retain a fault. Stop must quiesce the source before HAL teardown. A new Start after successful Stop needs a new Configure.

Status can itself reveal a later fault: while Streaming, Service polls the GStreamer bus and an ERROR or end-of-stream may change state to Faulted and advance generation. A successful Start response therefore proves only that the local pipeline reached its required state at that point. A client deadline or cancellation after an operation commits does **not** reverse the server state. The client queries Status before retrying a lost mutation response; the sample CLI does this before each mutation. Generation is not stable across process restarts.

## Server lifecycle and security

The server defaults to `127.0.0.1:50051` and local media mode. Its required startup arguments identify backend, plugin and source; network mode additionally takes a numeric destination IPv4 address and UDP port. Non-loopback plaintext gRPC requires `--allow-insecure-lan`; the shipped init config uses `RVM_ALLOW_INSECURE_LAN=0`. These options are for an explicitly trusted lab. No authentication or Transport Layer Security (TLS) is implemented, and the UDP media plane is unauthenticated. The destination is fixed at server startup, so an RPC client cannot redirect video.

On graceful server shutdown, accepting RPCs stops, handlers drain, Service Stop runs, and then Service is destroyed. A forced process kill does not establish this teardown. gRPC receive/send limits and bounded mode serialization protect the control payload, but they do not make the transport suitable for an untrusted network. The [getting-started procedure](getting-started.md#configure-the-board-service) shows explicit lab configuration and [verification](verification.md) separates RPC success from decoded receiver video.

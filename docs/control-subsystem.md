# Control subsystem

The control plane lets an Ubuntu client inspect and change one server-owned camera session without transporting video in Remote Procedure Calls (RPCs). [Protocol Buffers](../apps/grpc-control/proto/camera_control.proto) defines message fields and service method names on the wire; gRPC generates a client stub and server interface, transports requests/replies and reports transport status. The [gRPC adapter](../apps/grpc-control/src/grpc_adapter.cpp) validates requests and translates domain results; [CameraService](../apps/camera-service/src/camera_service.cpp) owns the session state and HAL resources. The [server](../apps/grpc-control/src/server_main.cpp) creates one long-lived service and synchronous adapter. The [client](../apps/grpc-control/src/client_main.cpp) is an operator tool, not a second capture process.

```mermaid
flowchart LR
    C["Ubuntu CLI"] --> ST["generated gRPC client stub"]
    ST <-->|"protobuf RPC request / response"| SV["BBB or Pi gRPC server"]
    SV --> A["gRPC adapter: validation and status mapping"] --> S["CameraService: session owner"]
    S -->|"camera operations"| H["Camera HAL"]
    S -->|"pipeline operations"| G["GStreamerController"]
```

For the [illustrative C270 session](architecture.md#purpose-and-example), `ConfigureCamera` carries a **requested** YUYV 640×480, 30/1 FPS mode. CameraService reports the driver's **active** mode only after HAL negotiation and controller validation. `StartStream` changes local session state; it cannot report **delivered** Ubuntu FPS because the video goes over a separate UDP media plane.

## Identity, state and API

The implemented service is `camstream.control.v1.CameraControl` with `ListCameras`, `GetCapabilities`, `GetStatus`, `ConfigureCamera`, `StartStream` and `StopStream`. Its responses distinguish the client's requested configuration from the driver-confirmed active one and board-side frame counts from receiver delivery.

CameraService's states are Idle, Configured, Streaming and Faulted. The process-local `generation` starts at zero after server startup and increments on authoritative state changes. Every mutating RPC contains a present `expected_generation` oneof; omission is rejected even when the current generation is zero. A stale value fails without applying the operation. The adapter maps malformed modes and unknown enum values to `INVALID_ARGUMENT`, unknown logical ID to `NOT_FOUND`, state/generation conflicts to `FAILED_PRECONDITION`, unavailable device/backend to `UNAVAILABLE`, and unexpected internal errors to `INTERNAL`. Backend paths stay in local logs; RPC errors use bounded operation-level text.

The sole logical ID is `camera0`. The operator supplies the backend module, plugin and source identifier at server startup. `ListCameras` reports this mapping, not a hardware scan or proof of availability. The server requires an explicit `--source`; the shipped [init configuration](../br2-external/package/remote-video-monitoring/remote-video-monitoring.conf) passes its default `RVM_SOURCE=/dev/video0` through the [init script](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring). Verify that node on the board. `GetCapabilities` opens the source temporarily while Idle, reads backend-reported modes, bounds their count at 128 and rejects unsupported pixel formats; an unknown ID fails. The only supported RPC pixel format is `PIXEL_FORMAT_YUYV`, mapped to the HAL YUYV fourcc. Configure request width, height and rational FPS values must be nonzero and bounded before conversion. `requested` is the mode last copied into service state after validation; it can describe a failed setup attempt. `active` is the driver-confirmed mode after Configure. Neither is delivered frame rate.

`local_pipeline_frames` counts `fakesink` handoffs in local mode and JPEG buffers at the encoder output before RTP in network mode. It cannot measure UDP receipt or decoded Ubuntu FPS. Status also reports the last operation, last error and whether streaming is active; inspect them together after a cleanup warning.

CameraService holds `operation_mutex_` across serialized operations, including same-instance HAL calls. This is intentional: a generation check under a short lock would not serialize subsequent HAL work. Streaming callbacks use a separate source in-flight gate, coordinated with Stop. No RPC handler directly owns the device FD or GStreamer frame bytes.

## Wire compatibility and operational limits

The authoritative [protobuf schema](../apps/grpc-control/proto/camera_control.proto) is package `camstream.control.v1`. It defines the six RPCs, camera and stream messages, `CameraState`, `CameraOperation` and `LastOperation`. Preserve field numbers and types when extending it; retire fields with protobuf `reserved` tags/names rather than reusing them. Generated C++ is build output, not handwritten application code. No frame payload or receiver URL is carried in this API, and the RPC client cannot change the server's media destination.

The server limits received gRPC messages to 4 KiB and sent messages to 64 KiB. The adapter bounds mode serialization at 128 entries and validates IDs, enum values and numeric modes before service calls. The [CLI client](../apps/grpc-control/src/client_main.cpp) applies a ten-second deadline to each RPC and fetches current Status before each mutation. These bounds limit control payloads; they do not provide network authentication or a media delivery guarantee.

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
    A->>S: configure(mode, expected_generation)
    S->>H: load, create, open, configure
    H-->>S: driver-confirmed active mode
    S->>G: accepts(active mode)
    G-->>S: compatible with selected pipeline
    S-->>A: Configured and new generation
    A-->>R: mapped Configure result
    R-->>C: Configure reply
    C->>R: StartStream(expected_generation)
    R->>A: dispatch RPC
    A->>S: start(expected_generation)
    S->>H: start stream
    S->>G: bind borrowed HAL and start pipeline
    S-->>A: Streaming and new generation
    A-->>R: mapped Start result
    R-->>C: Start reply
    C->>R: StopStream(expected_generation)
    R->>A: dispatch RPC
    A->>S: stop(expected_generation)
    S->>G: request flush and pipeline NULL
    alt Controller quiesced and ownership resolved
        G-->>S: pending token retried and source unbound
        S->>H: stop, close when valid, destroy, unload
        S-->>A: Idle or cleanup error and generation
    else Quiescence or ownership unresolved
        G-->>S: Stop failure and source still borrows HAL
        S-->>A: fault with dependent HAL context retained
    end
    A-->>R: mapped Stop result
    R-->>C: Stop reply
```

Configure commits Configured only after HAL negotiation and `GStreamerController::accepts()` validate the **active** mode. Identical Configure with the current generation returns the stored result without repeating device I/O; a different Configure requires Stop. If configuration fails, Service attempts rollback; a failed final cleanup retains ownership in Faulted. Start begins HAL streaming before starting the pipeline; duplicate Start fails. If pipeline startup fails, Service attempts Stop and reports the original failure; cleanup may reach Idle or retain a fault. Stop from Idle succeeds; an active Stop must quiesce the source before HAL teardown. A new Start after successful Stop needs a new Configure.

Status can itself reveal a later fault: while Streaming, Service polls the GStreamer bus and an ERROR or end-of-stream may change state to Faulted and advance generation. A successful Start response therefore proves only that the local pipeline reached its required state at that point. A client deadline or cancellation after an operation commits does **not** reverse the server state. `GetStatus` waits for the serialized operation and reports its final state and generation. After losing a Configure or Start reply, query Status before retrying; the sample CLI also does this before each mutation. A server restart resets generation, so reconcile from new Status rather than retaining an earlier token.

## Server lifecycle and security

The server defaults to `127.0.0.1:50051` and local media mode. Its required startup arguments identify backend, plugin and source; `--media-mode rtp-jpeg` additionally requires a numeric unicast destination IPv4 address and nonzero UDP port. Non-loopback plaintext gRPC requires `--allow-insecure-lan`; the shipped init config uses `RVM_ALLOW_INSECURE_LAN=0`. These options are for an explicitly trusted lab. No authentication or Transport Layer Security (TLS) is implemented, and the UDP media plane is unauthenticated. The destination is fixed at server startup, so an RPC client cannot redirect video. `StartStream` confirms local pipeline state, not receiver acknowledgement.

On graceful server shutdown, accepting RPCs stops, handlers drain, Service Stop runs, and then Service is destroyed. One synchronous adapter borrows the long-lived service; no RPC handler opens HAL or V4L2 directly. A forced process kill does not establish this teardown. The Common Logger records `CLOCK_MONOTONIC` `mono_ms` (or `unavailable` on failure); the adapter separately records RPC `duration_ms` using C++ `steady_clock`. Neither field establishes cross-machine clock alignment or remote playback. The [getting-started procedure](getting-started.md#configure-the-board-service) shows explicit lab configuration and [verification](verification.md) separates RPC success from decoded receiver video.

# Control subsystem

The control plane lets an Ubuntu client inspect and change one server-owned camera session. Continuous video uses RTP/UDP and on-demand snapshots return one JPEG in a Remote Procedure Call (RPC) reply. [Protocol Buffers](../apps/grpc-control/proto/camera_control.proto) defines message fields and service method names on the wire; gRPC generates a client stub and server interface, transports requests/replies and reports transport status. The [gRPC adapter](../apps/grpc-control/src/grpc_adapter.cpp) validates requests and translates domain results; [CameraService](../apps/camera-service/src/camera_service.cpp) owns the session state and HAL resources. The [server](../apps/grpc-control/src/server_main.cpp) creates one long-lived service and synchronous adapter. The [client](../apps/grpc-control/src/client_main.cpp) is an operator tool, not a second capture process.

```mermaid
flowchart LR
    C["Ubuntu CLI"] --> ST["generated gRPC client stub"]
    ST <-->|"protobuf RPC request / response"| SV["BBB or Pi gRPC server"]
    SV --> A["gRPC adapter: validation and status mapping"] --> S["CameraService: session owner"]
    S -->|"camera operations"| H["Camera HAL"]
    S -->|"pipeline operations"| G["MediaController"]
```

For the [illustrative C270 session](architecture.md#purpose-and-example), `ConfigureCamera` carries a **requested** YUYV 640×480, 30/1 FPS mode. CameraService reports the driver's **active** mode only after HAL negotiation and controller validation. `StartStream` changes local session state; it cannot report **delivered** Ubuntu FPS because the video goes over a separate UDP media plane.

## Identity, state and API

The implemented service is `camstream.control.v1.CameraControl` with `ListCameras`, `GetCapabilities`, `GetStatus`, `ConfigureCamera`, `StartStream`, `StopStream` and `CaptureSnapshot`. Its responses distinguish the requested configuration from the driver-confirmed active mode, and board-side frame counts from receiver delivery.

CameraService's states are Idle, Configured, Streaming and Faulted. The process-local `generation` starts at zero after server startup and increments on authoritative state changes. Every mutating RPC contains a present `expected_generation` oneof; omission is rejected even when the current generation is zero. A stale value fails without applying the operation. The adapter maps malformed modes and unknown enum values to `INVALID_ARGUMENT`, unknown logical ID to `NOT_FOUND`, state/generation conflicts to `FAILED_PRECONDITION`, unavailable device/backend to `UNAVAILABLE`, and unexpected internal errors to `INTERNAL`. Backend paths stay in local logs; RPC errors use bounded operation-level text.

The sole logical ID is `camera0`. The operator supplies the backend module, plugin and source identifier at server startup. `ListCameras` reports this mapping, not a hardware scan or proof of availability. The server requires an explicit `--source`; the shipped [init configuration](../br2-external/package/remote-video-monitoring/remote-video-monitoring.conf) passes its default `RVM_SOURCE=/dev/video0` through the [init script](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring). Verify that node on the board. `GetCapabilities` opens the source temporarily while Idle, reads backend-reported modes, bounds their count at 128 and rejects unsupported pixel formats; an unknown ID fails. The only supported RPC pixel format is `PIXEL_FORMAT_YUYV`, mapped to the HAL YUYV fourcc. Configure request width, height and rational FPS values must be nonzero and bounded before conversion. `requested` is the mode last copied into service state after validation; it can describe a failed setup attempt. `active` is the driver-confirmed mode after Configure. Neither is delivered frame rate.

`local_pipeline_frames` counts `fakesink` handoffs in local mode and JPEG buffers at the encoder output before RTP in network mode. It cannot measure UDP receipt or decoded Ubuntu FPS. Status also reports the last operation, last error and whether streaming is active; inspect them together after a cleanup warning.

CameraService holds `m_operationMutex` across serialized operations, including same-instance HAL calls. This is intentional: a generation check under a short lock would not serialize subsequent HAL work. The source's in-flight gate coordinates HAL capture with Stop. No RPC handler directly owns the device FD or GStreamer frame bytes.

## Wire compatibility and operational limits

The authoritative [protobuf schema](../apps/grpc-control/proto/camera_control.proto) is package `camstream.control.v1`. It defines the original six RPCs and `CaptureSnapshot`, which returns a single JPEG. Preserve field numbers and types when extending it; retire fields with protobuf `reserved` tags/names rather than reusing them. Generated C++ is build output. The operator controls the streaming destination.

The server limits received gRPC messages to 4 KiB. The adapter retains the 64 KiB response limit for the original six RPCs. JPEG payloads are capped at 1 MiB, and the transport send and snapshot client receive limits are 1 MiB plus 4 KiB for protobuf metadata. The adapter bounds mode serialization at 128 entries and validates IDs, enum values and numeric modes before service calls. The [CLI client](../apps/grpc-control/src/client_main.cpp) applies a ten-second RPC deadline and reads Status for the generation used by each mutation or snapshot. A snapshot wait is capped internally at one second or the remaining RPC deadline, whichever is shorter.

## Configure, Start, Stop and failure

```mermaid
sequenceDiagram
    participant C as Ubuntu client
    participant A as gRPC adapter
    participant S as CameraService
    participant H as HAL / backend
    participant G as MediaController
    C->>A: ConfigureCamera(mode, media, generation)
    A->>A: validate ID, mode, generation presence
    A->>S: configure(mode, media, generation)
    S->>S: check generation
    S->>G: validate processing
    S->>H: load, create, open, configure
    H-->>S: driver-confirmed active mode
    S->>G: accepts(active mode, processing)
    S-->>A: Configured and new generation
    A-->>C: OK and CameraStatus
    C->>A: StartStream(expected generation)
    A->>S: start(expected generation)
    S->>H: start camera
    S->>G: bind source and start pipeline
    S-->>A: Streaming and new generation
    A-->>C: OK and CameraStatus
    C->>A: StopStream(expected generation)
    A->>S: stop(expected generation)
    S->>G: stop()
    Note over G: Close Capture admission, flush, confirm NULL,<br/>retry release and unbind, then release graph
    alt Controller teardown completed
        G-->>S: HAL borrow ended
        S->>H: state-valid HAL cleanup
        alt Stop succeeds
            S-->>A: Idle and current generation
            A-->>C: OK and CameraStatus
        else Cleanup error
            S-->>A: Stop failed
            A-->>C: non-OK gRPC status
        end
    else Controller teardown failed
        G-->>S: retain graph and HAL context
        S-->>A: Stop failed, Faulted
        A-->>C: non-OK gRPC status
    end
```

After the generation check, Service validates the processing options before starting new HAL I/O. It commits Configured only after HAL negotiation and `MediaController::accepts()` validate the active mode with the selected processing. Identical Configure with the current generation returns the stored result without repeating device I/O. A different Configure requires Stop. If configuration fails, Service attempts rollback. Start begins HAL streaming before starting the pipeline. Duplicate Start fails. If pipeline startup fails, Service attempts Stop and reports the start failure. Cleanup may reach Idle or retain a fault. Stop from Idle succeeds. An active Stop follows the [shutdown contract](architecture/system-contracts.md#44-per-instance-serialization-and-shutdown). A new Start after successful Stop needs a new Configure.

A successful mutation carries a `CameraStatus` response body. A non-OK gRPC status supplies an error code and message without an authoritative state or generation body. A client deadline or cancellation can follow a committed operation, so use a separate `GetStatus` after an uncertain or lost reply. It waits for the serialized operation and reports current state and generation. While Streaming, Status polls the bus and may observe an ERROR or end-of-stream that moves Service to Faulted and advances generation. A successful Start reports the board-side result at the time it committed. The CLI queries Status before every mutation, and a server restart resets generation.

Absent or empty media settings select unscaled video with snapshots disabled. Configure validates
them against the active HAL mode before committing both configurations. Equivalent settings are
compared after normalization, including equal-size scaling that reduces to bypass. Status reports
committed settings separately from effective output, which appears after observing frames.
Successful Stop clears both. An older server can ignore the new Configure fields, so the CLI
checks its reply before treating requested media options as committed.

Snapshot requires an explicitly present, current Streaming generation and enabled Capture. A normal result, timeout
or cancellation leaves generation and the last mutation unchanged. A pipeline fault observed
by a waiting snapshot takes the same Faulted transition as Status. Status and Stop wait behind a
snapshot holding the operation mutex; that wait is subject to scheduling and mutex contention.
The server returns one owned JPEG with its dimensions and matched generation. A retained encoder
job or oversized JPEG returns RESOURCE_EXHAUSTED. Stop and restart are the recovery path if a
retained job cannot be correlated and retired. The adapter and Service report these outcomes:

| gRPC status | Snapshot condition |
|---|---|
| `INVALID_ARGUMENT` | Camera ID missing or longer than 32 bytes, or generation field absent. |
| `NOT_FOUND` | A valid-length ID other than the configured `camera0`. |
| `FAILED_PRECONDITION` | Stale generation, session outside Streaming, or Capture disabled. |
| `DEADLINE_EXCEEDED` | The handler sees an expired RPC deadline at its deadline check, or the snapshot wait reaches its deadline. |
| `CANCELLED` | Cancellation observed before execution or while servicing the request. |
| `RESOURCE_EXHAUSTED` | Another snapshot handler holds admission, the encoder slot is busy, the JPEG is oversized, the JPEG copy allocation fails, or the reply exceeds the message-size guard. |
| `INTERNAL` | Shared pipeline fault, unavailable running time, mismatched JPEG caps or dimensions, empty payload or extraction failure, or a caught internal exception. Query Status if the pipeline faulted. |

The adapter admits one CaptureSnapshot handler at a time through JPEG reply construction and
message-size validation. A competing handler returns RESOURCE_EXHAUSTED without waiting on the
service mutex. The encoder slot is separate and can stay occupied after its RPC ends. The
synchronous gRPC runtime can retain and send replies after the application handler returns.
Per-message limits and the application slot provide no aggregate bound on transport memory or
process RSS. Status and Stop remain subject to CameraService's normal serialization.

## Server lifecycle and security

The server defaults to `127.0.0.1:50051` and local media mode. Its required startup arguments identify backend, plugin and source; `--media-mode rtp-jpeg` additionally requires a numeric unicast destination IPv4 address and nonzero UDP port. Non-loopback plaintext gRPC requires `--allow-insecure-lan`; the shipped init config uses `RVM_ALLOW_INSECURE_LAN=0`. These options are for an explicitly trusted lab. No authentication or Transport Layer Security (TLS) is implemented, and the UDP media plane is unauthenticated. The destination is fixed at server startup, so an RPC client cannot redirect video. `StartStream` confirms local pipeline state, not receiver acknowledgement.

On graceful server shutdown, accepting RPCs stops, handlers drain, Service Stop runs, and then Service is destroyed. One synchronous adapter borrows the long-lived service; no RPC handler opens HAL or V4L2 directly. A forced process kill does not establish this teardown. The Common Logger records `CLOCK_MONOTONIC` `mono_ms` (or `unavailable` on failure); the adapter separately records RPC `duration_ms` using C++ `steady_clock`. Neither field establishes cross-machine clock alignment or remote playback. The [getting-started procedure](getting-started.md#configure-the-board-service) shows explicit lab configuration and [verification](verification.md) separates RPC success from decoded receiver video.

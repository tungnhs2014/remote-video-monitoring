# System architecture

## Purpose and example

Remote Video Monitoring (RVM) lets an Ubuntu operator control one camera session on an Embedded Linux board and receive its video over a separate network path. The board may be a BeagleBone Black (BBB) or Raspberry Pi 3 Model B+; both use the same userspace application source and different firmware images.

Follow one **illustrative**, unverified scenario through these guides: a Logitech C270 is connected to the board; the operator requests YUYV 640×480 at **30 frames per second (FPS)**, starts capture, receives JPEG video on Ubuntu, then stops. Configure may return a different **driver-confirmed active** mode or reject the request. Even an active 30 FPS setting does not establish **delivered** 30 FPS; only a timed count of decoded Ubuntu frames can measure receiver rate. Historical short BBB checks used a 15 FPS request on another revision, so the 30 FPS scenario is not a hardware benchmark.

## Physical topology

```mermaid
flowchart LR
    O["Operator"] --> C["Ubuntu gRPC client"]
    O --> R["Ubuntu video receiver"]
    C <-->|"gRPC request / response over TCP"| B["BBB or Pi 3 B+ board"]
    B -->|"RTP/JPEG over UDP: video"| R
    W["Logitech C270 USB camera"] -->|"USB"| B
```

Linux detects the USB Video Class (UVC) camera and exposes a Video4Linux2 (V4L2) capture node. The board's server uses that node; the Ubuntu receiver never opens it. A device node's existence is only the start of diagnosis: it does not prove that the camera can negotiate or deliver frames. The two board configurations select kernels, boot inputs and root filesystems independently of the application's camera backend.

## Journey of one video frame

```mermaid
flowchart TB
    K["Linux uvcvideo"] --> V["V4L2 userspace backend"] --> H["HAL frame view"]
    H -->|"borrowed YUYV"| S
    subgraph G["Board GStreamer pipeline"]
        S["camstreamsrc"] -->|"owned YUY2 copy"| Q["Bounded queue"]
        Q --> J["jpegenc"] --> P["rtpjpegpay"] --> U["udpsink"]
    end
    U -->|"RTP/JPEG over UDP"| R["Ubuntu depayload, decode, display"]
```

This network example has scaling and Capture disabled. The kernel driver fills a queued camera buffer. The backend dequeues it and the Camera Hardware Abstraction Layer (HAL) grants the source temporary access. `camstreamsrc` copies valid rows into a GStreamer buffer and publishes the copy only after HAL release succeeds. JPEG encoding compresses the raw video. The payloader adds RTP framing, and `udpsink` sends the packets over User Datagram Protocol (UDP). Ubuntu depayloads and decodes independently. Stages run across multiple threads, and Start confirms board-side pipeline state only.

## Software layers and responsibilities

```mermaid
flowchart TB
    subgraph U["Board userspace"]
        A["gRPC adapter"] -->|"service calls"| S["CameraService C++17"]
        S -->|"HAL operations"| F["HAL facade C11"] --> C["Core: state and tokens"]
        S -->|"pipeline operations"| G["MediaController C++17"]
        G -->|"binds source"| P["camstreamsrc C/GObject"]
        G -->|"composes"| O["Streaming"]
        G -->|"composes"| J["Capture"]
        O -->|"configures output via"| Z["Scaler functions"]
        G -->|"validates scale via"| Z
        P -->|"borrowed HAL wait/acquire/release"| F
        F -->|"module load/unload"| R["Backend Runtime"]
        C -->|"create reservation / instance accounting"| R["Backend Runtime"]
        C -->|"SPI v2 callbacks"| V["V4L2 userspace backend"]
        C -.->|"test alternative"| T["Simulated backend"]
    end
    V -->|"V4L2 open/ioctl/mmap/poll"| UV["Linux kernel: V4L2 / uvcvideo"]
```

Solid arrows show calls or dependencies, not ownership transfer; the dashed arrow shows the alternative test backend. CameraService owns the HAL session, Controller owns the pipeline, and `camstreamsrc` borrows HAL access. The kernel boundary begins below the V4L2 userspace backend. The [ownership table](#ownership-synchronization-and-decisions) records resource lifetimes separately.

The [gRPC adapter](../apps/grpc-control/src/grpc_adapter.cpp) validates wire requests and maps results. [CameraService](../apps/camera-service/src/camera_service.cpp) owns the session, HAL camera and backend module client reference. [MediaController](../libs/media/src/media_controller.cpp) owns pipeline state and the bus. It directly composes [Streaming](../libs/media/src/streaming/streaming.cpp), which builds the selected output and observes sender frames, and [Capture](../libs/media/src/capture/capture.cpp), which gates snapshot requests and copies JPEG results. Separate [scaler functions](../libs/media/src/scaler/scaler.cpp) validate and configure optional downscaling in the network output. The independently registered [source plugin](../plugins/camstreamsrc/src/camstreamsrc.c) borrows the HAL camera while producing buffers. The [HAL facade, Core and Backend Runtime](camera-subsystem.md) separate public calls, per-camera state and module loading. The V4L2 backend handles device-specific ioctls. The simulated backend substitutes for V4L2 in host tests. The [system contracts](architecture/system-contracts.md) define protected ABI and lifetime details.

## Control plane and media plane

The **control plane** uses synchronous gRPC over TCP for `ListCameras`, `GetCapabilities`, `GetStatus`, `ConfigureCamera`, `StartStream`, `StopStream` and `CaptureSnapshot`. `ListCameras` reports the configured logical `camera0` mapping. The server owns session state and a process-local generation. A timed-out response may follow a committed operation, so the client queries Status before retrying.

The **media plane** is GStreamer. In local mode it ends at `fakesink`; in network mode it passes through a bounded queue, optional downscaler, JPEG encoder, RTP payloader and UDP sink. The Ubuntu receiver uses its own depayloader and decoder. When enabled, a raw tee feeds a separate request-gated JPEG branch. Only the snapshot reply carries JPEG bytes through gRPC. The operator still sets the video destination at server startup. A successful RPC, a board-side frame count and a decoded Ubuntu frame count are different observations. See [media](media-subsystem.md) and [control](control-subsystem.md).

## Complete operational lifecycle

The normal **logical** sequence is boot → USB camera detection → server availability → discovery/capabilities → Configure → Start → capture → copy and release → encode → transmit → receive and decode → Stop and cleanup. The board firmware boots Linux; `uvcvideo` exposes the camera capture node, and the [SysV init script](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring) launches the gRPC server with configured paths. Service availability can precede camera or network readiness. `GetCapabilities` temporarily opens the selected source while Idle; Configure later creates the lasting session. The active mode must pass both HAL negotiation and controller compatibility checks before Configured is committed.

```mermaid
sequenceDiagram
    participant U as Ubuntu CLI
    participant A as gRPC adapter
    participant S as CameraService
    participant H as HAL / backend
    participant G as MediaController
    participant D as Board udpsink
    participant R as Ubuntu receiver
    Note over U,A: CLI reads GetStatus before mutations.<br/>Reconcile uncertain replies with a separate GetStatus.
    U->>A: GetCapabilities
    A->>S: discover()
    S->>H: query using temporary HAL camera
    S-->>A: supported modes
    A-->>U: capabilities reply
    U->>A: ConfigureCamera
    A->>S: mode, media options, generation
    S->>G: validate processing options
    S->>H: load, create, open, configure
    H-->>S: driver-confirmed active mode
    S->>G: accepts(active, processing)
    S-->>A: Configured, new generation
    A-->>U: OK and CameraStatus
    U->>A: StartStream
    A->>S: start(expected generation)
    S->>H: start camera
    S->>G: bind source and enter PLAYING
    par Board video path
        Note over H,G: Source copies and checks HAL release before publishing
        D-->>R: RTP/JPEG packets
    and Start result
        G-->>S: pipeline ready
        S-->>A: Streaming, new generation
        A-->>U: OK and CameraStatus
    end
    U->>A: StopStream
    A->>S: stop(expected generation)
    S->>G: Stop pipeline
    Note over G: Close Capture admission, flush and quiesce, retry release,<br/>unbind, detach callbacks and pads, release bus and graph
    G-->>S: teardown complete
    S->>H: state-valid stop, close, destroy, unload
    S-->>A: Idle, new generation
    A-->>U: OK and CameraStatus
```

The diagram shows a successful network session. The board can send UDP packets during Start before the client receives the reply. See the [frame sequence](media-subsystem.md#frame-copy-timestamps-and-failures) for the release check. On failed Configure, Service rolls back acquired resources. After a failed pipeline Start, it attempts Stop. A non-OK mutation returns a gRPC status without an authoritative `CameraStatus` body. Use a separate GetStatus after an error or lost reply to reconcile state and generation. Status can observe a later GStreamer ERROR or end-of-stream and move Streaming to Faulted. A new Start after successful Stop requires Configure. A cleanup error can be reported even when Service reaches Idle.

## Ownership, synchronization and decisions

| Resource | Owner | Release boundary |
|---|---|---|
| HAL camera and backend module client reference | CameraService | Destroy camera before final module unload |
| HAL frame identity and state | HAL Core | Retain mapping on failed frame release |
| V4L2 file descriptor and memory-mapped buffers | Backend instance | Checked release before normal Stop/Close. Final destroy makes best-effort cleanup attempts. |
| Pipeline and bus | MediaController | Quiesce, retry pending release and unbind before graph cleanup and Service HAL teardown |
| Copied `GstBuffer` | GStreamer reference holders | Independent of released HAL frame |
| Snapshot JPEG result | Capture request, then caller | Independent of GStreamer samples and the HAL session |

CameraService holds `m_operationMutex` across serialized service and same-instance HAL operations. The source's in-flight gate coordinates frame callbacks with Stop. Backend Runtime releases its registry mutex before loader and backend callbacks, which may re-enter during module loading. MediaController keeps its directly composed Streaming and Capture objects at stable addresses for callbacks. During normal Stop it closes Capture admission, quiesces the graph, resolves the source's HAL borrow and releases the graph before Service tears down HAL. If the controller cannot complete that sequence, the dependent context remains owned for retry. See [the shutdown contract](architecture/system-contracts.md#44-per-instance-serialization-and-shutdown).

Copy-first costs memory bandwidth but makes downstream buffer lifetime independent of camera memory. RTP/JPEG uses available GStreamer elements and a bounded queue, but UDP has no delivery acknowledgement or authentication. One production capture path and shared userspace simplify board portability; they do not make the two firmware images interchangeable. No recording, zero-copy, custom V4L2 kernel driver or Internet-facing security design is implemented.

For the next level of detail, read [camera](camera-subsystem.md) → [media](media-subsystem.md) → [control](control-subsystem.md) → [platform integration](platform-integration.md). [Getting started](getting-started.md) gives owner-run commands; [verification](verification.md) records which outcomes remain untested.

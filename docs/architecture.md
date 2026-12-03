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
flowchart LR
    K["Linux uvcvideo: YUYV capture"] --> V["V4L2 userspace backend"]
    V --> H["HAL: temporary frame view"] --> S["camstreamsrc: owned YUY2 GstBuffer copy"]
    S --> Q["bounded leaky queue"] --> J["jpegenc: compressed JPEG"] --> P["rtpjpegpay: RTP packets"]
    P --> U["UDP network"] --> R["Ubuntu: depayload, decode, display"]
```

The kernel driver fills a queued camera buffer. The backend dequeues it and the Camera Hardware Abstraction Layer (HAL) grants the source temporary access. `camstreamsrc` copies valid rows into a GStreamer buffer and returns the camera buffer before publishing the copy. JPEG encoding reduces the raw video to compressed images; RTP packetization adds media framing for transmission over User Datagram Protocol (UDP). Ubuntu depayloads and decodes independently. These stages are connected by buffers and queues; they do **not** all run sequentially in one thread. A successful sender-side Start does not acknowledge that Ubuntu received or decoded a frame.

## Software layers and responsibilities

```mermaid
flowchart TB
    subgraph U["Board userspace"]
        A["gRPC adapter"] --> S["CameraService C++17"]
        S --> F["HAL facade C11"] --> C["Core: state and tokens"]
        S --> G["GStreamerController C++17"] --> P["camstreamsrc C/GObject"]
        P -->|"HAL wait/acquire/release"| F
        C --> R["Backend Runtime: module refs and binding"]
        C -->|"Backend SPI v2 callbacks"| V["V4L2 backend: production"]
        C -.->|"alternative in tests"| T["Simulated backend"]
        A -.->|"log records"| L["Common Logger"]
        C -.->|"log records"| L
        V -.->|"log records"| L
    end
    subgraph K["Linux kernel"]
        UV["V4L2 framework / uvcvideo USB driver"]
    end
    V -->|"V4L2 open/ioctl/mmap/poll"| UV
```

The [gRPC adapter](../apps/grpc-control/src/grpc_adapter.cpp) validates wire requests and maps results. [CameraService](../apps/camera-service/src/camera_service.cpp) owns the session, HAL camera and backend module client reference. The [controller](../libs/gstreamer-controller/src/gstreamer_controller.cpp) owns pipeline state, elements and bus. The [source plugin](../plugins/camstreamsrc/src/camstreamsrc.c) borrows the HAL camera while producing buffers. The [HAL facade, Core and Backend Runtime](camera-subsystem.md) separate public calls, per-camera state and module loading; the V4L2 backend alone deals with device-specific ioctls. The simulated backend substitutes for V4L2 in host tests. The [system contracts](architecture/system-contracts.md) define protected ABI and lifetime details.

## Control plane and media plane

The **control plane** is synchronous gRPC over TCP: `ListCameras`, `GetCapabilities`, `GetStatus`, `ConfigureCamera`, `StartStream` and `StopStream`. A logical `camera0` mapping is not physical discovery. The server owns session state and a process-local generation; a timed-out response may follow a committed operation, so the client queries Status before retrying.

The **media plane** is GStreamer. In local mode it ends at `fakesink`; in network mode it passes through a bounded queue, JPEG encoder, RTP payloader and UDP sink. The Ubuntu receiver uses its own depayloader and decoder. No frame bytes travel in protobuf or gRPC, and the remote video destination is selected at server startup rather than by a control RPC. The distinction is why a successful RPC, a board-side frame count and a decoded Ubuntu frame count are different observations. See [media](media-subsystem.md) and [control](control-subsystem.md).

## Complete operational lifecycle

The normal **logical** sequence is boot → USB camera detection → server availability → discovery/capabilities → Configure → Start → capture → copy and release → encode → transmit → receive and decode → Stop and cleanup. The board firmware boots Linux; `uvcvideo` exposes the camera capture node, and the [SysV init script](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring) launches the gRPC server with configured paths. Service availability can precede camera or network readiness. `GetCapabilities` temporarily opens the selected source while Idle; Configure later creates the lasting session. The active mode must pass both HAL negotiation and controller compatibility checks before Configured is committed.

```mermaid
sequenceDiagram
    participant K as Linux / USB camera
    participant U as Ubuntu client / receiver
    participant A as gRPC server / adapter
    participant S as CameraService
    participant H as HAL / V4L2 backend
    participant G as camstreamsrc / pipeline
    Note over K,S: Linux exposes a capture node; availability is a prerequisite, not a service call
    U->>A: capabilities, then Configure(640x480 YUYV, 30/1)
    A->>S: validated requests
    S->>H: open and negotiate; prepare buffers
    H-->>S: confirmed active mode or error
    S-->>A: result and generation
    A-->>U: Configured or error
    U->>A: Start
    A->>S: start()
    S->>H: start capture
    S->>G: bind borrowed HAL and enter PLAYING
    G->>H: bounded wait and acquire
    H-->>G: temporary frame view and public token
    G->>G: validate and copy bytes
    G->>H: release HAL token after copy
    H-->>G: checked release succeeds
    G->>G: publish independent copy into pipeline
    G-->>U: JPEG/RTP/UDP; receiver delivery is separate
    U->>A: Stop
    A->>S: stop()
    S->>G: flush, NULL, quiesce, retry pending token, unbind
    S->>H: stop, close, destroy, unload
    S-->>A: result and generation
    A-->>U: Idle or cleanup error
```

This diagram shows dependency and ownership ordering, not a single-thread schedule or a guarantee of network delivery. If Configure fails, Service attempts rollback and does not publish a false active configuration. If pipeline startup fails after HAL Start, Service attempts Stop. Status can observe a later GStreamer ERROR/end-of-stream and move Streaming to Faulted. A new Start after successful Stop requires Configure. Cleanup errors must be reported even when the service reaches Idle; that state alone does not certify every cleanup step.

## Ownership, synchronization and decisions

| Resource | Owner | Release boundary |
|---|---|---|
| HAL camera and backend module client reference | CameraService | Destroy camera before final module unload |
| HAL frame identity and state | HAL Core | Retain mapping on failed frame release |
| V4L2 file descriptor and memory-mapped buffers | Backend instance | Return outstanding buffers before unmapping/close |
| Pipeline and bus | GStreamerController | Quiesce source before unbinding HAL |
| Copied `GstBuffer` | GStreamer reference holders | Independent of released HAL frame |

CameraService holds `operation_mutex_` across serialized service/HAL operations. The source's in-flight gate coordinates capture callbacks with Stop. Backend Runtime releases its registry mutex before loader and backend callbacks, which may re-enter during module loading. On Stop, Controller requests flushing, moves the pipeline to NULL, waits for quiescence, retries a pending frame release and unbinds; Service then stops/closes/destroys HAL and unloads the module. If quiescence fails, dependent objects remain owned instead of being freed under an active callback.

Copy-first costs memory bandwidth but makes downstream buffer lifetime independent of camera memory. RTP/JPEG uses available GStreamer elements and a bounded queue, but UDP has no delivery acknowledgement or authentication. One production capture path and shared userspace simplify board portability; they do not make the two firmware images interchangeable. No recording, zero-copy, custom V4L2 kernel driver or Internet-facing security design is implemented.

For the next level of detail, read [camera](camera-subsystem.md) → [media](media-subsystem.md) → [control](control-subsystem.md) → [platform integration](platform-integration.md). [Getting started](getting-started.md) gives owner-run commands; [verification](verification.md) records which outcomes remain untested.

# Media subsystem

GStreamer turns the HAL's temporary camera frame view into independently owned media buffers and, in network mode, encodes them for an Ubuntu receiver. The `libgstcamstreamsrc.so` **plugin** registers the `camstreamsrc` **element**; the element is a runtime pipeline instance, not the library file. **Pads** connect elements, **caps** describe negotiated format and timing, and a **GstBuffer** carries actual bytes and timestamps. A **pipeline** manages their shared state and clock. RVM uses these primitives directly; it does not add a second camera acquisition path. The [source plugin](../plugins/camstreamsrc/src/camstreamsrc.c) is C/GObject; [MediaController](../libs/media/src/media_controller.h) is an internal C++17 interface used by CameraService and the network tests. The Camera Subsystem handles devices and frame tokens. The Media Subsystem depends on HAL through the source plugin and manages GStreamer output.

## Source and pipeline boundaries

`camstreamsrc` subclasses `GstPushSrc`, which asks the source to produce each `GstBuffer`. A custom source is needed because CameraService owns a HAL camera and the plugin must borrow that configured session; a production `v4l2src` would create another V4L2 acquisition owner. The source neither opens a device nor calls `ioctl`. It accepts a driver-confirmed YUYV mode, advertises it as GStreamer `video/x-raw,format=YUY2`, and validates caps before output. A camera's advertised modes are not automatically source caps.

```mermaid
flowchart LR
    H["HAL: borrowed YUYV frame"] --> S["camstreamsrc: YUY2 copy; release HAL token"]
    S -->|"local mode only: raw GstBuffer"| F["fakesink"]
    S -->|"network mode only: raw GstBuffer"| Q["queue: 2 buffers; drop oldest"]
    Q --> J["jpegenc: JPEG image"] --> P["rtpjpegpay: RTP packets"] --> U["udpsink: UDP datagrams"]
    U -->|"RTP/JPEG over UDP"| R["Ubuntu: udpsrc → jitterbuffer → depay → decode → video sink"]
```

These are the two output paths with processing disabled. MediaController selects one output per
session. Sender element links carry GStreamer buffers. The link from `udpsink` to the separate
Ubuntu receiver carries UDP datagrams.

The controller owns the pipeline, lifecycle and bus. Its directly composed [Streaming component](../libs/media/src/streaming/streaming.cpp) creates the selected output and registers sender observations. Internals live under `libs/media/src/` and [shared value types](../libs/media/include/camstream/media/media_types.h) under `include/`. Network mode uses a two-buffer queue that drops the oldest frame under backpressure. `rtpjpegpay` uses payload type 26 and a 1200-byte MTU. The operator selects the UDP destination when the server starts. See [getting started](getting-started.md#receive-video-on-ubuntu) for the receiver pipeline.

## Software scaler and JPEG snapshot

The [scaler functions](../libs/media/src/scaler/scaler.cpp) validate a requested RTP/JPEG
downscale against the active HAL mode. Output keeps YUY2, the same frame rate and square-pixel
aspect ratio. Dimensions must be positive, fit the buffer representation, be multiples of eight
and be at most 2040. Upscaling and changes in aspect ratio are rejected. Equal sizes bypass
scaling. The scaler implementation is a set of functions that configure GStreamer's existing
`videoscale` and `capsfilter` before network JPEG encoding. With scaling active, the controller
uses a one-second readiness deadline after PLAYING while it waits for the first encoded JPEG
and checks the encoder-input caps. This deadline applies to the readiness loop. With scaling
bypassed, Status reports the effective output once observed.

```mermaid
flowchart TB
    S["camstreamsrc / owned raw copies"] --> T["Raw tee"]
    T --> C["Capture queue / one frame"]
    C --> G["Request gate"] --> E["jpegenc / original size"]
    E --> A["appsink → owned JPEG result"]
    T --> Q["Output queue / two frames"]
    Q -->|"Local only"| L["fakesink"]
    Q -->|"Network only"| V["Optional scale and caps filter"]
    V --> J["jpegenc → rtpjpegpay"] --> U["udpsink"]
```

This graph shows Capture enabled. MediaController selects one output, Local or Network.
The raw tee feeds the Capture branch before scaling. With Capture disabled, the source links
directly to the selected output. Scale-only operation uses the network queue, scaler and
encoder chain without a tee.

[Capture](../libs/media/src/capture/capture.cpp) admits one frame whose sampled source PTS is
strictly greater than the request's sampled pipeline running time. The source samples PTS after
HAL acquisition. This check compares pipeline timestamps and places no guarantee on sensor
exposure time or the exact dequeue order relative to the request. The encoder's output PTS
must match the admitted job. An expired or cancelled request frees the waiter, but its job keeps
the slot until matching completion or Stop.
The gate drops idle frames before encoding and appsink disables asynchronous preroll.

Capture supports active modes up to 1920×1080 and uses JPEG quality 85. The application checks the
1 MiB payload cap before copying into the caller's owned result. GStreamer can allocate the encoded
buffer before that check. Capture callbacks never acquire from HAL. Both branches share the bus
and can fault the same session.

Both target configurations select the JPEG plugin. JPEG reduces raw YUY2 network bandwidth
without adding a new camera format to HAL. It costs CPU and does not provide interframe
compression. UDP avoids a blocking media acknowledgement path, and delivery and ordering are
not guaranteed. The bounded queue favors recent frames when encoding falls behind. Measure
drops and decoded delivery on Ubuntu before drawing performance conclusions.

In the [illustrative C270 journey](architecture.md#purpose-and-example), a requested 640×480 YUYV frame has two bytes per pixel: a tightly packed copy would contain `640 × 480 × 2 = 614,400` raw bytes. The driver may use a larger row stride, so `camstreamsrc` validates byte counts and copies only the active row bytes. YUYV in V4L2 and YUY2 in GStreamer name the same packed 4:2:2 representation here; this mapping is **not JPEG compression**. `jpegenc` converts raw YUY2 frames into compressed JPEG images. `rtpjpegpay` packetizes those JPEG images for RTP; it does not encode them again. `udpsink` transmits packets, and Ubuntu depayloads and decodes them before display. Caps describe each stage's expected representation; they do not contain the frame payload or prove delivery.

## Frame copy, timestamps and failures

```mermaid
sequenceDiagram
    participant G as GstPushSrc create
    participant H as HAL Core / public API
    participant B as V4L2 backend
    participant D as Downstream GStreamer
    G->>H: bounded wait and acquire
    H->>B: poll / DQBUF
    B-->>H: borrowed plane and backend-private token
    H-->>G: borrowed plane and new public token
    G->>G: validate metadata, allocate and copy rows
    G->>H: release public token
    H->>B: QBUF
    B-->>H: QBUF succeeds
    H-->>G: public release succeeds
    G-->>D: publish independent GstBuffer
```

The source validates the frame's format, dimensions, plane pointer, stride and byte bounds before copying. Row-by-row copying removes driver padding and produces tightly packed YUY2 data. The original Memory-Mapped (MMAP) plane remains owned by the backend; GStreamer owns the copy. This costs memory bandwidth but avoids retaining the HAL instance, module or mapping for an unpredictable downstream buffer lifetime. No zero-copy or DMA-BUF path is implemented.

Successful HAL release **precedes publication**. On allocation, mapping or validation failure, the source still attempts checked token release and publishes no normal buffer. On release failure it retains pending cleanup ownership, reports a flow error and permits a serialized retry after the pipeline quiesces. GStreamer unref of the copied buffer does not release a HAL token.

In [`camstream_src_create()`](../plugins/camstreamsrc/src/camstreamsrc.c), the ordering is visible in this shortened source sequence; `output` is the new, already copied buffer:

```c
if (camstream_camera_release_frame(camera, token) != CAMSTREAM_CAMERA_STATUS_OK)
{
    failure = "HAL release_frame failed; token retained for session cleanup";
    g_mutex_lock(&source->lock);
    source->pending_token = token;
    source->faulted = TRUE;
    g_mutex_unlock(&source->lock);
    token = 0U;
    goto done;
}
token = 0U;
GST_BUFFER_PTS(output) = pts;
```

These are contiguous statements from the release/publication boundary; the [source](../plugins/camstreamsrc/src/camstreamsrc.c) contains the surrounding flow and cleanup paths.

Presentation timestamp (PTS) is estimated from pipeline running time near acquisition, not copied directly from the backend's monotonic timestamp. Nominal duration derives from the confirmed active frame interval. `DISCONT` marks the first frame or a sequence gap. Neither metadata field measures physical exposure time, end-to-end latency or decoded receiver rate. The service's `local_pipeline_frames` counts `fakesink` handoffs in local mode and completed JPEG buffers before RTP in network mode. Receiver FPS requires a separate decoded-frame count on Ubuntu.

If the driver really confirms 30/1 FPS in the illustrative request, the nominal duration is 1/30 second; that is a metadata calculation, not an observed frame interval. A driver-confirmed 15/1 mode would use 1/15 second instead. Receiver-side counts over measured time establish delivered FPS; board-side caps and counters cannot substitute for them.

## Bus, state and teardown

GStreamer moves through NULL, READY, PAUSED and PLAYING. An asynchronous transition requires completion checking, and caps negotiation occurs as frames flow. MediaController owns the pipeline, source plugin reference and bus. The pipeline bin owns attached elements. Streaming tracks its output elements and observation handles for teardown. The bus sync handler observes ERROR/end-of-stream (EOS) and returns `GST_BUS_PASS`. `gst_bus_pop()` removes a queued message and transfers ownership to `MediaController::poll_bus()`, which calls `gst_message_unref()` after handling it. Use one bus consumer so Service can observe faults.

On Stop, the controller closes snapshot admission and requests source stop/flushing. It confirms
NULL and callback quiescence, retries any pending HAL frame release, then unbinds the source. It
detaches the appsink callback and Capture probe, releases tee request pads and removes the RTP
encoder probe if installed. The Local handoff connection follows the fakesink's lifetime.
It clears the bus sync handler before releasing the bus and graph. CameraService
can then perform its state-valid HAL cleanup. A failure to reach quiescence, release a pending frame
or unbind retains the dependent context for retry. See the [shutdown contract](architecture/system-contracts.md#44-per-instance-serialization-and-shutdown).

## Verification boundary

The simulated backend and fault tests cover caps, stride, timestamps, allocation/acquire/release failures, flushing and repeated sessions. `gst-inspect-1.0` confirms plugin discovery, not frame delivery. Board-side local mode can establish source-to-sink operation; network mode also needs receiver-side caps, decoded count and timing. See [verification](verification.md) and the [engineering conventions](engineering/project-conventions.md). Official concepts are in the [GStreamer application manual](https://gstreamer.freedesktop.org/documentation/application-development/basics/index.html) and [plugin writer's guide](https://gstreamer.freedesktop.org/documentation/plugin-development/basics/index.html).

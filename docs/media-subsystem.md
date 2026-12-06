# Media subsystem

GStreamer turns the HAL's temporary camera frame view into independently owned media buffers and, in network mode, encodes them for an Ubuntu receiver. The `libgstcamstreamsrc.so` **plugin** registers the `camstreamsrc` **element**; the element is a runtime pipeline instance, not the library file. **Pads** connect elements, **caps** describe negotiated format and timing, and a **GstBuffer** carries actual bytes and timestamps. A **pipeline** manages their shared state and clock. RVM uses these primitives directly; it does not add a second camera acquisition path. The [source plugin](../plugins/camstreamsrc/src/camstreamsrc.c) is C/GObject; the [controller](../libs/gstreamer-controller/src/gstreamer_controller.cpp) is C++17.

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

The Controller selects exactly one of these two graphs per session. Arrows after `camstreamsrc` carry GStreamer buffers through element links; only `udpsink` sends UDP datagrams. The receiver is a separate process on Ubuntu.

The controller creates, links and starts the selected graph. Network mode uses a two-buffer downstream-leaky queue so a slow encoder does not grow unbounded queued frames. `rtpjpegpay` uses static payload type 26 and a 1200-byte Maximum Transmission Unit (MTU). RTP-JPEG has additional active-dimension constraints (multiples of eight, at most 2040) beyond the local source's YUYV/even-width and representability checks. The destination is a numeric IPv4 address and UDP port selected when the server starts, not a per-RPC field. The Ubuntu receiver pipeline is documented with runnable commands in [getting started](getting-started.md#receive-video-on-ubuntu).

JPEG is available in the target GStreamer package set and reduces raw YUY2 network bandwidth without adding a new camera format to HAL. It costs CPU and does not provide interframe compression. UDP avoids a blocking media acknowledgement path and fits RTP/JPEG's packet model, but packet loss, ordering and receiver availability are not guaranteed. The bounded queue favors recent frames when encoding falls behind; measure drops and decoded delivery on Ubuntu before claiming performance.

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

Presentation timestamp (PTS) is estimated from pipeline running time near acquisition, not copied directly from the backend's monotonic timestamp. Nominal duration derives from the confirmed active frame interval. `DISCONT` marks the first frame or a sequence gap. Neither metadata field measures physical exposure time, end-to-end latency or decoded receiver rate. The controller's `local_pipeline_frames` counts `fakesink` handoffs in local mode and completed JPEG buffers before RTP in network mode. Receiver FPS requires a separate decoded-frame count on Ubuntu.

If the driver really confirms 30/1 FPS in the illustrative request, the nominal duration is 1/30 second; that is a metadata calculation, not an observed frame interval. A driver-confirmed 15/1 mode would use 1/15 second instead. Receiver-side counts over measured time establish delivered FPS; board-side caps and counters cannot substitute for them.

## Bus, state and teardown

GStreamer moves through NULL, READY, PAUSED and PLAYING. A successful link does not prove caps negotiation, and an asynchronous state transition requires completion checking. The controller owns pipeline, element and bus references. Its sync handler **observes** ERROR/end-of-stream (EOS) and returns `GST_BUS_PASS`; `gst_bus_pop()` is the consumer that drains and unreferences messages. A second bus consumer could steal the error from service observation.

On Stop, the controller requests source stop/flushing, transitions the pipeline to NULL, waits for source quiescence, retries any pending frame release and unbinds the borrowed HAL pointer. CameraService then performs HAL stop/close/destroy and module-reference release. `unlock` signals flushing, while a separate Stop intent prevents `unlock_stop` from reopening capture during teardown. If quiescence or unbind fails, dependent objects remain owned and the service reports a fault rather than freeing borrowed storage. [Control lifecycle](control-subsystem.md#configure-start-stop-and-failure) explains the service side.

## Verification boundary

The simulated backend and fault tests cover caps, stride, timestamps, allocation/acquire/release failures, flushing and repeated sessions. `gst-inspect-1.0` confirms plugin discovery, not frame delivery. Board-side local mode can establish source-to-sink operation; network mode also needs receiver-side caps, decoded count and timing. See [verification](verification.md) and the [engineering conventions](engineering/project-conventions.md). Official concepts are in the [GStreamer application manual](https://gstreamer.freedesktop.org/documentation/application-development/basics/index.html) and [plugin writer's guide](https://gstreamer.freedesktop.org/documentation/plugin-development/basics/index.html).

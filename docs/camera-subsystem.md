# Camera subsystem

The camera subsystem presents a stable C11 Hardware Abstraction Layer (HAL) to the source plugin while keeping Linux Video4Linux2 (V4L2) details in a replaceable backend. This boundary makes physical camera access and simulated regression tests use the same public operations. The [public types](../libs/camera-hal/include/camstream/camera/camera_types.h), [HAL operations](../libs/camera-hal/include/camstream/camera/camera_hal.h), [Backend SPI v2](../libs/camera-hal/include/camstream/camera/camera_backend.h) and [protected contracts](architecture/system-contracts.md) are authoritative for signatures and lifetime rules.

The board kernel's `uvcvideo` driver exposes a Video Capture node through the V4L2 framework. The RVM userspace backend opens that node to obtain a file descriptor (FD), sends `ioctl` requests to query capabilities and negotiate format/frame interval, maps driver-allocated slots with `mmap`, queues them with `VIDIOC_QBUF`, and later dequeues filled slots with `VIDIOC_DQBUF`. A mapped slot is camera storage; a token identifies a temporary right to release a dequeued frame. The copied GStreamer bytes have a separate owner and lifetime. The [cross-layer map](#cross-layer-operation-map) names the corresponding functions.

V4L2 is the **userspace API** to the Linux V4L2 framework; `uvcvideo` is the standard **kernel UVC driver** that implements capture for the Logitech C270. The RVM backend is a userspace C11 library, not either kernel component. A custom synthetic V4L2 kernel driver is future work. An adjacent UVC metadata node is not a Video Capture node. See the [system example](architecture.md#purpose-and-example) for the distinction between requested, active and delivered rates.

## Interfaces and implementation

```mermaid
flowchart LR
    S["CameraService: HAL and module client owner"] -->|"camera operations"| F["HAL facade"]
    S -->|"HAL load / unload"| F
    P["camstreamsrc: borrowed HAL caller"] --> F --> C["Core: state and public tokens"]
    F -->|"module load / unload"| R["Runtime: binding and module refs"]
    C -->|"create reservation / instance accounting"| R
    C -->|"SPI v2 callbacks"| V["V4L2 backend"]
    C -->|"same callbacks in tests"| SIM["Simulated backend"]
    V -->|"V4L2 ioctl / mmap"| K["Linux V4L2 framework / uvcvideo driver"]
```

The [facade](../libs/camera-hal/src/camera_hal.c) forwards public calls to [Core](../libs/camera-hal/src/camera_core.c). Core validates structure versions and sizes, owns per-camera state and maps a backend-private frame token to a process-unique, nonzero public token. The [Runtime](../libs/camera-hal/src/camera_backend_runtime.c) handles dynamic loading, constructor push binding, client references and create reservations. It does not hold its registry mutex across `dlopen`, `dlclose` or backend callbacks. A backend's ELF constructor fills a HAL-owned SPI v2 staging slot; it performs no device I/O. Invalid or old SPI modules fail binding instead of being treated as compatible.

The [V4L2 constructor](../backends/camera/v4l2/src/camera_backend_v4l2.c) installs the operation table. [Device](../backends/camera/v4l2/src/v4l2_device.c) creates and destroys private instances, opens/closes the FD, checks `VIDIOC_QUERYCAP`, and centralizes syscall interception for fake-I/O tests. [Config](../backends/camera/v4l2/src/v4l2_config.c) enumerates pixel formats, sizes and frame intervals and negotiates format/FPS. [Stream](../backends/camera/v4l2/src/v4l2_stream.c) owns buffer allocation, MMAP, queueing and streaming. The [simulated backend](../backends/camera/simulated/src/camera_backend_simulated.c) has private state and deterministic frames without a physical device; it replaces V4L2 for applicable host tests.

An **API** describes source-level operations and their meaning; an **ABI** constrains binary-visible symbols, types, layouts and calling conventions. The public HAL API/ABI is for the application and source plugin. Backend Service Provider Interface (SPI) v2 is the separate callback contract between Core and a dynamically loaded backend; it is not another application-facing HAL. UVC defines the USB camera class handled by `uvcvideo`, while V4L2 is the Linux interface used by RVM's userspace backend.

## Cross-layer operation map

The map follows one physical V4L2 session. The [service](../apps/camera-service/src/camera_service.cpp) owns the session, the [HAL facade](../libs/camera-hal/src/camera_hal.c) delegates to [Core](../libs/camera-hal/src/camera_core.c), and the [backend operation table](../backends/camera/v4l2/src/camera_backend_v4l2.c) selects functions in Device, Config and Stream. Loader operations use [Backend Runtime](../libs/camera-hal/src/camera_backend_runtime.c) directly; they are not Core camera calls. Capability enumeration happens during Open, while later queries read the instance's cached list.

| Stage | Service or source → public HAL | Core / Runtime → backend SPI | V4L2 userspace → kernel; ownership effect |
|---|---|---|---|
| Load and bind | `CameraService::configure_locked()` → `camstream_camera_hal_load_backend()` | Runtime `dlopen`; constructor claims `camstream_camera_hal_get_binding_slot_v2()` | No device I/O; Runtime owns module handle and Service owns one client reference |
| Create and open | Service → `camstream_camera_create()`, `camstream_camera_open()` | Core create reservation/instance; SPI `camera_create`, `camera_open` | `v4l2_create`, `v4l2_open`; `open()`, `VIDIOC_QUERYCAP`, then format/size/interval enumeration; backend owns FD and cached modes |
| Capabilities | Service `discover()` → `camstream_camera_get_capabilities()` and indexed `camstream_camera_get_stream_configuration()` | Core validates/dispatches SPI queries | `v4l2_get_capabilities` and `v4l2_get_stream_configuration` read modes cached by Open; temporary discovery camera is then closed/destroyed/unloaded |
| Configure | Service → `camstream_camera_configure()`; Controller checks active mode | `camera_core_configure` → SPI `camera_configure` | `v4l2_configure`: `VIDIOC_G_FMT/G_PARM`, `S_FMT/S_PARM`, `G_PARM`; validates confirmed YUYV geometry, stride and interval |
| Prepare buffers | Same Configure call; no extra public HAL operation | Same SPI callback calls private `v4l2_allocate_buffers()` | `VIDIOC_REQBUFS`, `QUERYBUF`, `mmap`, initial `QBUF`; backend owns mapped/queued slots before Configured is published |
| Start | Service → `camstream_camera_start()` | `camera_core_start` → SPI `camera_start` | `v4l2_start` issues `VIDIOC_STREAMON`; then Service starts Controller pipeline |
| Wait and acquire | `camstreamsrc` → `camstream_camera_wait_frame()` and `camstream_camera_acquire_frame()` | Core → SPI `camera_wait_frame`/`camera_acquire_frame`; Core maps private to public token | `v4l2_wait_frame` uses bounded `poll`; `v4l2_acquire_frame` uses `VIDIOC_DQBUF`; plane bytes remain backend-owned |
| Release | Source → `camstream_camera_release_frame(public_token)` after copying | Core looks up private token → SPI `camera_release_frame` | `v4l2_release_frame` issues `VIDIOC_QBUF`; only successful release removes Core's mapping |
| Stop | Service first quiesces Controller, then `camstream_camera_stop()` | `camera_core_stop` → SPI `camera_stop` | `v4l2_stop` uses `VIDIOC_STREAMOFF`; outstanding frames must be resolved |
| Close, destroy, unload | Service → `camstream_camera_close()`, `camstream_camera_destroy()`, `camstream_camera_hal_unload_backend()` | Core dispatches SPI `camera_close`/`camera_destroy`; Runtime final-unloads only after instance destruction | `v4l2_close` unmaps, attempts `REQBUFS(count=0)` and closes FD; backend destroy is best effort; module callbacks remain loaded through destruction |

The rows are logical phases, not a promise of one ioctl per public call or one thread for every stage. A recoverable cleanup warning after Linux `close()` can coexist with an Idle service result; inspect the diagnostic before declaring cleanup completely clean. Failed release or source quiescence changes the ownership path and must not be treated as a successful frame or safe final unload.

## Module and camera lifetime

```mermaid
sequenceDiagram
    participant S as CameraService
    participant C as HAL Core
    participant R as HAL Backend Runtime
    participant M as Loaded backend shared module
    participant E as ELF constructor in module
    participant O as Backend SPI v2 callbacks in module
    participant I as Private backend instance
    S->>R: load_backend(path)
    R->>M: dlopen (outside registry lock)
    M->>E: loader invokes constructor
    E->>R: claim and fill HAL-owned SPI v2 binding slot
    R->>R: validate binding and retain module handle
    R-->>S: module client reference
    S->>C: create(camera)
    C->>R: reserve create transaction
    R-->>C: bound operation table with active reservation
    C->>O: camera_create callback (outside registry lock)
    O->>I: allocate private state
    I-->>O: private instance pointer
    O-->>C: status and instance through callback output
    alt create succeeds
        C->>R: commit reservation as live instance
        C-->>S: opaque HAL camera
        loop each open, configure, start, stop or close operation
            S->>C: public HAL operation
            C->>O: matching SPI callback(private instance)
            O-->>C: status and data
            C-->>S: public result
        end
        S->>C: destroy HAL camera
        C->>O: camera_destroy(private instance)
        C->>R: record instance destruction
    else create fails after partial allocation
        C->>O: camera_destroy(partial instance, if non-null)
        C->>R: cancel reservation after cleanup
        C-->>S: error
    end
    S->>R: unload_backend()
    R->>M: final dlclose only when no instances or reservations
```

The participants are logical roles within one process. During `dlopen`, the ELF constructor fills the HAL-owned SPI operation table. Core later calls `camera_create` and `camera_destroy` through that table. Runtime uses its registry mutex for reservation and accounting transitions and releases it before invoking loaders or backend callbacks. CameraService owns the HAL instance and module client reference from Configure through cleanup. The source borrows the HAL instance only during pipeline use.

A create reservation keeps the callback code loaded until create completes and protects destruction of any partial instance before cancellation. A nonfinal client-reference release decrements the count and can succeed with a live camera. Only release of the final client reference can invoke `dlclose`, and Runtime refuses that release while an instance or reservation remains. The backend `destroy` callback returns `void` and attempts final cleanup, including after partial initialization.

## Configuration and frame ownership

`VIDIOC_ENUM_FMT`, `VIDIOC_ENUM_FRAMESIZES` and `VIDIOC_ENUM_FRAMEINTERVALS` build a bounded capability view. Configure distinguishes requested values from driver-confirmed active values: it uses `S_FMT`, `S_PARM` and `G_PARM`, validates the result and asks Stream to allocate buffers before publishing Configured. The current source path accepts YUYV only; an advertised mode is not evidence of delivered frames. The active mode must also satisfy the media controller before CameraService commits its state.

```mermaid
flowchart LR
    Q["Driver-owned queued MMAP buffer slot"] -->|"poll, DQBUF"| P["Dequeued slot: borrowed plane bytes"]
    P -->|"backend identifies slot"| T["Backend-private token identity"]
    T -->|"Core validates and records"| U["Public HAL token identity"]
    P -->|"source copies active rows"| G["Independent GstBuffer bytes"]
    U -->|"checked HAL release / QBUF"| Q
    U -.->|"release fails"| F["Pending cleanup; no normal publication"]
```

The backend owns the FD, mappings and queue state. A dequeued frame exposes a temporary read-only plane view. Core maps the backend-private token to a public token that can be released only on the owning camera. `camstreamsrc` copies the active rows while the view is valid. On successful HAL release, backend `VIDIOC_QBUF` returns the slot to the driver and Core removes the public mapping. Only then can the source publish the independent copy. If `QBUF` fails, the token remains outstanding for a serialized cleanup attempt and the source publishes no normal buffer. Token zero is never published, and process-wide public tokens are never recycled after exhaustion.

This small excerpt from [`camera_core_release_frame()`](../libs/camera-hal/src/camera_core.c) shows why the mapping remains after a backend release failure:

```c
const camstream_camera_status_t status = release_backend_token(camera, camera->frames[index].backend_token);
if (status == CAMSTREAM_CAMERA_STATUS_OK)
{
    if (index + 1U < camera->frame_count)
    {
        memmove(&camera->frames[index], &camera->frames[index + 1U],
                (camera->frame_count - index - 1U) * sizeof(*camera->frames));
    }
    --camera->frame_count;
}
return status;
```

These are contiguous source statements. A failed backend `QBUF` cannot safely be represented as a successful public release.

Stream uses bounded `poll`, `VIDIOC_DQBUF` and `VIDIOC_QBUF`. A frame marked `V4L2_BUF_FLAG_ERROR` is warned about, discarded and requeued when possible; a failed requeue is reported. A `NULL` result from `mmap` is rejected during Configure because HAL v1 cannot expose a NULL plane, even though the Linux failure sentinel is `MAP_FAILED`. Partial buffer setup and later stream failures follow explicit rollback/cleanup paths. See [media copy-first behavior](media-subsystem.md#frame-copy-timestamps-and-failures) for the point where borrowed bytes become independent GStreamer data.

## Verification boundary

Host tests exercise HAL tokens, loader reservations, failure rollback, simulated frames and V4L2 fake I/O without asserting real camera delivery. A board test must identify the actual capture node, inspect driver-confirmed active format/FPS, count delivered frames and preserve kernel USB/V4L2 logs. The [verification strategy](verification.md) keeps these evidence levels separate.

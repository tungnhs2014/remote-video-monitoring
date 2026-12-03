# RVM engineering conventions

These rules describe the current implementation. Owner-approved interfaces and the [system contracts](../architecture/system-contracts.md) govern behavior. MISRA C, CERT C, Barr-C and Clean Code inform relevant reviews; no full compliance or certification is claimed.

## General conventions

| Layer | Language | Boundary |
|---|---|---|
| HAL facade, Core, Backend Runtime and camera backends | C11 | Public HAL C ABI and Backend SPI v2 |
| `camstreamsrc` | C/GObject | Public HAL calls; no direct V4L2 I/O |
| Controller, Service and gRPC | C++17 | Pipeline/session state and application serialization |
| Linux kernel | Kernel style | Separate from RVM userspace formatting |

Public headers state consumer-facing contracts; private state stays under module `src/`. The HAL facade forwards public calls, Core owns camera state/tokens/rollback, Runtime owns binding/references, and V4L2 Device/Config/Stream split by resources. Use `camstream_camera_*` for public HAL operations, `camera_*` for backend callbacks and `v4l2_*` for backend helpers. Do not rename ABI or protobuf fields for style.

Keep functions focused on coherent work, separate processing sections with blank lines and document non-obvious ownership or cleanup decisions. Split only when a helper has a real responsibility. Selective Doxygen covers public API lifetime, thread-safety and error contracts. Preserve approved behavior and avoid duplicate owners, extra frameworks or abstractions without a requirement.

The repository `.clang-format` targets Allman braces, four-space indentation, eight-space continuation, grouped long signatures and approximately 140 columns with clang-format 14. Conditional `extern "C"` blocks have a scoped formatter exclusion and require visual review. Keep CMake target/dependency/install groups readable; Buildroot Makefiles and SysV shell follow their own conventions. Formatting must not change cleanup or logic.

## C11 and ABI

Initialize every resource explicitly, check allocation/size arithmetic before computing it, capture `errno` immediately after a failed syscall and roll back in reverse acquisition order. Do not reinterpret incompatible struct sizes, alter public layout or allow backend callbacks to outlive a loaded module. A backend constructor performs SPI binding only; device I/O belongs to instance operations. Runtime reserves create/unload transitions under its mutex and invokes loaders and backend callbacks after releasing it. Partial create cleanup completes before reservation cancellation.

Public frame tokens and backend-private tokens are distinct identities. Failed release retains the public mapping or pending cleanup ownership until a checked retry; a warning is not proof of release. Resource ownership, FD/MMAP/queue transitions and status mapping are reviewed together.

## C++17 and C boundaries

CameraService owns its HAL camera and module client reference. GStreamerController owns its pipeline and bus; the source borrows HAL. Use RAII with a deleter matched to the C API and inspect GStreamer transfer annotations before bin-add or unref. A class owning an FD, `GstObject*` or HAL handle must not copy it accidentally: delete copy operations or define valid value semantics. Permit moves only when the moved-from object remains destructible. `std::unique_ptr` denotes exclusive ownership; `std::shared_ptr` requires a real shared lifetime and does not make its object thread-safe.

A borrowed `const T&`, pointer or `std::string_view` must not outlive its storage. A nullable pointer says nothing about ownership; `std::move` permits a move but does not guarantee one. Destructors do not throw. No C++ exception may escape a C callback; contain it inside the callback and preserve its declared return type, including void cleanup. The C11 HAL does not need a bridge for callbacks that violate this contract. Never return a pointer into a temporary C++ string.

Preserve the primary failure while reporting cleanup failures separately. Distinguish validation, state conflict, device I/O, pipeline/bus faults and network receiver observations. An internal log line is not an RPC result.

## GStreamer and media

The source uses bounded HAL wait/acquire, validates format, token, plane, stride and byte bounds, copies active YUYV rows into independent YUY2 `GstBuffer` memory, then successfully releases the HAL token before publication. On validation/allocation/map failure, attempt checked release; on release failure, retain cleanup ownership and publish no normal buffer. A GstBuffer unref frees the copy only. Wrapped HAL memory, DMA-BUF and zero-copy need separate lease/lifetime evidence.

Inspect transfer annotations for each `GstElement`, `GstPad`, `GstCaps`, `GstBuffer`, `GstMemory`, `GstBus`, `GstMessage` and `GstClock`. Pair buffer map/unmap and release owned caps, messages, `GError` and debug strings on every path. Linking elements does not prove caps negotiation; `GST_STATE_CHANGE_ASYNC` does not prove PLAYING. Source PTS approximates acquisition using pipeline running time; nominal duration uses active FPS, not delivered FPS. Mark first frames and sequence gaps with `DISCONT`.

The bus sync handler observes ERROR/EOS and returns `GST_BUS_PASS`; `gst_bus_pop()` consumes and unreferences queued messages. Do not add a competing consumer. The poll FD from `gst_bus_get_pollfd()` is borrowed: never read, write or close it; keep the bus alive while polling and drain messages through GstBus APIs. Bus errors must reach service status, not only logs. A network Start or sender frame counter does not establish Ubuntu receipt or decoding.

Handle live-source `NO_PREROLL`/ASYNC transitions and `GstBaseSrc` `unlock`/`unlock_stop` according to their class contracts. A canceled source create with no outstanding token, or after successful checked release, returns `GST_FLOW_FLUSHING`; failed release retains cleanup ownership and returns `GST_FLOW_ERROR`, without publishing a buffer. The process can outlive multiple sessions, so do not call `gst_deinit` per Stop.

## Ownership and synchronization

CameraService intentionally holds `operation_mutex_` across serialized service and same-instance HAL operations. A short generation/state lock alone does not provide HAL caller serialization. The source's in-flight gate coordinates capture with Stop; gRPC handlers and GStreamer callbacks can run on different threads. Document lock order, use condition-variable predicates and avoid detached resource-owning threads.

Controller Stop requests source stop/flushing, transitions pipeline to NULL, waits for quiescence, retries pending frame release, then unbinds. CameraService only then stops/closes/destroys HAL and releases the module client reference. `unlock` cancels a blocked create; `unlock_stop` must not reopen admission while Stop intent remains. If bounded quiescence fails, retain dependent contexts and report Faulted instead of racing teardown. Runtime's registry mutex must be released before loader/backend callbacks; it is separate from the service operation mutex.

## Logging and review

Use shared `CAM_LOGE/W/I/D` and preserve `errno` across logging. Common Logger records use CLOCK_MONOTONIC `mono_ms` when available and `mono_ms=unavailable` otherwise; complete records are serialized. RPC `duration_ms` measures operation elapsed time separately. Do not log per frame, credentials or private captures.

Review public C headers as both C11 and C++17, compare HAL/SPI layout and exported symbols when affected, and inspect each GStreamer reference transfer, buffer lifetime and bus message path. Exercise Configure/Start/Stop/Status races, stale generation, lost reply reconciliation, repeated sessions, fault cleanup and shutdown. Record host, ARM and board results separately. `gst-inspect-1.0` establishes discovery, not delivery; a disabled LeakSanitizer establishes no leak-free result.

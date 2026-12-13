# RVM engineering conventions

These rules describe the current implementation. Owner-approved interfaces and the [system contracts](../architecture/system-contracts.md) govern behavior. MISRA C, CERT C, Barr-C and Clean Code inform relevant reviews; no full compliance or certification is claimed.

## General conventions

| Layer | Language | Boundary |
|---|---|---|
| HAL facade, Core, Backend Runtime and camera backends | C11 | Public HAL C ABI and Backend SPI v2 |
| `camstreamsrc` | C/GObject | Public HAL calls; no direct V4L2 I/O |
| Controller, Service and gRPC | C++17 | Pipeline/session state and application serialization |
| Linux kernel | Kernel style | Separate from RVM userspace formatting |

Public headers state consumer-facing contracts; private state stays under module `src/`. Install only
intended public headers. The HAL facade forwards public calls, Core owns camera state/tokens/rollback,
Runtime owns binding/references, and V4L2 Device/Config/Stream split by resources. Keep includes at the
narrowest required boundary; include a type's defining header rather than relying on accidental
transitive includes. Put public constants and types beside their public contract, and private state and
test seams beside their owner. Group functions by responsibility and lifecycle so acquisition and its
cleanup can be reviewed together.

Use conventional C++ classes with explicit private state and out-of-line implementation. Prefer
direct composition for components whose lifetimes follow their owner. Add indirection only when
an actual requirement justifies it. MediaController coordinates the shared pipeline, bus and
teardown. Streaming owns the selected output and sender observations. Capture gates snapshot
requests, tracks the admitted encoder job and copies the resulting JPEG. The scaler functions
validate and configure the optional downscale. Keep these internal headers under Media's `src/`
and expose the required includes through CMake build interfaces. Shared media value types live
under `include/`. MediaController is an internal interface for source-tree consumers.

## Naming and source organization

Keep the established `camstream_camera_*` public C names, `camera_*` backend callbacks and `v4l2_*`
private helpers. Internal C helpers name the action or invariant they enforce. Use PascalCase for
C++ classes and `m_camelCase` for private C++ member variables in production code, tests and test
doubles. Keep snake_case for C functions, C structure members, C++ methods, local variables, parameters
and filenames where the existing contract permits it. Preserve public fields, overrides, ABI and
protobuf identifiers. Use existing uppercase macro/constant conventions. Boolean names should
state the condition or intent (`m_moduleLoaded`, `stop_intent`), while resource and lock names identify
what they own or serialize. Put units in names when ambiguous (`timeout_ms`, `frame_count`), and
distinguish HAL public tokens from backend-private tokens. Test names should identify the operation and
failure being exercised rather than a historical milestone.

Keep functions focused on coherent work, separate processing sections with blank lines and document
non-obvious ownership or cleanup decisions. Split only when a helper has a real responsibility.
Preserve approved behavior and avoid duplicate owners, extra frameworks or abstractions without a
requirement.

## Interface and implementation comments

Use selective, accurate English Doxygen on public APIs. Document purpose (`@brief`), applicable
`@param[in]`, `@param[out]` or `@param[in,out]`, required caller initialization, `@return` status,
output validity on failure, ownership and lifetime, thread serialization, callback restrictions and
numeric units/bounds when they affect correct use. Document public data members by contract rather
than repeating their names. A private cross-file declaration needs a concise reservation, lock or
ownership invariant when reordering a call could break cleanup; trivial private declarations need no
public-style parameter list. Put shared invariants near the owning state type and local reasons beside
the branch they explain. Avoid duplicating header contracts at definitions or narrating obvious code.

For example, an acquire output with a caller-initialized ABI header is `@param[in,out]`, not merely an
output pointer. Explain which header fields the caller sets and whether a failed call publishes a
token. For a private create reservation, state when the reservation is committed or canceled and why
a partial instance must be destroyed first.

The repository [`.clang-format`](../../.clang-format) uses clang-format 14, Allman braces, four-space indentation, eight-space continuation and a **100-column target**. Keep a short signature on one line; wrap a long signature into a few readable lines without forcing one parameter per line. Preserve meaningful property/type/value grouping in long GStreamer variadic calls, using a narrowly scoped formatter exclusion only when clang-format cannot retain it. The column target is a readability guide for literals or declarations that become worse when broken. Conditional `extern "C"` blocks have a scoped formatter exclusion and require visual review. Keep CMake target/dependency/install groups readable; Buildroot Makefiles and SysV shell follow their own conventions. Formatting must not change cleanup or logic.

Separate input/state validation, acquisition, configuration, main work, synchronization, rollback,
cleanup, protected-state updates and result finalization where the phase changes. Keep an operation
beside its immediate error check; add a blank line when it helps a reviewer see a new phase, not after
every condition. Use named intermediate results and semantic guards to simplify dense predicates or
nested ternaries. Keep cleanup in reverse ownership order and preserve the primary failure while
reporting cleanup failures. A helper should own a coherent responsibility rather than merely reduce
line count. Avoid mass renaming of stable interfaces. For example, the [source binding](../../plugins/camstreamsrc/src/camstreamsrc.c) distinguishes null-unbind from an invalid nonnull camera explicitly:

```c
if (camera == NULL && active != NULL)
{
    return FALSE;
}
if (camera != NULL && (active == NULL || !valid_active(active)))
{
    return FALSE;
}
```

In the private [Streaming component](../../libs/media/src/streaming/streaming.cpp), long `g_object_set()` calls keep each property beside its value so a reviewer can check the queue limit and drop policy:

```cpp
g_object_set(m_queue,
        "max-size-buffers", maximum_queued_frames,
        "max-size-bytes", 0U,
        "max-size-time", G_GUINT64_CONSTANT(0),
        "leaky", queue_leak_oldest,
        nullptr);
```

Keep public C headers self-contained for C11 and C++17 consumers. Keep tests beside their component
or under `tests/build-compatibility/`, `tests/camera-hal/`, `tests/camera-service/`, `tests/network/`
and `tests/media/` for cross-component media and snapshot RPC scenarios. See
[verification](../verification.md) for the current CTest inventory and optional diagnostics.
A test should name the failing stage and clean up what it acquired. CMake
groups target creation, compile settings, dependencies and installation without hiding dependencies
behind extra abstractions; board scripts check required preparation and cleanup commands and never
report success after a required cleanup failure. Keep Linux kernel style separate from userspace rules.

## C11 and ABI

Initialize every resource explicitly, check allocation/size arithmetic before computing it, capture `errno` immediately after a failed syscall and roll back in reverse acquisition order. Do not reinterpret incompatible struct sizes, alter public layout or allow backend callbacks to outlive a loaded module. A backend constructor performs SPI binding only; device I/O belongs to instance operations. Runtime reserves create/unload transitions under its mutex and invokes loaders and backend callbacks after releasing it. Partial create cleanup completes before reservation cancellation.

Public frame tokens and backend-private tokens are distinct identities. Failed release retains the public mapping or pending cleanup ownership until a checked retry; a warning is not proof of release. Resource ownership, FD/MMAP/queue transitions and status mapping are reviewed together.

## C++17 and C boundaries

CameraService owns its HAL camera and module client reference. MediaController owns its pipeline and bus; the source borrows HAL. Use RAII with a deleter matched to the C API and inspect GStreamer transfer annotations before bin-add or unref. A class owning an FD, `GstObject*` or HAL handle must not copy it accidentally: delete copy operations or define valid value semantics. Permit moves only when the moved-from object remains destructible. `std::unique_ptr` denotes exclusive ownership; `std::shared_ptr` requires a real shared lifetime and does not make its object thread-safe.

A borrowed `const T&`, pointer or `std::string_view` must not outlive its storage. A nullable pointer says nothing about ownership; `std::move` permits a move but does not guarantee one. Destructors do not throw. No C++ exception may escape a C callback; contain it inside the callback and preserve its declared return type, including void cleanup. The C11 HAL does not need a bridge for callbacks that violate this contract. Never return a pointer into a temporary C++ string.

Preserve the primary failure while reporting cleanup failures separately. Distinguish validation, state conflict, device I/O, pipeline/bus faults and network receiver observations. An internal log line is not an RPC result.

## GStreamer and media

The source uses bounded HAL wait/acquire, validates format, token, plane, stride and byte bounds, copies active YUYV rows into independent YUY2 `GstBuffer` memory, then successfully releases the HAL token before publication. On validation/allocation/map failure, attempt checked release; on release failure, retain cleanup ownership and publish no normal buffer. A GstBuffer unref frees the copy only. Wrapped HAL memory, DMA-BUF and zero-copy need separate lease/lifetime evidence.

Inspect transfer annotations for each `GstElement`, `GstPad`, `GstCaps`, `GstBuffer`, `GstMemory`, `GstBus`, `GstMessage` and `GstClock`. Pair buffer map/unmap and release owned caps, messages, `GError` and debug strings on every path. Linking elements does not prove caps negotiation; `GST_STATE_CHANGE_ASYNC` does not prove PLAYING. Source PTS approximates acquisition using pipeline running time; nominal duration uses active FPS, not delivered FPS. Mark first frames and sequence gaps with `DISCONT`.

The bus sync handler observes ERROR/EOS and returns `GST_BUS_PASS`. `gst_bus_pop()` removes a queued message and transfers ownership to the caller. `MediaController::poll_bus()` processes the message and calls `gst_message_unref()`. Keep a single bus consumer. The poll FD from `gst_bus_get_pollfd()` is borrowed. Keep the bus alive while polling. Never read, write or close the FD. Drain messages through GstBus APIs. Bus errors must reach service status. Verify Ubuntu receipt and decoding at the receiver.

Handle live-source `NO_PREROLL`/ASYNC transitions and `GstBaseSrc` `unlock`/`unlock_stop` according to their class contracts. A canceled source create with no outstanding token, or after successful checked release, returns `GST_FLOW_FLUSHING`; failed release retains cleanup ownership and returns `GST_FLOW_ERROR`, without publishing a buffer. The process can outlive multiple sessions, so do not call `gst_deinit` per Stop.

## Ownership and synchronization

CameraService intentionally holds `m_operationMutex` across serialized service and same-instance HAL operations. A short generation/state lock alone does not provide HAL caller serialization. The source's in-flight gate coordinates capture with Stop; gRPC handlers and GStreamer callbacks can run on different threads. Document lock order, use condition-variable predicates and avoid detached resource-owning threads.

Controller Stop closes Capture admission, flushes the source, confirms NULL/quiescence, retries pending frame release and unbinds. It detaches Capture callbacks, probes and request pads, then releases the bus and graph before CameraService cleans up HAL and releases its module client reference. Follow the [shutdown contract](../architecture/system-contracts.md#44-per-instance-serialization-and-shutdown) when cleanup fails. `unlock` cancels a blocked create. `unlock_stop` must keep source admission closed while Stop intent remains. Runtime releases its registry mutex before loader/backend callbacks. The service operation mutex continues to serialize same-instance HAL operations.

## Logging and review

Use shared `CAM_LOGE/W/I/D` and preserve `errno` across logging. Common Logger records use CLOCK_MONOTONIC `mono_ms` when available and `mono_ms=unavailable` otherwise; complete records are serialized. RPC `duration_ms` measures operation elapsed time separately. Do not log per frame, credentials or private captures.

Review public C headers as both C11 and C++17, compare HAL/SPI layout and exported symbols when affected, and inspect each GStreamer reference transfer, buffer lifetime and bus message path. Exercise Configure/Start/Stop/Status races, stale generation, lost reply reconciliation, repeated sessions, fault cleanup and shutdown. Record host, ARM and board results separately. `gst-inspect-1.0` establishes discovery, not delivery; a disabled LeakSanitizer establishes no leak-free result.

# System Architecture & Contract Baseline — Remote Video Monitoring

**Title:** Design and Implementation of a Remote Video Monitoring System

**Platform:** Shared userspace on BeagleBone Black and Raspberry Pi 3 Model B+.

**Current authority:** §§3–5 define protected architecture, ABI, ownership, token and lifecycle contracts; §§1–2 provide orientation. CameraService/session owns the HAL instance and backend module client reference; GStreamerController owns pipeline state, bus and coordinated teardown; `camstreamsrc` borrows HAL access. See the [system architecture](../architecture.md) and [verification strategy](../verification.md). Historical decision provenance remains in Git history and private local evidence.

## 1. Product purpose

The board captures a USB camera in a lab or equipment area, sends video to an Ubuntu receiver on the same LAN and accepts remote control. An operator can query the configured camera and its modes, request format/resolution/frame interval, start and stop streaming through gRPC, view video in a GStreamer receiver and inspect status/errors. A camera mapping is not proof of physical presence; the [gRPC contract](../../apps/grpc-control/README.md) defines discovery precisely.

The current scope is one webcam and one active stream per board. AI, recording, a browser dashboard, PTZ, cloud service and an Internet-facing endpoint require separate decisions.

## 2. One production acquisition path

The [architecture views](../architecture.md#physical-topology) show the physical and software paths. This contract fixes their ownership and interface boundaries.

- **Control plane:** gRPC Configure/Start/Stop/Status and session state.
- **Data plane:** device frames → V4L2 backend → HAL → GStreamer/network media.
- Control changes the video path's lifecycle; frame payload does not travel through gRPC.
- Production has one capture owner. Diagnostic `v4l2src` must not run on the same camera concurrently. The simulated backend **replaces** V4L2 in tests; it is not a second physical camera.

## 3. Responsibility & dependency boundaries

| Module | Owns | Must not own/depend on |
|---|---|---|
|Kernel/uvcvideo | USB/device/V4L2 kernel plumbing | Application RPC policy |
|V4L2 backend C11 | `device_fd`, ioctl, format/buffer/stream lifecycle, backend error | GStreamer/gRPC |
|Simulated backend C11 | Fake frame descriptors/payloads, deterministic test lifecycle | Physical camera |
|HAL C11 | C ABI, backend binding/loading, owned opaque camera instances, public token mapping, module lifetime | GStreamer/GStreamer symbols, gRPC/C++ STL |
|`camstreamsrc` C/GObject | Borrowed HAL access, caps, copy-first GstBuffer/metadata/frame release bridge | HAL instance/module reference; direct device open/ioctl |
|Controller C++17 | GStreamer pipeline state, bus and coordinated teardown | Direct backend fd/queue; HAL instance/module reference |
|CameraService C++17 | HAL instance and backend module client reference, authoritative session state, orchestration, RPC policy | Per-frame V4L2 mechanics |
|gRPC adapter | Validate requests, check cancellation and map statuses; gRPC/client enforce deadlines; **no authentication or TLS is implemented** | Own camera instance independently |
|Receiver | Decode/display video on laptop | Direct HAL/BBB device access |

Dependency arrow should generally point downward: gRPC adapter → service → controller/plugin → HAL → backend → kernel. HAL must build/test without GStreamer and RPC. Backend must be usable/testable without service. Avoid cyclic libraries and hidden singleton side channels.

Architecture/language and the ABI, ownership and concurrency invariants (§§4–5) are protected. Copy-first and the CameraService HAL owner placement are approved.

## 4. Protected HAL invariants

Protected invariants:

- Camera HAL public C ABI and `camstream_camera_status_t` ABI.
- Backend SPI v2 operation-table contract and opaque `camstream_camera_instance*` ownership; this backend-only interface is separate from the public HAL ABI.
- Per-instance backend state; HAL public vs backend internal frame token model.
- C-compatible status/error codes and exception policy in §4.1.
- Backend ELF constructor does **binding injection only**, no device I/O.
- Destroy instance **before** backend module unload.
- Maintain create/unload reservation until backend create/destroy transaction complete.
- Do **not** hold runtime mutex across backend callbacks.
- Source open/capability/configuration enumeration is not a HAL camera-list API.

### 4.1 ABI and exception policy

The application-facing public C ABI retains signatures, field order/types, status representation and opaque handles.
Backend SPI v2 uses constructor push-binding with HAL-owned staging and operations, preserving callback signatures and opaque backend instances. Old v1 modules must fail to load rather
than being interpreted as v2. SPI v2 uses fixed HAL-owned slots and exact size checks; extensions require a new hook.
Preserve minimum `struct_size` acceptance for unchanged public v1 structures; do not invent
reserved-field rejection. No private mutex or C++ type enters the public ABI. Binary compatibility verification belongs
to the local verification gates and [verification evidence](../verification.md), separately for host and ARM.

C++ callbacks must contain their own exceptions and preserve declared signatures/status behavior; void cleanup callbacks remain void and nonthrowing. Pure C11 HAL/runtime/backends require no C++ bridge to catch callbacks that violate this contract.

### 4.2 Frame tokens

- Public HAL tokens are process-wide unique and nonzero. They belong to a separate identity/ownership domain from backend-private tokens; numeric values may coincide. One camera cannot release another camera's public token even if private values match.
- The public allocator is process-lifetime state. It does not reset on camera destruction or backend unload/reload. After issuing `UINT64_MAX`, its zero/exhausted sentinel remains exhausted; it must not wrap and reuse tokens.
- Preserve the existing allocation-failure status/cleanup, mapping order, stale/duplicate validation and distinction between pending cleanup and ownership fault. No arbitrary fixed token capacity is introduced by migration.
- During normal live-instance release/rollback, remove an outstanding mapping only after successful backend release. On failure, retain the mapping or pending-cleanup ownership according to the existing path; do not silently discard or reuse it. Final destruction remains the best-effort baseline in §4.4: it attempts cleanup, clears tracking and proceeds to backend destruction even if attempts fail; do not turn destroy into indefinite retention/wait.

<a id="43-module-references-and-loader-transaction--preserved-baseline"></a>

### 4.3 Module references and loader transaction

- An unload request releases one client reference. With more than one reference, the baseline decrements it and succeeds even if an instance is live; this is **not** final `dlclose`.
- On the final reference, live instances or create reservations reject unloading without consuming that reference. With neither present, the runtime enters Unloading and attempts `dlclose`; failed close leaves the runtime faulted, not falsely usable/unloaded. Do not invent retryable success semantics.
- Take a create reservation under the runtime mutex, invoke create outside it, and atomically convert the reservation to a live instance on success. On failed partial create, destroy the partial instance before canceling its reservation. Preserve protection through destroy completion.
- Backend callbacks and `dlopen`/`dlclose` execute outside the runtime mutex. Reserve Loading/Unloading state under lock; commit/rollback and wake predicate waiters under the state protocol. Constructor binding injection re-enters the runtime. A load/unload call from the thread performing Loading or Unloading fails with `INVALID_STATE` instead of waiting on itself; other threads continue waiting for the transition. This also applies to destructors run during rejected-load cleanup.
- Preserve the actual client/live-instance/create-reservation counters. No new callback-token counter is a C11 parity requirement. Staging/module strings and callback addresses cannot be used after final close.

### 4.4 Per-instance serialization and shutdown

The caller must serialize calls on the same HAL instance, including wait/acquire/release/stop/close/destroy. A process-wide runtime mutex does not protect per-instance state. Merely dropping a state mutex before executing work does not serialize concurrent RPC, source or finalizer operations.

Before teardown, prevent new acquisition and coordinate completion/cancellation of in-flight calls; resolve frame ownership through the existing release/cleanup paths, then stop/close/destroy according to baseline lifecycle, and release the caller's module reference separately. Preserve destroy's best-effort cleanup behavior on failures; do not invent a new indefinitely blocking destroy or pretend failed release succeeded.

CameraService/session owns the HAL instance and backend module client reference; `camstreamsrc` borrows the instance and performs copy-first acquisition. GStreamerController owns pipeline state, bus and coordinated teardown. Caller serialization includes bounded capture waits and stop coordination. An optional wrapped-memory finalizer cannot call HAL concurrently with acquisition or teardown; it needs a separately approved serialization/lifetime bridge.

Configure reports requested and driver-confirmed active modes separately. A valid active YUYV geometry and nonzero rational frame interval must be confirmed before committing Configured; source caps and nominal duration derive from that active mode, not the request. A missing or ambiguous Video Capture node is not resolved by assuming `/dev/video0`. The implemented logical mapping and generation rules are in the [control contract](../../apps/grpc-control/README.md).

Stop closes source admission, requests flushing, moves the pipeline to NULL, waits for quiescence, retries any pending frame release and unbinds before HAL teardown. If quiescence fails, dependent contexts remain owned. HAL cleanup follows the actual state: a Configured context skips stop; a Started context attempts stop before close. A failed stop must retain its primary error and cannot justify an invalid close; destroy remains best effort after quiescence. A lost or canceled RPC reply does not roll back a committed operation; clients reconcile with GetStatus. See [control](../control-subsystem.md) and [media](../media-subsystem.md) for the implemented transitions.

## 5. Ownership matrix

| Resource | Creator | Owner during use | Release condition |
|---|---|---|---|
|V4L2 device FD | V4L2 backend `open` | One backend instance | Explicit close, after stream/buffer teardown |
|MMAP V4L2 buffer | Backend `REQBUFS/mmap` | Backend/driver queue by state | Only after outstanding user frames resolved |
|Backend instance | HAL calls backend `create` | HAL camera object | Backend `destroy` while module loaded |
|HAL camera instance | CameraService/session calls HAL `create` | CameraService/session; `camstreamsrc` borrows | Quiesce source, stop/close, then destroy |
|Backend module handle | HAL runtime `dlopen` | HAL runtime | Final client release, guarded by no live instances/create reservations; §4.3 |
|Backend module client reference | CameraService/session calls HAL load | CameraService/session | Release after HAL instance destroy |
|HAL public frame token | HAL acquisition mapping | One HAL camera outstanding frame | Successful HAL frame release or verified cleanup |
|Backend internal token | Backend acquisition | Backend + HAL mapping | Backend release after user consumption |
|Copied GstBuffer memory | `camstreamsrc` copy | GStreamer ref holders | GStreamer memory lifetime; HAL token already released before publication |
|Wrapped HAL memory (optional) | Separately approved bridge | HAL owns storage; downstream borrows through lease | Final memory owner notifies serialized HAL release; not an existing retain API |
|GStreamer pipeline and bus | GStreamerController | Active streaming session | Coordinated Stop/teardown after buffer owners resolved |
|Service/gRPC server | Process bootstrap | Long-lived application | Graceful process shutdown |

**Current copy-first contract:** copy into independently owned GstBuffer storage, successfully release the HAL token, then publish. If release fails, retain cleanup ownership and report failure; do not publish a normal success. Copied downstream buffers can outlive HAL teardown because they no longer borrow HAL storage.

**Optional wrap only:** do not destroy backend module/instance or unmap/QBUF storage while a downstream memory owner can still read it or notify HAL release. Current HAL has no camera retain/unref API. A future application-owned lease is a proposed integration mechanism, not an implicit ABI addition. Current copy-first timeline: [media subsystem](../media-subsystem.md#frame-copy-timestamps-and-failures).


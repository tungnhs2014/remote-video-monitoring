# System Architecture & Contract Baseline — Remote Video Monitoring

**Title:** Design and Implementation of a Remote Video Monitoring System

**Platform:** Shared userspace on BeagleBone Black and Raspberry Pi 3 Model B+.

**Authority:** §§2–5 define protected capture, ABI, ownership, token and lifecycle contracts. CameraService/session owns the HAL instance and backend module client reference; MediaController owns pipeline state, bus and coordinated teardown; `camstreamsrc` borrows HAL access. The [architecture guide](../architecture.md) explains the system; [verification](../verification.md) records evidence. Historical decisions remain in Git history and private local evidence.

## 1. Scope

The current contract covers one camera session and one active stream per board. It protects public interfaces and resource lifetimes; [control](../control-subsystem.md) defines logical discovery and RPC behavior. Recording, PTZ, cloud service and Internet-facing security are outside the implemented scope.

## 2. One production acquisition path

Production has one capture owner: CameraService owns the HAL session, and `camstreamsrc` borrows it. Diagnostic `v4l2src` must not capture the same camera concurrently. The simulated backend replaces V4L2 in tests. Continuous video stays on RTP/UDP. When enabled, CaptureSnapshot returns one bounded JPEG derived from a copied frame in that same HAL session.

## 3. Responsibility & dependency boundaries

| Module | Owns | Must not own/depend on |
|---|---|---|
|Kernel/uvcvideo | USB/device/V4L2 kernel plumbing | Application RPC policy |
|V4L2 backend C11 | `device_fd`, ioctl, format/buffer/stream lifecycle, backend error | GStreamer/gRPC |
|Simulated backend C11 | Fake frame descriptors/payloads, deterministic test lifecycle | Physical camera |
|HAL C11 | C ABI, backend binding/loading, owned opaque camera instances, public token mapping, module lifetime | GStreamer types/symbols, gRPC/C++ STL |
|`camstreamsrc` C/GObject | Borrowed HAL access, caps, copy-first GstBuffer/metadata/frame release bridge | HAL instance/module reference; direct device open/ioctl |
|MediaController C++17 | GStreamer pipeline state, bus, directly composed Streaming and Capture, coordinated teardown | Direct backend fd/queue; HAL instance/module reference |
|CameraService C++17 | HAL instance and backend module client reference, authoritative session state, orchestration, RPC policy | Per-frame V4L2 mechanics |
|gRPC adapter | Validate requests, check cancellation and map statuses; gRPC/client enforce deadlines; **no authentication or TLS is implemented** | Own camera instance independently |
|Receiver | Decode/display video on laptop | Direct HAL/BBB device access |

Dependency arrow should generally point downward: gRPC adapter → service → MediaController → camstreamsrc → HAL → backend → kernel. HAL must build/test without GStreamer and RPC. Backend must be usable/testable without service. Avoid cyclic libraries and hidden singleton side channels.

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

CameraService/session owns the HAL instance and backend module client reference; `camstreamsrc` borrows the instance and performs copy-first acquisition. MediaController owns pipeline state, bus and coordinated teardown. Caller serialization includes bounded capture waits and stop coordination. An optional wrapped-memory finalizer cannot call HAL concurrently with acquisition or teardown; it needs a separately approved serialization/lifetime bridge.

Configure reports requested and driver-confirmed active modes separately. A valid active YUYV geometry and nonzero rational frame interval must be confirmed before committing Configured; source caps and nominal duration derive from that active mode, not the request. A missing or ambiguous Video Capture node is not resolved by assuming `/dev/video0`. The implemented logical mapping and generation rules are in the [control contract](../control-subsystem.md).

Normal Stop follows this order:

1. MediaController polls the bus and closes Capture admission when the Capture branch exists. It requests source stop/flushing.
2. The controller transitions the pipeline to NULL and confirms quiescence. It polls for any queued bus error.
3. If bound, it retries any pending HAL frame release and unbinds `camstreamsrc` only after ownership is resolved.
4. It detaches the appsink callback and Capture probe, releases both tee request pads where present, and removes the RTP encoder probe if installed. It detaches the bus sync handler and releases its bus, graph and plugin references. The Local handoff connection follows its fakesink element.
5. CameraService performs state-valid HAL cleanup. A Configured camera skips HAL Stop. A Started camera attempts Stop before Close and skips Close if still started. Service calls best-effort HAL Destroy after graph quiescence, then releases its separate module client reference.

If the controller cannot reach NULL/quiescence, retry pending release or unbind, normal Stop reports failure and retains the dependent graph and HAL context in Faulted. A later Stop can retry cleanup. Once controller teardown completes, Service can reach Idle and still report a cleanup error. The exact precedence between initiating and cleanup diagnostics remains open in [verification](../verification.md#open-risks-and-release-decisions).

Terminal Service/Controller destruction attempts Stop. If it cannot safely resolve an active graph, it aborts rather than letting callbacks outlive their HAL owner. Final HAL Destroy after quiescence follows §4.2 and attempts cleanup even if some release attempts fail. A lost or canceled RPC reply does not roll back a committed operation. Clients reconcile with GetStatus. See [control](../control-subsystem.md) and [media](../media-subsystem.md) for the implemented transitions.

## 5. Ownership matrix

| Resource | Creator | Owner during use | Release condition |
|---|---|---|---|
|V4L2 device FD | V4L2 backend `open` | One backend instance | Explicit close, after stream/buffer teardown |
|MMAP V4L2 buffer | Backend `REQBUFS/mmap` | Backend/driver queue by state | Resolve outstanding user frames for normal Stop/Close. Final destroy attempts cleanup as described in §4.4. |
|Backend instance | HAL calls backend `create` | HAL camera object | Backend `destroy` while module loaded |
|HAL camera instance | CameraService/session calls HAL `create` | CameraService/session; `camstreamsrc` borrows | Quiesce source, stop/close, then destroy |
|Backend module handle | HAL runtime `dlopen` | HAL runtime | Final client release, guarded by no live instances/create reservations; §4.3 |
|Backend module client reference | CameraService/session calls HAL load | CameraService/session | Release after HAL instance destroy |
|HAL public frame token | HAL acquisition mapping | One HAL camera outstanding frame | Successful HAL frame release or verified cleanup |
|Backend internal token | Backend acquisition | Backend + HAL mapping | Backend release after user consumption |
|Copied GstBuffer memory | `camstreamsrc` copy | GStreamer ref holders | GStreamer memory lifetime; HAL token already released before publication |
|Snapshot JPEG bytes | Capture result | Service/RPC caller after copy | Independent of sample, pipeline and HAL lifetime |
|Wrapped HAL memory (optional) | Separately approved bridge | HAL owns storage; downstream borrows through lease | Final memory owner notifies serialized HAL release; not an existing retain API |
|GStreamer pipeline and bus | MediaController | Active streaming session | Coordinated teardown after pending HAL ownership is resolved |
|Service/gRPC server | Process bootstrap | Long-lived application | Graceful process shutdown |

**Current copy-first contract:** copy into independently owned GstBuffer storage, successfully release the HAL token, then publish. If release fails, retain cleanup ownership and report failure; do not publish a normal success. Copied downstream buffers can outlive HAL teardown because they no longer borrow HAL storage.

**Optional wrap only:** do not destroy backend module/instance or unmap/QBUF storage while a downstream memory owner can still read it or notify HAL release. Current HAL has no camera retain/unref API. A future application-owned lease is a proposed integration mechanism, not an implicit ABI addition. Current copy-first timeline: [media subsystem](../media-subsystem.md#frame-copy-timestamps-and-failures).


# Remote Video Monitoring

## Overview

Remote Video Monitoring (RVM) runs one USB camera session on a BeagleBone Black or Raspberry Pi 3 Model B+ in a trusted lab. An Ubuntu operator controls the board over gRPC and receives JPEG video carried by RTP/UDP. The boards use the same C11/C++17 userspace source with separate Buildroot firmware configurations.

## Features

- One Camera HAL capture owner, with a V4L2 production backend and a simulated test backend.
- CameraService owns the camera session; GStreamer `camstreamsrc` copies frames before release, and Stop coordinates resource cleanup.
- Local `fakesink` and network RTP/JPEG streaming, with optional network downscaling.
- gRPC discovery, configuration, stream control and status with process-local generation checks. Optional Capture returns one original-size JPEG from the running session.
- Host regression tests and board-specific firmware inputs.

The server defaults to loopback-only plaintext gRPC and local media. Remote plaintext operation is an explicit trusted-lab choice; authentication and TLS are not implemented.

## System context

```mermaid
flowchart TB
    C["Ubuntu gRPC client"] <-->|"TCP"| S["Board gRPC server / CameraService"]
    K["USB camera / Linux UVC"] --> H["V4L2 backend / HAL"]
    S -->|"owns HAL session"| H
    S -->|"lifecycle calls"| M["MediaController"]
    M -->|"owns"| G
    H -->|"borrowed frame"| P
    subgraph G["GStreamer pipeline"]
        P["camstreamsrc"] --> U["Network output ending at udpsink"]
    end
    U -->|"RTP/JPEG over UDP"| R["Ubuntu receiver"]
```

CameraService owns the HAL camera and backend module client reference. `camstreamsrc` borrows the camera, copies valid frame rows into a GStreamer-owned buffer and publishes only after successful HAL token release. The diagram shows the network output. See the [architecture guide](docs/architecture.md) and [snapshot commands](docs/getting-started.md#scale-video-and-save-a-snapshot).

## Platforms

| Platform | Build input | Application source |
|---|---|---|
| BeagleBone Black | [BBB defconfig](br2-external/configs/rvm_bbb_defconfig) | Shared |
| Raspberry Pi 3 Model B+ (ARM32) | [Pi defconfig](br2-external/configs/rvm_rpi3bplus_defconfig) | Shared |
| Ubuntu development host | [CMake](CMakeLists.txt) | Host tests and diagnostic client |

The standard Linux `uvcvideo` driver handles a Logitech C270; RVM adds no custom kernel camera driver. Board firmware output and runtime acceptance are distinct. See [verification](docs/verification.md) for revision-specific results and open gates.

## Quick Start

On Ubuntu with the [listed host dependencies](docs/getting-started.md#prepare-ubuntu-and-source-inputs), from a clean RVM checkout:

```sh
cmake -S . -B .local-artifacts/host -DCAMSTREAM_ENABLE_GRPC=ON -DBUILD_TESTING=ON &&
  cmake --build .local-artifacts/host --parallel &&
  (cd .local-artifacts/host && ctest --output-on-failure)
```

These commands are for the owner to run. A host PASS does not establish board capture or decoded Ubuntu playback. For firmware, verified image geometry, private network setup and two control cycles, follow [getting started](docs/getting-started.md).

## Repository Structure

| Path | Purpose |
|---|---|
| [`libs/`](libs/) | Camera HAL, Common Logger and Media Subsystem |
| [`backends/`](backends/) | V4L2 and simulated camera backends |
| [`plugins/camstreamsrc/`](plugins/camstreamsrc/) | GStreamer source plugin |
| [`apps/`](apps/) | CameraService and gRPC server/client |
| [`br2-external/`](br2-external/) | Shared package and board BSP inputs |
| [`tests/`](tests/) | Host regressions and diagnostic receivers |

## Documentation

Read [architecture](docs/architecture.md) → [camera](docs/camera-subsystem.md) → [media](docs/media-subsystem.md) → [control](docs/control-subsystem.md) → [platform integration](docs/platform-integration.md). Use [getting started](docs/getting-started.md) for procedures, [troubleshooting](docs/troubleshooting.md) for diagnosis and [verification](docs/verification.md) for evidence boundaries. The [protected HAL/SPI contracts](docs/architecture/system-contracts.md), [engineering conventions](docs/engineering/project-conventions.md) and [gRPC control contract](docs/control-subsystem.md#wire-compatibility-and-operational-limits) are normative references.

## Verification

Host and ARM build evidence exists, but current-revision BBB and Pi runtime acceptance remains deferred. Historical BBB video playback is documented separately from current firmware claims. The gRPC sanitizer issue, Pi Wi-Fi target verification after its source correction and BBB image geometry preflight remain open in [verification](docs/verification.md). Requested, driver-confirmed active and decoded receiver frame rates must be recorded separately.

## License

The owner has authorized publication of this source repository as an engineering portfolio. No `LICENSE` file has been selected, so publication does not itself grant reuse rights. Firmware redistribution and third-party notice decisions remain separate. The Buildroot package uses the local working tree and declares `REDISTRIBUTE=NO`; this is not an immutable firmware release.

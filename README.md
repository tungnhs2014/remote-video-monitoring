# Remote Video Monitoring

## Overview

Remote Video Monitoring (RVM) runs one USB camera session on a BeagleBone Black or Raspberry Pi 3 Model B+ in a trusted lab. An Ubuntu operator controls the board over gRPC and receives JPEG video carried by RTP/UDP. The boards use the same C11/C++17 userspace source with separate Buildroot firmware configurations.

## Features

- One Camera HAL capture owner, with a V4L2 production backend and a simulated test backend.
- CameraService owns the camera session; GStreamer `camstreamsrc` copies frames before release, and Stop coordinates resource cleanup.
- Local `fakesink` and network `queue ! jpegenc ! rtpjpegpay ! udpsink` modes.
- gRPC discovery, capabilities, Configure, Start, Stop and Status with process-local generation checks.
- Host regression tests and board-specific firmware inputs.

The server defaults to loopback-only plaintext gRPC and local media. Remote plaintext operation is an explicit trusted-lab choice; authentication and TLS are not implemented.

## System context

```mermaid
flowchart LR
    C["Ubuntu gRPC client"] <-->|"TCP: control RPCs"| S["Board gRPC server / CameraService"]
    U["UVC camera"] -->|"USB frames"| K["Board Linux uvcvideo / V4L2"]
    K -->|"capture data"| M["Board HAL → camstreamsrc → GStreamer sender"]
    S -->|"configure / start / stop"| M
    M -->|"UDP: RTP/JPEG media in network mode"| R["Ubuntu video receiver"]
```

CameraService owns the HAL instance and backend module client reference; the source borrows it. `camstreamsrc` copies valid frame rows into a GStreamer-owned buffer, then releases the HAL token before publishing. GStreamerController owns pipeline state and its bus. The [architecture guide](docs/architecture.md) follows a frame and a control request through these boundaries. No video bytes travel in gRPC.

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
  ctest --test-dir .local-artifacts/host --output-on-failure
```

These commands are for the owner to run. A host PASS does not establish board capture or decoded Ubuntu playback. For firmware, verified image geometry, private network setup and two control cycles, follow [getting started](docs/getting-started.md).

## Repository Structure

| Path | Purpose |
|---|---|
| [`libs/`](libs/) | Camera HAL, Common Logger and GStreamer controller |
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

# Platform integration

RVM shares one userspace camera, media and control implementation across BeagleBone Black (BBB) and Raspberry Pi 3 Model B+ (ARM32). Each board still needs its own board support package (BSP): CPU/toolchain selection, kernel and Device Tree inputs, boot chain, root filesystem overlay and image layout. Selecting the **board** is a Buildroot configuration choice; selecting V4L2 versus the simulated **camera backend** is an application/test choice.

## Buildroot model

Buildroot cross-compiles against a target sysroot containing ARM headers and libraries. An Ubuntu executable cannot be copied into the firmware, and an ARM executable built against the wrong sysroot can fail despite having the correct instruction set. The repository's [BR2_EXTERNAL tree](../br2-external/) adds one [shared RVM package](../br2-external/package/remote-video-monitoring/remote-video-monitoring.mk) and two defconfigs. The package enables gRPC, Protocol Buffers and GStreamer dependencies, builds the local RVM sources with tests off, and installs only the CMake `Runtime` component. Its SysV init script and default config are installed separately.

```mermaid
flowchart TB
    S["Shared RVM C11/C++17 source and Buildroot package"] --> B["BBB defconfig + kernel fragments + overlay"]
    S --> P["Pi 3 B+ defconfig + kernel fragments + overlay"]
    B --> X1["BBB host tools + staging sysroot"] --> Y1["build packages + target rootfs"] --> I1["BBB images/sdcard.img"]
    P --> X2["Pi host tools + staging sysroot"] --> Y2["build packages + target rootfs"] --> I2["Pi images/sdcard.img"]
```

| Input | BBB | Raspberry Pi 3 Model B+ |
|---|---|---|
| Defconfig | [`rvm_bbb_defconfig`](../br2-external/configs/rvm_bbb_defconfig) | [`rvm_rpi3bplus_defconfig`](../br2-external/configs/rvm_rpi3bplus_defconfig) |
| Kernel | OMAP/AM335x config, UVC/Wi-Fi fragments | Raspberry Pi kernel tarball/config, UVC/Wi-Fi fragments |
| Boot/image | U-Boot and BeagleBoard genimage configuration | Raspberry Pi firmware and upstream Pi post-image script |
| Rootfs overlay | BBB Wi-Fi init/example | Pi Wi-Fi init/example |
| Shared package | Same `remote-video-monitoring.mk`, HAL/backend/plugin/server | Same package, no application fork |

The kernel provides USB and `uvcvideo`; the C11 V4L2 backend remains userspace and does not change for the Pi. Device Tree and firmware inputs configure board hardware, not the HAL ABI. Neither image is interchangeable with the other board, even though both use ARM32 application source. The [Buildroot manual](https://buildroot.org/downloads/manual/manual.html) describes BR2_EXTERNAL, out-of-tree outputs and package mechanics.

Board, backend and device are three independent choices:

| Switch | Where it is selected | Effect |
|---|---|---|
| Board | `rvm_bbb_defconfig` or `rvm_rpi3bplus_defconfig`, each with its own Buildroot output | Selects toolchain, kernel, boot inputs, Device Tree, overlay and image layout |
| Backend | Server `--backend` module path; the shipped [init script](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring) selects V4L2 | Selects one userspace HAL backend; host tests can select the simulated module |
| V4L2 device | Server `--source` / init `RVM_SOURCE`, verified on the booted board | Selects the Video Capture node opened by the V4L2 backend; it does not change board firmware or HAL ABI |

The simulated backend takes a simulated source identifier in tests; it does not open a V4L2 node. Switching a physical device requires stopping the current camera session and starting the server with the verified source path. Build-time board selection does not choose that runtime device.

For the [illustrative C270 session](architecture.md#purpose-and-example), the board defconfig determines which kernel, boot files and root filesystem run; the server still selects the same V4L2 userspace backend. Board selection does not decide whether the camera can sustain the requested 30 FPS. That requires driver-confirmed active settings and receiver-side measurement on the selected board.

## Runtime installation and boot

The package installs `/usr/bin/camstream-grpc-server`, `/usr/lib/libcamstream-camera-hal.so`, `/usr/lib/camstream/backends/libcamstream-camera-backend-v4l2.so` and `/usr/lib/gstreamer-1.0/libgstcamstreamsrc.so` through the CMake Runtime component. Its post-install hook creates `/usr/lib/libgstcamstreamsrc.so` with the relative target `gstreamer-1.0/libgstcamstreamsrc.so` for direct server loading. It installs [`/etc/default/remote-video-monitoring`](../br2-external/package/remote-video-monitoring/remote-video-monitoring.conf) and [`S90remote-video-monitoring`](../br2-external/package/remote-video-monitoring/S90remote-video-monitoring). The simulated backend, host client, tests and development headers are outside the Runtime install.

The target SDK supplies `gstreamer-app-1.0` headers and the `libgstapp-1.0` link library.
Media links that API when building Capture. The package also selects the Base `app` plugin
(`libgstapp.so`, which registers `appsink`) and `videoconvertscale` (which registers `videoscale`)
for both boards. The Good JPEG, RTP and UDP plugins provide `jpegenc`, `rtpjpegpay` and `udpsink`.
Verify installed plugin files and the RVM alias in the final root filesystem. Then use
`gst-inspect-1.0` on the booted board to confirm that the required factories load. A saved
configuration and a successful SDK link establish build inputs only.

The service config defaults to source `/dev/video0`, loopback gRPC and local `fakesink`. This source is a placeholder mapping that must be checked against the booted board's Video Capture node. The init script passes backend, plugin, source and listener paths explicitly. Wi-Fi startup order does not guarantee DHCP, camera presence or receiver readiness; verify them after boot.

Both overlays include only an example Wi-Fi file. The Pi post-build script removes one exact upstream open-network `wpa_supplicant.conf` by hash and refuses unexpected content; the Pi Wi-Fi init script skips startup without locally provisioned credentials. The BBB has its own Wi-Fi init behavior. Provision `/etc/wpa_supplicant.conf` privately on the booted board or through an owner-controlled offline image workflow; do not commit credentials or paste them into logs. Pi Wi-Fi cleanup has a source correction and host fixture evidence; target runtime verification remains pending in [verification](verification.md#open-risks-and-release-decisions).

## Provenance and new boards

The known Buildroot source input is tag `2026.02.3`, commit `679b9ead7620bbf193620d1ebf56f53c1764d37a`. [Getting started](getting-started.md#prepare-ubuntu-and-source-inputs) checks the checkout. The `SITE_METHOD=local` build copies a filtered subset of the current working tree, including uncommitted application edits. The package excludes tests, documentation, BSP metadata and named private or generated directories from the application copy. Buildroot consumes the BSP separately through `BR2_EXTERNAL`. Keep BBB and Pi outputs separate and record the RVM revision, dirty state, Buildroot revision, effective `.config`, toolchain and image hash together. A package-only rebuild may update `target/` without regenerating `images/sdcard.img`.

Within each independent output directory, `host/` contains build tools and the cross compiler; `staging/` (typically a link to the target sysroot under `host/`) supplies ARM headers and libraries to package builds; `build/` holds package work directories; `target/` is the assembled target filesystem before final image creation; `images/` contains boot, filesystem and complete card images. The bootable `images/sdcard.img` is produced later from selected boot and root filesystem inputs. A populated or newly updated `target/` does not prove that the final image was regenerated or that either board booted it; inspect image hash and booted root identity separately.

To add a board, start with an upstream Buildroot board configuration and verify bootloader, kernel/UVC, networking, target gRPC/GStreamer dependencies and runtime installation. Add a separate defconfig/overlay only for actual board differences; preserve the shared RVM package and public HAL. Do not add platform macros or another userspace capture path without evidence that the existing Linux interface fails. Build success, image integrity and real hardware behavior are separate gates in [verification](verification.md).

# Getting started

This is the first-run procedure for an Ubuntu development host and either a BeagleBone Black (BBB) or Raspberry Pi 3 Model B+ (Pi). Every command block names its execution location. Hardware, microSD and network actions are owner-only. Use an isolated, trusted lab: gRPC is plaintext and media is unauthenticated UDP.

The [architecture guide](architecture.md#purpose-and-example) follows an **illustrative, unverified** 30 FPS C270 request. The executable example below uses a 15 FPS request from earlier BBB evidence; on either current board, choose a mode actually returned by `capabilities` and measure delivered Ubuntu FPS separately.

## Prepare Ubuntu and source inputs

**Ubuntu.** Have an RVM checkout, a C11/C++17 compiler, CMake 3.16+, `pkg-config`, GLib/GStreamer development libraries, gRPC/Protobuf development libraries and generators, Git, and Buildroot's [required host tools](https://buildroot.org/downloads/manual/manual.html). On Ubuntu 22.04, the previously reviewed package set was:

Run the Ubuntu command blocks in Bash, including the interactive `read -p` blocks. Reassign `RVM_WORKSPACE`, `RVM_ROOT`, `BR_SRC`, `BR_OUT` and `BOARD` to the recorded values when opening a new shell.

```sh
sudo apt update && sudo apt install build-essential binutils diffutils findutils gawk sed cmake pkg-config git ca-certificates \
  libglib2.0-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  libgrpc++-dev libprotobuf-dev protobuf-compiler protobuf-compiler-grpc \
  gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad \
  bc bzip2 cpio dosfstools e2fsprogs fdisk file gzip iproute2 patch perl rsync tar unzip util-linux wget xz-utils python3
```

Package names may vary on another Ubuntu release. Check that host headers and libraries match before configuring CMake. Buildroot uses its own target sysroot; host packages do not replace missing ARM dependencies.

```sh
RVM_WORKSPACE="${RVM_WORKSPACE:-$HOME/rvm-workspace}"
RVM_ROOT="$RVM_WORKSPACE/remote-video-monitoring"
if [ ! -d "$RVM_ROOT/.git" ]; then
  if [ -e "$RVM_ROOT" ] || [ -L "$RVM_ROOT" ]; then
    echo 'Existing path is not an RVM Git checkout; stop' >&2
    exit 1
  fi
  mkdir -p "$(dirname "$RVM_ROOT")" || exit 1
  git clone https://github.com/tungnhs2014/remote-video-monitoring.git "$RVM_ROOT" || exit 1
fi
test -f "$RVM_ROOT/CMakeLists.txt" || exit 1
git -C "$RVM_ROOT" rev-parse HEAD || exit 1
RVM_STATUS="$(git -C "$RVM_ROOT" status --porcelain)" || exit 1
printf '%s\n' "$RVM_STATUS"
test -z "$RVM_STATUS" || {
  echo 'RVM source has local changes; record and resolve before a reproducible build' >&2
  exit 1
}
pkg-config --modversion gstreamer-1.0 gstreamer-base-1.0 gstreamer-app-1.0 glib-2.0 grpc++ protobuf || exit 1
protoc --version || exit 1
command -v grpc_cpp_plugin || exit 1
```

If the target directory already exists but is not an RVM Git checkout, stop and inspect it rather than cloning over it. Buildroot's local-source package copies a [filtered subset](platform-integration.md#provenance-and-new-boards) of the working tree, including uncommitted application changes.

The known Buildroot input is tag `2026.02.3` at commit `679b9ead7620bbf193620d1ebf56f53c1764d37a`. Fetch it separately and verify identity before using either board defconfig:

```sh
BR_SRC="$RVM_WORKSPACE/buildroot-2026.02.3"
mkdir -p "$(dirname "$BR_SRC")" || exit 1
if [ ! -d "$BR_SRC/.git" ]; then
  if [ -e "$BR_SRC" ] || [ -L "$BR_SRC" ]; then
    echo 'Existing Buildroot path is not a Git checkout; stop' >&2
    exit 1
  fi
  git clone --branch 2026.02.3 https://gitlab.com/buildroot.org/buildroot.git "$BR_SRC" || exit 1
fi
test "$(git -C "$BR_SRC" rev-parse HEAD)" = 679b9ead7620bbf193620d1ebf56f53c1764d37a || exit 1
BR_STATUS="$(git -C "$BR_SRC" status --porcelain)" || exit 1
test -z "$BR_STATUS" || exit 1
```

If the Buildroot directory already exists, verify it instead of cloning. Stop on a tag/commit mismatch; a new Buildroot version is a separate compatibility decision. Record available disk space and downloads for a first build.

## Build and test the Ubuntu host

**Ubuntu, from `RVM_ROOT`.** These commands create only local build output. `CAMSTREAM_ENABLE_GRPC=ON` is required for the client/server; `BUILD_TESTING=ON` enables the test receiver and CTest registrations.

```sh
cd "$RVM_ROOT" || exit 1
cmake -S . -B .local-artifacts/host -DCAMSTREAM_ENABLE_GRPC=ON -DBUILD_TESTING=ON || exit 1
cmake --build .local-artifacts/host --parallel || exit 1
(cd .local-artifacts/host && ctest --output-on-failure) || exit 1
test -x .local-artifacts/host/apps/grpc-control/camstream-grpc-client || exit 1
GST_PLUGIN_PATH="$RVM_ROOT/.local-artifacts/host/plugins/camstreamsrc" gst-inspect-1.0 camstreamsrc || exit 1
```

Host tests exercise simulated and fake-I/O paths according to available dependencies. They do not prove ARM compilation or a physical camera result. See [verification](verification.md) for test groups, sanitizer limitations and evidence recording.

## Build separate board firmware

**Ubuntu.** Choose **one** board for a command run. Use distinct empty output directories and record both paths. The `BR2_EXTERNAL` tree is shared; the defconfigs select different kernels, boot inputs and root filesystem overlays. The Raspberry Pi configuration is ARM32 despite its Cortex-A53 CPU.

```sh
cd "$RVM_ROOT" || exit 1
BOARD=bbb                         # Set to bbb or rpi3bplus before continuing.
case "$BOARD" in
  bbb) EXPECTED_HOSTNAME=rvm-bbb ;;
  rpi3bplus) EXPECTED_HOSTNAME=rvm-rpi3bplus ;;
  *) echo 'Unsupported BOARD' >&2; exit 1 ;;
esac
BR_OUT="$RVM_ROOT/.local-artifacts/buildroot-$BOARD-$(date +%Y%m%d-%H%M%S)"
if [ -e "$BR_OUT" ] || [ -L "$BR_OUT" ]; then
  echo 'Choose a new empty Buildroot output path' >&2
  exit 1
fi
make -C "$BR_SRC" O="$BR_OUT" BR2_EXTERNAL="$RVM_ROOT/br2-external" \
  BR2_DEFCONFIG="$RVM_ROOT/br2-external/configs/rvm_${BOARD}_defconfig" defconfig || exit 1
grep -Fx "BR2_TARGET_GENERIC_HOSTNAME=\"$EXPECTED_HOSTNAME\"" "$BR_OUT/.config" || exit 1
for SYMBOL in BR2_PACKAGE_REMOTE_VIDEO_MONITORING BR2_PACKAGE_GRPC BR2_PACKAGE_PROTOBUF \
  BR2_PACKAGE_GSTREAMER1 BR2_PACKAGE_GST1_PLUGINS_BASE BR2_PACKAGE_GST1_PLUGINS_BASE_PLUGIN_APP \
  BR2_PACKAGE_GST1_PLUGINS_BASE_PLUGIN_VIDEOCONVERTSCALE BR2_PACKAGE_GST1_PLUGINS_GOOD \
  BR2_PACKAGE_GST1_PLUGINS_GOOD_JPEG BR2_PACKAGE_GST1_PLUGINS_GOOD_PLUGIN_RTP \
  BR2_PACKAGE_GST1_PLUGINS_GOOD_PLUGIN_UDP; do
  grep -Fx "$SYMBOL=y" "$BR_OUT/.config" || {
    printf 'Required setting missing: %s=y\n' "$SYMBOL" >&2
    exit 1
  }
done
make -C "$BR_SRC" O="$BR_OUT" BR2_EXTERNAL="$RVM_ROOT/br2-external" -j4 || exit 1
test -s "$BR_OUT/images/sdcard.img" || exit 1
sha256sum "$BR_OUT/images/sdcard.img" || exit 1
printf 'Board=%s\nOutput=%s\n' "$BOARD" "$BR_OUT"
```

The owner must confirm the BBB upstream genimage selection in the effective configuration before flashing. For either board, inspect the complete image, not only `target/`: a package-only rebuild does not regenerate `sdcard.img`. Verify the target executable and plugin, ARM ELF attributes, linked libraries and runtime-only installation:

```sh
if [ "$BOARD" = bbb ]; then
  grep -E '^BR2_ROOTFS_POST_(IMAGE_SCRIPT|SCRIPT_ARGS)=' "$BR_OUT/.config" || exit 1
  test -f "$BR_SRC/board/beagleboard/beaglebone/genimage.cfg" || exit 1
  grep -n 'image sdcard.img' "$BR_SRC/board/beagleboard/beaglebone/genimage.cfg" || exit 1
fi
```

Review the selected config values and stop if the expected genimage input is not the one Buildroot used.

```sh
test -x "$BR_OUT/target/usr/bin/camstream-grpc-server" || exit 1
test -s "$BR_OUT/target/usr/lib/libcamstream-camera-hal.so" || exit 1
test -f "$BR_OUT/target/usr/lib/camstream/backends/libcamstream-camera-backend-v4l2.so" || exit 1
test -f "$BR_OUT/target/usr/lib/gstreamer-1.0/libgstcamstreamsrc.so" || exit 1
test "$(readlink "$BR_OUT/target/usr/lib/libgstcamstreamsrc.so")" = gstreamer-1.0/libgstcamstreamsrc.so || exit 1
file "$BR_OUT/target/usr/bin/camstream-grpc-server" || exit 1
readelf -A "$BR_OUT/target/usr/bin/camstream-grpc-server" || exit 1
readelf -d "$BR_OUT/target/usr/bin/camstream-grpc-server" | grep -E 'NEEDED|RPATH|RUNPATH' || exit 1
ls -lh "$BR_OUT/images/sdcard.img" || exit 1
```

Inspect every `NEEDED` library in the target image and reject host paths in RPATH/RUNPATH. These file checks apply to `target/`. Check the actual image payload below and verify the installed alias and factories after boot. Preserve the RVM Git status, Buildroot commit, `.config`, toolchain identity and image hash as one evidence set.

## Flash and verify the selected board

**Ubuntu, owner-only destructive operation.** Use the exact `BR_OUT` recorded above. Run the image preflight and final write in the **same shell**, retaining `IMAGE`, `IMAGE_SHA` and `SD_DEVICE`; if the shell changes, repeat the entire preflight. Back up the microSD card. Compare `lsblk` before and after insertion; confirm its model, size and **whole-disk** path. Check that neither root, boot nor active swap is on that disk or any parent. Never copy an example block-device name into `dd`.

```sh
ls -lh "$BR_OUT/images/sdcard.img" || exit 1
sha256sum "$BR_OUT/images/sdcard.img" || exit 1
lsblk -o NAME,PATH,SIZE,TYPE,TRAN,MODEL,MOUNTPOINTS || exit 1
findmnt -no SOURCE / || exit 1
findmnt -no SOURCE /boot
findmnt -no SOURCE /boot/efi
swapon --show=NAME
read -r -p 'Confirmed whole microSD disk (absolute /dev/... path): ' SD_DEVICE || exit 1
if [ ! -b "$SD_DEVICE" ] || [ "$(lsblk -dn -o TYPE "$SD_DEVICE")" != disk ]; then
  echo 'Selected device is not a whole disk; stop' >&2
  exit 1
fi
lsblk -o NAME,PATH,SIZE,TYPE,TRAN,MODEL,MOUNTPOINTS "$SD_DEVICE" || exit 1
```

**Ubuntu, read-only image preflight.** The current Pi corrected image has a final partition ending at byte 570,425,856 and a matching image length. The available BBB R5-F3 image has a final partition ending at byte 553,648,640 but is only 285,213,184 bytes long; **do not flash that BBB artifact**. Confirm the effective BBB genimage input, regenerate a complete image and repeat this check. The script reads the selected image's partition table, checks card capacity, then compares the actual boot/rootfs partition bytes with their standalone filesystem images. A successful filesystem check on `boot.vfat` or `rootfs.ext2` alone does not prove those bytes are present in `sdcard.img`:

```sh
IMAGE="$BR_OUT/images/sdcard.img"
test -s "$IMAGE" || exit 1
IMAGE_SHA="$(sha256sum "$IMAGE")" || exit 1
BOOTFS="$BR_OUT/images/boot.vfat"
case "${BOARD:-}" in
  bbb) ROOTFS="$BR_OUT/images/rootfs.ext4" ;;
  rpi3bplus) ROOTFS="$BR_OUT/images/rootfs.ext2" ;;
  *) echo 'Select the board matching this image; stop' >&2; exit 1 ;;
esac
test -s "$BOOTFS" && test -s "$ROOTFS" || exit 1
ROOTFS_SHA="$(sha256sum "$ROOTFS")" || exit 1
sfdisk -d "$IMAGE" || exit 1
python3 - "$IMAGE" "$SD_DEVICE" "$BOOTFS" "$ROOTFS" <<'PY'
import json
import os
import subprocess
import sys

image, disk, bootfs, rootfs = sys.argv[1:]
table = json.loads(subprocess.check_output(["sfdisk", "-J", image], text=True))["partitiontable"]
sector_bytes = table["sectorsize"]
partitions = table["partitions"]
if len(partitions) != 2 or sector_bytes <= 0:
    raise SystemExit("Expected boot and rootfs partition geometry; stop")
if [int(part["type"], 16) for part in partitions] != [0x0C, 0x83]:
    raise SystemExit("Unexpected boot/rootfs partition types; stop")
final_end = max((part["start"] + part["size"]) * sector_bytes for part in partitions)
image_bytes = os.stat(image).st_size
disk_bytes = int(subprocess.check_output(["sudo", "blockdev", "--getsize64", disk], text=True))
print(f"final partition end={final_end}, image={image_bytes}, card={disk_bytes} bytes")
if image_bytes < final_end or disk_bytes < max(final_end, image_bytes):
    raise SystemExit("Truncated image or insufficient card capacity; stop")
with open(image, "rb") as card:
    for part, source in zip(partitions, (bootfs, rootfs)):
        offset = part["start"] * sector_bytes
        length = part["size"] * sector_bytes
        source_bytes = os.stat(source).st_size
        if source_bytes > length:
            raise SystemExit(f"{source}: filesystem image exceeds partition; stop")
        card.seek(offset)
        with open(source, "rb") as filesystem:
            remaining = source_bytes
            while remaining:
                block = filesystem.read(min(1024 * 1024, remaining))
                if not block or card.read(len(block)) != block:
                    raise SystemExit(f"{source}: final-image partition payload differs; stop")
                remaining -= len(block)
        remaining = length - source_bytes
        while remaining:
            block = card.read(min(1024 * 1024, remaining))
            if not block or any(block):
                raise SystemExit(f"{source}: unexpected nonzero partition padding; stop")
            remaining -= len(block)
        print(f"matched {source}: offset={offset}, partition={length}, payload={source_bytes} bytes")
PY
test "$?" -eq 0 || exit 1
fsck.fat -n "$BOOTFS" || exit 1
HOST_E2FSCK="$BR_OUT/host/sbin/e2fsck"
test -x "$HOST_E2FSCK" || {
  echo 'Buildroot host e2fsck missing; verify a compatible checker before continuing' >&2
  exit 1
}
"$HOST_E2FSCK" -V || exit 1
"$HOST_E2FSCK" -fn "$ROOTFS" || exit 1
```

The verified Buildroot outputs provide host `e2fsck` 1.47.3. The older Ubuntu 22.04 `e2fsck` 1.46.5 can reject features in the BBB ext4 image; do not call that compatibility failure proof of corruption or change filesystem features to silence it. Stop if a compatible checker is unavailable or reports an error. These checks are read-only, do not repair an image and do not prove that the board can boot it.

**Ubuntu, selected firmware manifest.** After the byte comparison succeeds, the standalone rootfs is verified as the bytes embedded in this `sdcard.img`. Use the Buildroot host `debugfs` in read-only mode to extract the four production binaries from that rootfs. Store their hashes outside the source tree under the selected image hash; do not substitute hashes from a possibly newer `target/` directory. Use a workspace path without spaces for this `debugfs` command:

```sh
HOST_DEBUGFS="$BR_OUT/host/sbin/debugfs"
test -x "$HOST_DEBUGFS" || exit 1
test -n "${RVM_WORKSPACE:-}" || exit 1
test "$(sha256sum "$IMAGE")" = "$IMAGE_SHA" || exit 1
test "$(sha256sum "$ROOTFS")" = "$ROOTFS_SHA" || exit 1
# Verify plugin files and the loader alias before writing a manifest.
"$HOST_DEBUGFS" -R 'stat /usr/lib/libgstcamstreamsrc.so' "$ROOTFS" |
  grep -F 'Fast link dest: "gstreamer-1.0/libgstcamstreamsrc.so"' || exit 1
for PLUGIN in libgstapp.so libgstvideoconvertscale.so libgstjpeg.so libgstrtp.so libgstudp.so; do
  "$HOST_DEBUGFS" -R "stat /usr/lib/gstreamer-1.0/$PLUGIN" "$ROOTFS" |
    grep -E 'Type:[[:space:]]+regular' || {
      printf 'Missing plugin in image rootfs: %s\n' "$PLUGIN" >&2
      exit 1
    }
done
# Extract and hash the four production binaries.
EXTRACT_DIR="$(mktemp -d)" || exit 1
RUNTIME_MANIFEST="$RVM_WORKSPACE/evidence/${BOARD}-runtime-${IMAGE_SHA%% *}.sha256"
if [ -e "$RUNTIME_MANIFEST" ] || [ -L "$RUNTIME_MANIFEST" ]; then
  echo 'Manifest already exists; verify its image hash before reusing it' >&2
  exit 1
fi
mkdir -p "$(dirname "$RUNTIME_MANIFEST")" || exit 1
for REL in usr/bin/camstream-grpc-server usr/lib/libcamstream-camera-hal.so \
  usr/lib/camstream/backends/libcamstream-camera-backend-v4l2.so \
  usr/lib/gstreamer-1.0/libgstcamstreamsrc.so; do
  mkdir -p "$EXTRACT_DIR/$(dirname "$REL")" || exit 1
  "$HOST_DEBUGFS" -R "dump /$REL $EXTRACT_DIR/$REL" "$ROOTFS" >/dev/null || exit 1
  test -s "$EXTRACT_DIR/$REL" || exit 1
done
test "$(sha256sum "$IMAGE")" = "$IMAGE_SHA" || exit 1
test "$(sha256sum "$ROOTFS")" = "$ROOTFS_SHA" || exit 1
(cd "$EXTRACT_DIR" && sha256sum \
  usr/bin/camstream-grpc-server usr/lib/libcamstream-camera-hal.so \
  usr/lib/camstream/backends/libcamstream-camera-backend-v4l2.so \
  usr/lib/gstreamer-1.0/libgstcamstreamsrc.so) > "$RUNTIME_MANIFEST" || exit 1
(cd "$EXTRACT_DIR" && sha256sum -c "$RUNTIME_MANIFEST") || exit 1
printf 'Selected image manifest: %s\n' "$RUNTIME_MANIFEST"
```

Keep the manifest with the image hash and build record. It covers four regular binaries at
paths relative to `/` on the booted board. The separate read-only `debugfs stat` checks verify
the alias target and plugin files in the selected rootfs. Factory discovery follows after boot.
Extraction creates temporary copies outside the repository. Keep them private or remove them
after preserving the manifest.

`/boot` or `/boot/efi` may have no separate mount; inspect the resulting tree anyway. Stop if identity or ancestry is uncertain. Unmount **each mounted partition on that confirmed disk** using its observed full path, then inspect `lsblk` and swap again. Do not continue while a selected-disk filesystem is mounted or swap is active:

```sh
read -r -p 'Confirmed mounted partition to unmount (absolute /dev/... path): ' PARTITION || exit 1
PART_PATHS="$(lsblk -nr -o PATH "$SD_DEVICE")" || exit 1
if printf '%s\n' "$PART_PATHS" | grep -Fxq -- "$PARTITION"; then
  sudo umount "$PARTITION" || exit 1
else
  echo 'Partition is not under selected disk; stop' >&2
  exit 1
fi
lsblk -o NAME,PATH,SIZE,TYPE,TRAN,MODEL,MOUNTPOINTS "$SD_DEVICE" || exit 1
swapon --show=NAME || exit 1
```

Repeat the unmount block as needed. After a final visual check, the owner may issue the following guarded write. It **erases all data** on the selected disk:

```sh
MOUNTS="$(lsblk -nro MOUNTPOINTS "$SD_DEVICE")" || exit 1
DISK_PATHS="$(lsblk -nr -o PATH "$SD_DEVICE")" || exit 1
test -n "$DISK_PATHS" || exit 1
ACTIVE_SWAP="$(swapon --noheadings --raw --show=NAME)" || exit 1
if [ ! -b "$SD_DEVICE" ] || [ "$(lsblk -dn -o TYPE "$SD_DEVICE")" != disk ] || \
   printf '%s\n' "$MOUNTS" | grep -q '[^[:space:]]'; then
  echo 'Disk identity or mount state failed recheck; stop' >&2
  exit 1
fi
for SWAP in $ACTIVE_SWAP; do
  if printf '%s\n' "$DISK_PATHS" | grep -Fxq -- "$SWAP"; then
    echo 'Active swap is on the selected disk; stop' >&2
    exit 1
  fi
done
test "$(sha256sum "$IMAGE")" = "$IMAGE_SHA" || exit 1
read -r -p "Type ERASE $SD_DEVICE to write the image: " CONFIRM || exit 1
if [ "$CONFIRM" = "ERASE $SD_DEVICE" ]; then
  sudo dd if="$IMAGE" of="$SD_DEVICE" bs=4M status=progress conv=fsync || exit 1
  sync || exit 1
  sudo cmp -n "$(stat -c %s "$IMAGE")" "$IMAGE" "$SD_DEVICE" || {
    echo 'Read-back differs from image; do not boot this card' >&2
    exit 1
  }
  lsblk -o NAME,PATH,SIZE,TYPE,TRAN,MODEL,MOUNTPOINTS "$SD_DEVICE" || exit 1
else
  echo 'Cancelled'
  exit 1
fi
```

**Selected board, local console.** Boot from the prepared card and confirm the running root filesystem and server. For BBB microSD boot, power off, insert the card and follow the [board BOOT-switch procedure](https://docs.beagleboard.org/boards/beaglebone/black/ch05.html#boot-modes); do not run an eMMC flasher. For Pi, insert the card and use the normal Pi 3 B+ power-on procedure. A populated Ubuntu `target/` directory proves nothing about the booted board.

```sh
cat /etc/os-release || exit 1
cat /proc/cmdline || exit 1
mount | grep ' / ' || exit 1
test -r /proc/device-tree/model || exit 1
tr -d '\000' < /proc/device-tree/model || exit 1
printf '\n'
uname -r || exit 1
test -x /usr/bin/camstream-grpc-server || exit 1
test -x /etc/init.d/S90remote-video-monitoring || exit 1
hostname || exit 1
```

Compare the reported board model, kernel version, boot partition and mounted root with the selected firmware's BSP, kernel and image record; `hostname` alone is insufficient. The owner must provide the **matching** `RUNTIME_MANIFEST` generated above to the board by an approved manual transfer. From the board's `/` directory, check all four installed binaries against it:

```sh
RUNTIME_MANIFEST=/path/to/owner-provided/rvm-runtime.sha256  # Replace with the matching image manifest.
test -f "$RUNTIME_MANIFEST" || exit 1
cd / || exit 1
sha256sum -c "$RUNTIME_MANIFEST" || exit 1
```

Require four `OK` results. A mismatched binary or missing manifest blocks firmware-identity acceptance; a matching set does not by itself prove camera or network operation.

## Provision private network and camera

**Selected board, local console.** Ethernet may obtain DHCP by the defconfig; Wi-Fi needs local credentials. The overlays install `/etc/wpa_supplicant.conf.example`. Copy it locally, restrict the new file's permissions, and replace placeholders with real lab values without publishing or logging them. On Pi, the image intentionally has no usable Wi-Fi credentials and the Wi-Fi init script skips startup until they are supplied. Restart Wi-Fi only after local provisioning and verify the resulting interface address:

```sh
test -f /etc/wpa_supplicant.conf.example || exit 1
if [ -L /etc/wpa_supplicant.conf ]; then
  echo 'Unexpected Wi-Fi configuration symlink; stop' >&2
  exit 1
fi
if [ ! -e /etc/wpa_supplicant.conf ]; then
  umask 077
  cp /etc/wpa_supplicant.conf.example /etc/wpa_supplicant.conf || exit 1
fi
chmod 600 /etc/wpa_supplicant.conf || exit 1
vi /etc/wpa_supplicant.conf || exit 1
chmod 600 /etc/wpa_supplicant.conf || exit 1
/etc/init.d/S40wifi restart || exit 1
wpa_cli -i wlan0 status | grep '^wpa_state=COMPLETED$' || exit 1
ip -4 -o addr show dev wlan0 | grep ' inet ' || exit 1
ip -4 route show dev wlan0
```

Identify the camera's **Video Capture** node, not a UVC metadata node. Substitute its observed path for `/dev/videoX`; do not run a competing diagnostic capture while the RVM session owns the device.

```sh
v4l2-ctl --list-devices || exit 1
v4l2-ctl -d /dev/videoX --all || exit 1
v4l2-ctl -d /dev/videoX --list-formats-ext || exit 1
```

## Configure the board service

**Selected board, trusted lab only.** The init script reads `/etc/default/remote-video-monitoring`; its default is loopback control and local `fakesink`. Determine the board's actual interface IPv4 and Ubuntu receiver IPv4. Back up the config and first use local mode to prove board-side capture without a receiver. The addresses below are documentation placeholders, not deployable values. Use a specific board interface address rather than `0.0.0.0`.

```sh
ip -4 -o addr show
cp -p /etc/default/remote-video-monitoring /etc/default/remote-video-monitoring.bak || exit 1
vi /etc/default/remote-video-monitoring || exit 1
```

Set `RVM_SOURCE` to the verified capture node, `RVM_LISTEN` to `<board-interface-IPv4>:50051`, `RVM_ALLOW_INSECURE_LAN=1` and `RVM_MEDIA_MODE=local`. Keep `RVM_ENABLED=1`. Plaintext gRPC is only suitable for the explicitly trusted lab; no authentication or TLS is implemented. Then:

```sh
grep '^RVM_' /etc/default/remote-video-monitoring || exit 1
/etc/init.d/S90remote-video-monitoring restart || exit 1
ps | grep '[c]amstream-grpc-server' || exit 1
netstat -lnt | grep ':50051' || exit 1
cat /var/log/remote-video-monitoring.log
test "$(readlink /usr/lib/libgstcamstreamsrc.so)" = gstreamer-1.0/libgstcamstreamsrc.so || exit 1
test -f /usr/lib/gstreamer-1.0/libgstcamstreamsrc.so || exit 1
gst-inspect-1.0 camstreamsrc || exit 1
```

The `netstat` local-address column must show the configured board interface address. Factory discovery and a running process do not prove camera streaming. If `RVM_SOURCE` or an address changes, restart the service and verify again.

**Ubuntu, local capture check.** Set the same real board IPv4 and use a mode returned by `capabilities`. This previously reported C270 example uses YUYV 640×480 at 15/1. `status` while Streaming must show a positive `local_pipeline_frames` count from `fakesink`; this is board-side processing, not decoded network video.

```sh
RVM_ROOT="${RVM_WORKSPACE:-$HOME/rvm-workspace}/remote-video-monitoring"
CLIENT="$RVM_ROOT/.local-artifacts/host/apps/grpc-control/camstream-grpc-client"
BOARD_ADDR=192.0.2.10:50051  # Replace with the actual board IPv4 and port.
"$CLIENT" --server "$BOARD_ADDR" capabilities || exit 1
"$CLIENT" --server "$BOARD_ADDR" configure 640 480 15 1 || {
  "$CLIENT" --server "$BOARD_ADDR" status; exit 1;
}
"$CLIENT" --server "$BOARD_ADDR" start || {
  "$CLIENT" --server "$BOARD_ADDR" status; exit 1;
}
sleep 3
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
"$CLIENT" --server "$BOARD_ADDR" stop || {
  "$CLIENT" --server "$BOARD_ADDR" status; exit 1;
}
LOCAL_STOP_STATUS="$("$CLIENT" --server "$BOARD_ADDR" status)" || exit 1
printf '%s\n' "$LOCAL_STOP_STATUS"
printf '%s\n' "$LOCAL_STOP_STATUS" | grep -q ' state=CAMERA_STATE_IDLE ' || {
  echo 'Local session is not Idle; stop before switching mode' >&2
  exit 1
}
```

**Selected board.** Only after local Stop returns Idle, edit the service config again: set `RVM_MEDIA_MODE=rtp-jpeg`, `RVM_MEDIA_HOST` to the Ubuntu machine's current numeric IPv4 and `RVM_MEDIA_PORT=5004`. Restart so the server selects the network pipeline, then verify the listener and required factories:

```sh
vi /etc/default/remote-video-monitoring || exit 1
grep '^RVM_' /etc/default/remote-video-monitoring || exit 1
/etc/init.d/S90remote-video-monitoring restart || exit 1
netstat -lnt | grep ':50051' || exit 1
gst-inspect-1.0 jpegenc || exit 1
gst-inspect-1.0 rtpjpegpay || exit 1
gst-inspect-1.0 udpsink || exit 1
cat /var/log/remote-video-monitoring.log
```

Use the file check for the alias named `libgstcamstreamsrc.so` and the factory name `camstreamsrc`
for `gst-inspect-1.0`. For network scaling, also check:

```sh
gst-inspect-1.0 videoscale || exit 1  # Scaling
```

For Capture in either output mode, check both factories:

```sh
gst-inspect-1.0 jpegenc || exit 1
gst-inspect-1.0 appsink || exit 1
```

## Receive video on Ubuntu

**Ubuntu.** Start exactly one receiver on the configured UDP port before requesting Start. This pipeline displays video and `-v` prints negotiated caps:

```sh
gst-launch-1.0 -v udpsrc port=5004 \
  caps='application/x-rtp,media=(string)video,encoding-name=(string)JPEG,payload=(int)26,clock-rate=(int)90000' \
  ! rtpjitterbuffer latency=100 drop-on-latency=true \
  ! rtpjpegdepay ! jpegdec ! videoconvert ! autovideosink
```

For a numeric decoded-frame count, close the display receiver to free the UDP port. The
host test receiver built with `BUILD_TESTING=ON` reports decoded count, dimensions,
its requested observation window (`interval_s`) and first/last PTS. Report those fields
separately. To report decoded FPS, count decoded frames over a measured interval.
Neither the PTS pair nor the requested window supplies an actual buffer duration.
If measuring duration, record it from decoded-buffer metadata in a separate receiver run.

## Control two sessions from Ubuntu

**Ubuntu Bash.** Replace the address with the board interface selected in `RVM_LISTEN`.
The client queries the generation before each mutation. Choose a mode returned by
`capabilities`. The historical C270 example uses 640×480 YUYV at 15/1.

```sh
RVM_ROOT="${RVM_WORKSPACE:-$HOME/rvm-workspace}/remote-video-monitoring"
CLIENT="$RVM_ROOT/.local-artifacts/host/apps/grpc-control/camstream-grpc-client"
RECEIVER="$RVM_ROOT/.local-artifacts/host/tests/network/camstream-network-pipeline-test"
BOARD_ADDR=192.0.2.10:50051  # Replace with the actual board IPv4 and port.
test -x "$RECEIVER" || exit 1
"$CLIENT" --server "$BOARD_ADDR" list || exit 1
"$CLIENT" --server "$BOARD_ADDR" capabilities || exit 1
run_mutation()
{
  "$CLIENT" --server "$BOARD_ADDR" "$@" && return 0
  echo 'RPC failed; reconcile authoritative state before any retry:' >&2
  "$CLIENT" --server "$BOARD_ADDR" status || true
  return 1
}
start_receiver()
{
  PORT_USERS="$(ss -H -lun 'sport = :5004')" || return 1
  if [ -n "$PORT_USERS" ]; then
    echo 'UDP port 5004 is already in use' >&2
    return 1
  fi
  "$RECEIVER" --receive 5004 15 &
  RECEIVER_PID=$!
  for ATTEMPT in 1 2 3 4 5 6 7 8 9 10; do
    if ss -H -lunp 'sport = :5004' | grep -Fq "pid=$RECEIVER_PID,"; then
      return 0
    fi
    sleep 0.1
  done
  echo 'Receiver did not bind UDP port 5004 in time' >&2
  wait "$RECEIVER_PID" || true
  return 1
}
```

**Cycle one.** Configure while Idle, then bind the receiver before sending Start. The
receiver runs for a finite window and prints its own summary. Stop the board stream and
collect that summary before proceeding.

```sh
run_mutation configure 640 480 15 1 || exit 1
start_receiver || exit 1
run_mutation start || exit 1
sleep 10
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
run_mutation stop || exit 1
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
wait "$RECEIVER_PID" || exit 1
```

**Cycle two.** Verify Idle and record the first receiver's results. Then run this block
with a fresh receiver so the count covers only the second stream.

```sh
run_mutation configure 640 480 15 1 || exit 1
start_receiver || exit 1
run_mutation start || exit 1
sleep 10
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
run_mutation stop || exit 1
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
wait "$RECEIVER_PID" || exit 1
```

Expect Configured after Configure, Streaming after Start and Idle after a successful Stop.
Check that the receiver is still active during each observation. If its window finishes
early, stop the sender, record the incomplete result and repeat the cycle with a longer
receiver window. If any command fails after Configure, query Status and resolve the
session before starting another one. The network-mode board counter measures JPEG output
before RTP packetization. Keep it separate from the receiver's decoded count.
Use [troubleshooting](troubleshooting.md) for the first failed boundary and
[verification](verification.md) to record revision-specific evidence.

## Scale video and save a snapshot

On Ubuntu, use the same client and verified camera mode. Begin each check with an Idle
server already set to RTP/JPEG. Start a separate [display receiver](#receive-video-on-ubuntu)
before each Start and keep its negotiated caps output. Use a new file path when saving a JPEG.

**Capture without scaling.** Use the original active camera dimensions for both output paths.
The example requests 640×480:

```sh
run_mutation configure 640 480 15 1 --enable-capture || exit 1
run_mutation start || exit 1
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
"$CLIENT" --server "$BOARD_ADDR" capture --output snapshot.jpg || exit 1
file snapshot.jpg || exit 1
run_mutation stop || exit 1
```

Verify the JPEG opens and matches the active camera dimensions. The CLI reads the current
generation before Capture and saves the reply on Ubuntu. A write failure returns an error
and can leave a partial file. Resolve the session before starting another check.

**Scaling without Capture.** Stop the earlier receiver and confirm the server is Idle.
Start a fresh display receiver. Request a smaller same-aspect network output:

```sh
run_mutation configure 640 480 15 1 --scale 320 240 --disable-capture || exit 1
run_mutation start || exit 1
"$CLIENT" --server "$BOARD_ADDR" status || exit 1
run_mutation stop || exit 1
```

Record `active` as the driver-confirmed camera mode that defines the source's YUY2 caps.
Record `effective_output` separately as the negotiated raw YUY2 caps observed at the
network JPEG encoder input. In the Ubuntu receiver's `-v` output, inspect the depayloader's
`image/jpeg` caps and the decoder's raw output dimensions. Use the decoded dimensions if the
encoded caps omit size. The RTP caps identify the transport. Expect a 320×240 decoded result
for the example when the active camera confirms
640×480. If a test enables both options, the JPEG reply should remain at the active
camera size while network video is scaled. For Local mode omit `--scale`. Configure
without media options restores unscaled output and disables Capture.

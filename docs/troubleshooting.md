# Troubleshooting

Diagnose the [system journey](architecture.md#complete-operational-lifecycle) from the **last successfully verified boundary**: boot and USB detection → server availability → capability/configuration → capture/copy → encode/transmit → Ubuntu decode → Stop. Control and frame work can run on different threads, so use timestamps and state together rather than assuming every log line is sequential. Run commands only on the named machine. Replace device nodes and addresses with observed values; keep credentials, captures and private logs out of public issues.

| Symptom | Last successful stage; responsible component | Diagnostic or source-verified log marker | Expected observation and next action |
|---|---|---|---|
| No capture node or intermittent disconnect | Hardware/USB and kernel `uvcvideo` | Board `dmesg \| grep -Ei 'usb\|musb\|uvcvideo\|video'` | Identify a Video Capture node and preserve reset timestamps; check power/USB before application changes |
| Capture node exists, but mode negotiation fails | Kernel V4L2 interface and userspace backend | `v4l2-ctl --list-devices`; backend `VIDIOC_QUERYCAP`/`VIDIOC_S_FMT` error and `errno` | Confirm the correct capture node, actual supported mode and first failed ioctl |
| Backend fails to load | HAL Backend Runtime and module binding | Service log `dlopen failed for backend` or `invalid backend binding`; inspect target `ldd` | A compatible module logs `loaded backend ... through SPI v2 binding`; check module path and target library closure |
| Frames stop or release fails | V4L2 Stream, HAL token mapping and source | `status`; `VIDIOC_DQBUF reported a recoverable frame error` or `HAL release_frame failed; token retained for session cleanup` | Inspect queue/release status and USB logs; do not treat failed release as successful ownership transfer |
| Pipeline faults or Stop fails | MediaController and `camstreamsrc` | `gst-inspect-1.0`; `start failed:`, `bus error:` or `pending HAL frame release or source unbind failed` | Check factories, bus error and quiescence before HAL teardown |
| RPC unavailable or stale generation | CameraService, gRPC server and client | Process/listener check, `status`, `last_operation` and `last_error` | Verify listener address and reconcile Status before retrying a mutation |
| Sender runs, but UDP does not reach Ubuntu | Board network and receiver route/firewall | `RVM_MEDIA_HOST`, `RVM_MEDIA_PORT`, interface address and route | Match numeric destination and UDP port; do not infer delivery from Start or a sender frame counter |
| UDP arrives, but no decoded image | Ubuntu RTP/JPEG receiver | `gst-launch-1.0 -v` caps/errors or test receiver decoded count | Check RTP caps, depayload and decoder before changing camera configuration |

The quoted markers are substrings of the current [Runtime](../libs/camera-hal/src/camera_backend_runtime.c), [V4L2](../backends/camera/v4l2/src/v4l2_stream.c), [source](../plugins/camstreamsrc/src/camstreamsrc.c) and [controller](../libs/media/src/media_controller.cpp) messages; they are not a complete log catalog. A missing marker does not prove a component succeeded.

## Board power, USB and boot identity

**BBB or Pi local console.** A missing camera or intermittent frames first calls for kernel and power/USB evidence:

```sh
hostname
cat /proc/cmdline
mount | grep ' / '
dmesg | grep -Ei 'usb|musb|uvcvideo|video'
ls -l /dev/video*
```

`musb` is BBB-specific; Pi USB logs use other controller names. A reset line does not identify whether power, cable, hub, camera, controller or driver caused it. Preserve timestamps and vary one physical factor at a time. Confirm the mounted root and runtime files against the selected BBB/Pi image; an Ubuntu `target/` tree cannot prove the board booted that image. Follow the [owner-controlled image procedure](getting-started.md#flash-and-verify-the-selected-board) if identity is wrong.

## Camera node and active mode

**BBB or Pi local console.** Identify a **Video Capture** node rather than a neighboring UVC metadata node:

```sh
v4l2-ctl --list-devices
v4l2-ctl -d /dev/videoX --all
v4l2-ctl -d /dev/videoX --list-formats-ext
```

Replace `/dev/videoX` with the observed capture node. An advertised YUYV mode and FPS interval are capability reports, not proof of sustained delivery. Compare client `requested` and driver-confirmed `active` modes in `status`; network RTP/JPEG also requires the controller's dimension constraints. The [V4L2 configuration code](../backends/camera/v4l2/src/v4l2_config.c) negotiates format and interval. Do not force a requested value into the active report.

A `V4L2_BUF_FLAG_ERROR` warning is recoverable if the backend discards and requeues the frame. A failed `VIDIOC_QBUF` is a syscall error with an `errno`. Invalid frame metadata is a validation failure that reports its own reason. The source retries bounded wait/acquire timeouts while running and can do so without a per-frame warning. If frames remain absent, check state, counters and the first reported device or pipeline error. Avoid simultaneous `v4l2-ctl --stream-*` or `v4l2src` capture while RVM owns the camera. See [camera frame ownership](camera-subsystem.md#configuration-and-frame-ownership).

For an independent V4L2 capture check, first stop the RVM camera owner on the board and verify no server process remains. Use the **observed Video Capture node** and a mode listed by that node; this example requests the historically reported C270 mode. The command writes only to `/dev/null`. Restart the service only after the diagnostic exits:

```sh
/etc/init.d/S90remote-video-monitoring stop || exit 1
if ps | grep '[c]amstream-grpc-server'; then
  echo 'RVM camera owner still running; stop diagnostic' >&2
  exit 1
fi
v4l2-ctl -d /dev/videoX --set-fmt-video=width=640,height=480,pixelformat=YUYV --set-parm=15 --stream-mmap=4 --stream-count=30 --stream-to=/dev/null || exit 1
dmesg | grep -Ei 'usb|musb|uvcvideo|video'
/etc/init.d/S90remote-video-monitoring start || exit 1
```

This isolates camera/driver delivery from the RVM pipeline. A short successful diagnostic does not establish sustained USB stability or remote receiver rate.

## Wi-Fi association and DHCP

**BBB or Pi local console.** After [private provisioning](getting-started.md#provision-private-network-and-camera), check the Wi-Fi init result, association and IPv4 lease as separate boundaries. Both board defconfigs include `wpa_cli`; `udhcpc` provides DHCP. Never print the credential file in logs or a public issue:

```sh
/etc/init.d/S40wifi restart || exit 1
wpa_cli -i wlan0 status | grep '^wpa_state=COMPLETED$' || exit 1
ip -4 -o addr show dev wlan0 | grep ' inet ' || exit 1
ip -4 route show dev wlan0
```

An init exit status alone does not prove association; association does not prove DHCP or a route to Ubuntu. If association fails, inspect interface/driver and `wpa_supplicant` diagnostics without revealing secrets. If DHCP fails, inspect `udhcpc` and network policy before changing the camera pipeline. The Pi Wi-Fi source correction and pending target verification are recorded in [verification](verification.md#open-risks-and-release-decisions).

## Backend, HAL and plugin loading

**BBB or Pi local console.** Check installed target files and loader closure, then inspect the first failure in the service log:

```sh
ls -l /usr/lib/camstream/backends/
ldd /usr/bin/camstream-grpc-server
ldd /usr/lib/gstreamer-1.0/libgstcamstreamsrc.so
readlink /usr/lib/libgstcamstreamsrc.so
gst-inspect-1.0 camstreamsrc
gst-inspect-1.0 jpegenc
gst-inspect-1.0 rtpjpegpay
gst-inspect-1.0 udpsink
gst-inspect-1.0 videoscale  # Scaling
gst-inspect-1.0 appsink      # Capture
cat /var/log/remote-video-monitoring.log
```

A missing backend, wrong architecture or missing target dependency prevents constructor binding. Check that the alias targets `gstreamer-1.0/libgstcamstreamsrc.so`. A required factory that cannot load prevents pipeline construction for its mode. Verify actual delivery separately. HAL Core retains a public token after failed release. The source publishes no normal frame and Controller retries pending release after quiescence. Record both initiating and cleanup errors. Inspect the [camera](camera-subsystem.md) and [media](media-subsystem.md) ownership paths before changing code.

## GStreamer state and service cleanup

If a scaled Start fails, verify `videoscale` discovery and compare the active camera dimensions
with the requested output's aspect ratio and RTP/JPEG limits. An observed startup timeout can
also mean the source produced no frames. Query Status after rollback. For snapshot failures,
check the committed capture flag, current generation and Streaming state. RESOURCE_EXHAUSTED can
mean a concurrent snapshot RPC, an oversized JPEG or an earlier admitted job still waiting for
completion. Retry after the first caller completes. If the encoder slot
remains busy, Stop and Configure again before restarting. A client write failure can leave a
partial local file. Choose a new path for the next capture.

**BBB or Pi.** `CameraService::status()` polls the bus while Streaming. An ERROR or end-of-stream can move Service to Faulted after an earlier Start success. Check Status and the service log together. Compare the failure with the [shutdown contract](architecture/system-contracts.md#44-per-instance-serialization-and-shutdown), from closing Capture admission through pipeline quiescence, token retry, unbind, graph cleanup and state-valid HAL teardown. Controller teardown failures retain dependent objects. A forced kill cannot demonstrate clean release. Determine the outstanding state and preserve the original error before restarting.

## gRPC process, listener and generation

**BBB or Pi.** Check the configured source, listener, process and local socket:

```sh
grep '^RVM_' /etc/default/remote-video-monitoring
cat /var/run/remote-video-monitoring.pid
ps | grep '[c]amstream-grpc-server'
netstat -lnt | grep ':50051'
cat /var/log/remote-video-monitoring.log
```

The default `127.0.0.1:50051` is only reachable on the board. Remote plaintext gRPC needs the actual board interface IPv4 and `RVM_ALLOW_INSECURE_LAN=1` on an isolated, trusted lab network. A PID alone does not prove the listener is reachable; verify the `netstat` local-address column and Ubuntu route. No TLS or authentication is implemented.

**Ubuntu.** `list` reports a logical `camera0` mapping, while `capabilities` queries the device. A stale `expected_generation` is a state conflict. The CLI fetches Status before each mutation; after a timeout or lost reply, query Status again before retrying because the server may already have committed. Generation resets when the server process restarts. See [control](control-subsystem.md#identity-state-and-api).

## UDP sender and Ubuntu receiver

**Both machines.** If Start succeeds but Ubuntu shows no image, confirm `RVM_MEDIA_MODE=rtp-jpeg`, Ubuntu's current numeric IPv4 in `RVM_MEDIA_HOST`, matching UDP port and route/firewall. Start the [single receiver](getting-started.md#receive-video-on-ubuntu) before StartStream and inspect `gst-launch-1.0 -v` caps/errors. UDP has no acknowledgement: a successful BBB/Pi Start does not prove packet arrival or JPEG decode.

Keep requested FPS, driver-confirmed active FPS and Ubuntu decoded receiver FPS separate. Board `local_pipeline_frames` counts fakesink handoffs in Local mode and pre-RTP JPEG buffers in Network mode. Stop `gst-launch-1.0` before using the test receiver on the same UDP port. Record a decoded count over a measured interval for each cycle. Record PTS and duration separately from decoded FPS. If packets arrive but JPEG decode fails, inspect RTP caps and the payloader/depayloader before changing HAL.

## Evidence and escalation

**Ubuntu.** A host CTest or `gst-inspect-1.0` failure belongs to the host build; an ARM ELF failure belongs to the selected Buildroot output; a booted-board failure belongs to runtime. Preserve the exact command, revision, output, first relevant log and board/image identity. Use the [verification matrix](verification.md) to avoid relabeling one level as another. The [earlier BBB evidence](verification.md#historical-m7-lab-evidence) is not a current-revision hardware PASS.

## Misleading observations

A `/dev/videoX` node shows that Linux exposed an interface. Verify capture with a configured stream and actual frames. An RPC Start result shows board-side state. Measure Ubuntu decoding at the receiver. Idle can follow a cleanup warning. Inspect `last_operation`, `last_error` and the server log before judging teardown. Buildroot `target/` describes staging. Check the image payload and booted firmware separately as described in [verification](verification.md).

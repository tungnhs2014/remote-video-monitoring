# Verification strategy and evidence

Verification is layered because a host regression, ARM build, firmware image, booted board and decoded Ubuntu video answer different questions. Record the exact RVM Git revision and dirty state, Buildroot revision and effective configuration, toolchain, image hash, board identity, camera mode and logs for each result.

The [illustrative 30 FPS C270 request](architecture.md#purpose-and-example) is not a benchmark. Acceptance records the requested mode, driver-confirmed active mode and measured decoded receiver frames over time as distinct fields; the earlier M7 BBB report used a different 15 FPS request and different revision.

## Gates and acceptance

| Gate | Owner command or observation | Acceptance evidence | Limit |
|---|---|---|---|
| Host compile | `cmake -S . -B .local-artifacts/host -DCAMSTREAM_ENABLE_GRPC=ON -DBUILD_TESTING=ON` then `cmake --build .local-artifacts/host --parallel` | Compiler/configuration identity, successful build, warning policy | No ARM or physical camera proof |
| Host regressions | `ctest --test-dir .local-artifacts/host --output-on-failure` | Full named test list and pass/fail totals for this revision | Fake I/O/simulation is not a board run |
| Plugin discovery | `GST_PLUGIN_PATH="$PWD/.local-artifacts/host/plugins/camstreamsrc" gst-inspect-1.0 camstreamsrc` | Factory and caps discoverable | No frame delivered |
| Sanitizers | Separate instrumented host build and targeted CTest, with exact compiler/options recorded | Individual AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan) outcomes | R5-F-SAN-01 remains open; disabled LeakSanitizer cannot establish leak freedom |
| ARM build and ABI | Board-specific Buildroot full build; `file`, `readelf -A`, `readelf -d`, runtime inventory | Correct ARM hard-float executable, target dependency closure, HAL/SPI layout/symbol comparison where affected | Compile/link is not target execution |
| Firmware integrity | Effective `.config`, image hash, partition inspection | Reproducible input/output identity and expected runtime files | `target/` is not booted rootfs |
| Board local | Boot identity, `v4l2-ctl`, plugin factories, Configure/Start/Stop in local mode | Driver-confirmed active mode, local frames, clean resource transitions and logs | Not remote decoded video |
| End-to-end | Trusted-lab gRPC client plus single Ubuntu RTP/JPEG receiver | Two cycles, decoded count/caps/PTS/duration per cycle, status and board USB logs | Short runs do not prove sustained stability |

The exact first-run and firmware commands are in [getting started](getting-started.md); do not maintain a second copy here. The suite is registered across [CMake test targets](../CMakeLists.txt): common logger, HAL/runtime/token/fault/loader, fake V4L2 configuration/streaming, simulated source, CameraService, gRPC and M7 network paths. The Buildroot package sets `BUILD_TESTING=OFF` and `CAMSTREAM_M4_SESSION_SMOKE=OFF`, then installs only the `Runtime` component; test and diagnostic executables are outside that firmware install. Run `git diff --check` and review changed-line formatting for a source patch; these are checks, not evidence of runtime behavior.

For ABI changes, compile standalone public-header consumers in C11 and C++17, compare `sizeof`, alignment, every member offset, constants, exported HAL symbol names/types and ELF dependencies against an approved baseline. Backend SPI v2 binding has exact-size negotiation; public HAL v1 structures retain their documented size rules. A documentation-only change does not itself alter ABI, but this remains a release gate for future source changes.

## Current evidence boundary

The approved baseline reports successful host regression and separate Buildroot firmware builds for BBB and Raspberry Pi 3 Model B+ ARM32. These are prior recorded results, not current-revision board runtime acceptance. BBB and Pi hardware verification is deferred. In particular, R5-F4/F5/F6 and M8-D/E/F must confirm actual boot, runtime packaging, plugin alias, camera operation and receiver playback on the corresponding boards. BBB genimage configuration confirmation remains a pre-flash step. An ARM image hash and ELF inspection cannot close those gates.

### Historical M7 lab evidence

On an earlier BBB firmware, the owner reported a Logitech C270 configured for YUYV 640×480 at 15 FPS, two Configure → Start → Stop cycles on one server process, final Idle and process-local generation 0→6. BBB JPEG-buffer counters before RTP were 142 and 109 over approximately ten seconds per cycle. The owner reported Ubuntu RTP/JPEG decoding and display; **decoded receiver FPS was not measured**. The image ran with packaged runtime dependencies, but a complete immutable source/image manifest and replayable logs were not supplied; Git HEAD `80f861b` alone did not identify the tested R3 working-tree image. This is historical functional evidence, not current R5/M8 hardware acceptance. C270 USB/MUSB resets and recoverable `VIDIOC_DQBUF` warnings remained unresolved, without a proven common cause. The former standalone report remains in Git history and private evidence.

### Revision-specific local evidence

| Checkpoint and source identity | Recorded result | Boundary |
|---|---|
| Original R5 baseline `608a8016fd0810e01689dfa5ae6bac5727863188` versus R5 host revision `6a132062fb12b6d14e9c2d1880b716c9718b8bc6` | Normal host CTest 16/16 versus 19/19 PASS; C11/C++17 public-header, HAL/SPI layout and exported-symbol comparisons reported identical | Host source/ABI, not board runtime |
| Same baseline and R5 host revision, combined ASan/UBSan excluding gRPC | 15/15 versus 18/18 PASS | gRPC integration excluded; LeakSanitizer disabled |
| Same revisions, gRPC integration diagnostics | Combined ASan/UBSan fails on both; UBSan-only passes on both; ASan-only fails on both; a minimal independent gRPC reproducer fails without RVM code | Root cause unresolved; neither sanitizer PASS nor leak-free evidence |
| BBB R5-F3 source archive from `6a132062fb12b6d14e9c2d1880b716c9718b8bc6`, Buildroot `679b9ead7620bbf193620d1ebf56f53c1764d37a` | Clean Buildroot build, ARM ELF/dependency/ABI and Runtime inventory reported PASS; `sdcard.img` SHA-256 `63505839da40e4e3160d80e725bd22f4aa306a970f20d3238f504c3711692bf4` | Image geometry preflight below remains mandatory; no boot/runtime result |
| Pi 3 B+ BSP candidate committed at `06f00f7e1d24eea4532ab02d9d9345bc1e5365f5`, same pinned Buildroot | Clean Pi firmware build and subsequent corrected incremental image reported; corrected `sdcard.img` SHA-256 `c2be9f991be5a00454509d230a5cac78ae4507b84f45b7cce660aa71e46a1def` | Corrected image hash identifies firmware output, not board execution |

The available BBB R5-F3 `sdcard.img` is **285,213,184 bytes**, but its DOS partition table describes a final partition ending at sector 1,081,344 with 512-byte sectors, requiring **553,648,640 bytes** through the final partition. Thus its stored image is shorter than its declared partition geometry. Treat that exact image as **not flash-ready** until the owner confirms the effective genimage configuration and regenerates/verifies a full image; do not infer a safe card capacity from the short file length. The corrected Pi image is 570,425,856 bytes, matching its final-partition end. These figures were obtained by read-only `sfdisk -J`, `fdisk -l` and file-size/hash inspection of the available artifacts during this documentation correction; they are not hardware tests.

## Open risks and release decisions

- **R5-F-SAN-01:** the host gRPC integration failure reproduces on both baseline and R5 under combined ASan/UBSan and ASan-only; UBSan-only passes. A minimal gRPC reproducer fails without RVM code. Root cause remains unresolved; LeakSanitizer was disabled. The owner accepted progression only, not sanitizer PASS, upstream attribution, leak freedom or final production risk. Reassess with target evidence and an explicit residual-risk decision during R5-F6.
- **M8-BC-06:** the Pi Wi-Fi init script may mask stale PID-file removal failure through an explicit `return 0`; some preparatory `mkdir`/`rm` failures are not checked directly. Accepted for trusted-lab implementation, without a claim of complete cleanup-error coverage.
- **Board acceptance:** BBB genimage preflight, real camera capability/active mode, repeated Stop/Restart, USB/reset logs, Pi network provisioning and both boards' decoded Ubuntu video remain owner-run.
- **Release:** the package uses `SITE_METHOD=local` and `REDISTRIBUTE=NO`. An immutable source revision, owner-selected license, third-party notices, source/history/privacy review and firmware redistribution decision are still required. There is no `LICENSE` file to infer a grant from.

## How to record a hardware result

For each board, record: `git rev-parse HEAD` and `git status --short` on the build host; Buildroot commit and `.config`; image SHA-256; booted `hostname`, `/proc/cmdline`, mounted root and runtime file inventory; chosen capture node; requested and driver-confirmed active caps; gRPC generation/state before and after two Configure → Start → observe → Status → Stop → Status cycles; sender logs and `dmesg`; Ubuntu receiver caps, decoded count, time interval, first/last PTS and duration. Distinguish a local source frame count, encoded JPEG count, UDP receipt and decoded frame count. Record failures and cleanup status instead of converting a partial run into PASS.

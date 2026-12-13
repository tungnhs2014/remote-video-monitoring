# Verification strategy and evidence

Verification is layered because a host regression, ARM build, firmware image, booted board and decoded Ubuntu video answer different questions. Record the exact RVM Git revision and dirty state, Buildroot revision and effective configuration, toolchain, image hash, board identity, camera mode and logs for each result.

The [illustrative 30 FPS C270 request](architecture.md#purpose-and-example) is not a benchmark. Acceptance records the requested mode, driver-confirmed active mode and measured decoded receiver frames over time as distinct fields; earlier BBB lab evidence used a different 15 FPS request and revision.

## Gates and acceptance

| Gate | Owner command or observation | Acceptance evidence | Limit |
|---|---|---|---|
| Host compile | `cmake -S . -B .local-artifacts/host -DCAMSTREAM_ENABLE_GRPC=ON -DBUILD_TESTING=ON` then `cmake --build .local-artifacts/host --parallel` | Compiler/configuration identity, successful build, warning policy | No ARM or physical camera proof |
| Host regressions | `(cd .local-artifacts/host && ctest --output-on-failure)` | Full named test list and pass/fail totals for this revision | Fake I/O/simulation is not a board run |
| Plugin discovery | `GST_PLUGIN_PATH="$PWD/.local-artifacts/host/plugins/camstreamsrc" gst-inspect-1.0 camstreamsrc` | Factory and caps discoverable | No frame delivered |
| Sanitizers | Separate instrumented host build and targeted CTest, with exact compiler/options recorded | Individual AddressSanitizer (ASan) and UndefinedBehaviorSanitizer (UBSan) outcomes | R5-F-SAN-01 remains open; disabled LeakSanitizer cannot establish leak freedom |
| ARM build and ABI | Board-specific Buildroot full build; `file`, `readelf -A`, `readelf -d`, runtime inventory | Correct ARM hard-float executable, target dependency closure, HAL/SPI layout/symbol comparison where affected | Compile/link is not target execution |
| Firmware integrity | Effective `.config`, image hash, partition inspection | Reproducible input/output identity and expected runtime files | `target/` is not booted rootfs |
| Board local | Boot identity, `v4l2-ctl`, plugin factories, Configure/Start/Stop in local mode | Driver-confirmed active mode, local frames, clean resource transitions and logs | Not remote decoded video |
| End-to-end | Trusted-lab gRPC client plus single Ubuntu RTP/JPEG receiver | Two cycles with decoded count, caps, measured interval and PTS per cycle, status and board USB logs. Record buffer duration separately when observed. | Short runs do not prove sustained stability |

The exact first-run and firmware commands are in [getting started](getting-started.md). With
`BUILD_TESTING=ON`, `CAMSTREAM_ENABLE_GRPC=ON` and the default `CAMSTREAM_M1_GSTREAMER_SMOKE=ON`,
CMake registers **28 default CTest entries**:

| Source area | CTest entries |
|---|---|
| `libs/common/tests/` | `common-log-regressions`, `common-log-debug-regressions`, `common-log-clock-failure` |
| `plugins/camstreamsrc/tests/` | `camstream-src-session` |
| `apps/grpc-control/tests/` | `camstream-grpc-integration`, `grpc-server-options` |
| `tests/build-compatibility/` | `language-c11-cpp17-linkage`, `gstreamer-dependency-smoke` |
| `tests/camera-hal/` | `camera-hal-fault-regressions`, `camera-hal-runtime-regressions`, `camera-hal-dlclose-fault`, `camera-hal-reentrant-loader`, `camera-v4l2-enumeration-regressions`, `camera-v4l2-configuration-regressions`, `camera-v4l2-streaming-regressions` |
| `tests/camera-service/` | `camera-service-regressions`, `camera-service-diagnostic-simulated` |
| `tests/network/` | `network-pipeline-regressions`, `network-missing-encoder` |
| `tests/media/` | `media-scaler-regressions`, `media-scaler-negotiation-timeout`, `media-scaler-missing-factory`, `media-capture-pipeline-regressions`, `media-capture-missing-factory`, `media-capture-request-regressions`, `media-grpc-loopback`, `media-grpc-snapshot-admission`, `media-grpc-snapshot-deadlines` |

`CAMSTREAM_M4_SESSION_SMOKE=ON` additionally registers `camstream-session-diagnostic-simulated`. The `camstream-camera-v4l2-device-smoke` executable is a manual device utility; the network test's `--receive` mode is a manual Ubuntu decoded-frame receiver, not a CTest entry. The historical CMake option names `CAMSTREAM_M1_GSTREAMER_SMOKE` and `CAMSTREAM_M4_SESSION_SMOKE` remain supported for Buildroot compatibility. The Buildroot package sets `BUILD_TESTING=OFF`, disables those options and installs only the `Runtime` component. Run `git diff --check` and changed-line formatting checks for source patches; these are checks, not runtime evidence.

For ABI changes, compile standalone public-header consumers in C11 and C++17, compare `sizeof`, alignment, every member offset, constants, exported HAL symbol names/types and ELF dependencies against an approved baseline. Backend SPI v2 binding has exact-size negotiation; public HAL v1 structures retain their documented size rules. For Media's internal C++ interface, compile its actual CameraService, gRPC and network test consumers through CMake. Verify the Runtime install still excludes internal headers and test artifacts. This checks source-tree integration separately from the HAL ABI.

## R9-C source candidate evidence

The accepted R9-C source candidate, tree `321b15c56946969170bde495a02fdd55ea15ee8d`, passed
28/28 default host tests and 1/1 optional session diagnostic. The loopback receiver decoded
32×24 RTP/JPEG before and after the client received
and decoded a 64×48 JPEG. Local capture and unscaled network capture passed separately.
The two snapshot RPC tests cover competing clients, deadlines, cancellation and pending
encoder and pipeline faults. Each of four race-sensitive tests passed five consecutive runs.
These scenarios use the simulator's 64×48 mode and provide no hardware performance data.

Combined ASan/UBSan passed 25/25 tests outside the gRPC integration group, including the optional
diagnostic. The four gRPC tests failed in the existing client-context failure family. The accepted R9-B
candidate and a standalone gRPC loopback exhibited the same failure family in the same host
environment. UBSan-only passed all four gRPC tests. LeakSanitizer was disabled and
`R5-F-SAN-01` remains open.

Isolated BBB and Raspberry Pi 3 B+ ARM application builds passed with the pinned toolchains.
Both Runtime installs contained the server, HAL, V4L2 backend and camstreamsrc plugin.
HAL and SPI probes matched all 78 R7 values in C11 and C++17 on host and both ARM
toolchains, and all 19 HAL exports matched. The isolated app plugin builds and saved
configuration checks establish package inputs. The R9-C application builds did not regenerate
firmware. Final-image plugin alias and factory checks and physical-board runs remain deferred.

## Historical verification

The approved baseline reports successful host regression and separate Buildroot firmware builds for BBB and Raspberry Pi 3 Model B+ ARM32. These are prior recorded results, not current-revision board runtime acceptance. BBB and Pi hardware verification is deferred. In particular, deferred R5/M8 hardware gates must confirm actual boot, runtime packaging, plugin alias, camera operation and receiver playback on the corresponding boards. BBB genimage configuration confirmation remains a pre-flash step. An ARM image hash and ELF inspection cannot close those gates.

The tested R7-F predecessor was based on HEAD `f964c2316d4a0a1a981802597d48213b6f162bd6` plus the
**unstaged** R7-B/C/D/E changes and 20 new test files. The later engineering-quality candidate
also contained the source corrections described below. The archived patches and manifests identify
the tested working trees. No current-revision board run has occurred.

| Historical checkpoint evidence | Recorded result | Boundary |
|---|---|---|
| R7-A | Read-only source and standards audit; findings informed R7-B/C/D/E | Static review, not an executed test |
| R7-B final readability candidate on the stated HEAD | Host `-Werror` build and 19/19 CTest PASS; 26 handwritten production files checked with clang-format 14; host/ARM HAL ABI and ARM cross-build checks reported PASS | Checkpoint candidate only; no board execution or current documentation validation |
| R7-C test-organization candidate on the same HEAD | Clean host `-Werror` build and 19/19 default CTest PASS; optional diagnostic 1/1 PASS; `BUILD_TESTING=OFF` Runtime build/install and Buildroot package style check reported PASS | Renamed test sources and CMake registration; no new board result |

### R7-F final-candidate local verification

| Check | Result | Boundary |
|---|---|---|
| Clean Ubuntu GCC 11.4 host build with `-Werror`; full CTest | PASS, 19/19 | Simulated and fake-I/O coverage, not physical-camera execution |
| Optional session diagnostic; manual V4L2 utility | Diagnostic 1/1 PASS; utility compiled with `-Werror` but was not run on a device | Optional build first required its simulated backend fixture |
| Production `BUILD_TESTING=OFF` build and Runtime installation | PASS; only server, HAL, V4L2 backend and GStreamer plugin installed | No diagnostic, test or development files installed |
| Public C11/C++17 headers and logger format probes | Three camera headers compiled in both languages; valid log calls 2/2 compiled, invalid calls 2/2 rejected | Compile-time checks only |
| HAL/Backend SPI layout and symbols | Host and both ARM toolchains match the 78-value baseline; 19 HAL symbols match; protobuf schema unchanged | ABI/source compatibility, not target runtime |
| BBB and Pi 3 B+ production ARM cross-builds with `-Werror` | PASS; installed server is ARM EABI5 hard-float; direct ELF dependencies found in target sysroot or Runtime install | No firmware rebuild, board boot or hardware run |
| Combined ASan/UBSan host tests with LeakSanitizer disabled | 18/18 non-gRPC tests PASS; gRPC integration FAIL with the existing R5-F-SAN-01 UBSan bool-load and ASan allocation-size signatures | No full sanitizer PASS and no leak-freedom claim |
| clang-format 14 | 52 handwritten production/test C/C++ sources and headers PASS | Static formatting check |

The R7-F documentation check found 131 valid relative links/anchors, 30 shell blocks and one Python heredoc with valid syntax. All 13 Mermaid diagrams passed an isolated Mermaid parser after two sequence-label syntax corrections; visual rendering remains unverified because no compatible headless browser was available.

### Engineering correctness source corrections

The R7 engineering-correctness candidate corrected BBB Wi-Fi PID ownership (B-01), RVM init PID removal status
(B-02), the GStreamer session test's failed-assertion cleanup (G-04), and Pi Wi-Fi cleanup reporting
(M8-BC-06). These are source and host-fixture results, **not** board acceptance. Phase 1 results
were recorded externally, but its original fixture runner and review artifacts are no longer at
their recorded external path. The final review includes a clearly labeled reconstructed runner and
new isolated fixture results; it does not claim byte-for-byte recovery of the original evidence.

| Check | Recorded local result | Boundary |
|---|---|---|
| Clean host `-Werror` build and complete CTest after the four corrections | PASS, 19/19 | Simulated/fake I/O; no board run |
| Isolated actual-script fixtures for both Wi-Fi scripts and RVM init | 33 named checks PASS; owned/unowned/stale PID, timeout, removal/preparation failure and partial startup | Temporary path substitution and command mocks, not target BusyBox runtime |
| Forced post-PLAYING test assertion; focused ASan/UBSan session test | Expected failure and cleanup diagnostic; normal session 1/1 PASS; no sanitizer diagnostic observed in forced run | LeakSanitizer disabled; no leak-freedom claim; R5-F-SAN-01 unaffected |
| Shell syntax, package check and formatting | Three scripts pass `sh -n` and host BusyBox `ash -n`; Buildroot check-package `-b` reports 0 warnings; changed C test passes clang-format 14 | No firmware rebuild or target execution |

### Engineering quality closure final candidate

The tested engineering-quality candidate used HEAD `f964c2316d4a0a1a981802597d48213b6f162bd6` plus the
unstaged R7, engineering-correctness, documentation and three final contract-comment changes. Its
external public-file inventory and cumulative patch identify the exact source tested. The candidate was
subsequently committed as `39f7d60fcfe1a14687447af7dd3a0a1235665c0d` after
verifying that the commit tree matched the reviewed archive. The tests ran on the working-tree
candidate before that commit. Phase 3 used fresh, isolated host and board-toolchain application builds,
with no firmware rebuild.

| Phase 3 local check | Result | Boundary |
|---|---|---|
| GCC/G++ 11.4 host C11/C++17 `-Werror` build, default CTest, optional simulated session diagnostic, manual V4L2 utility build and `gst-inspect-1.0` discovery | PASS; 19/19 CTest and optional 1/1 | Manual utility was compiled, not run on a camera; plugin discovery does not prove frames |
| `BUILD_TESTING=OFF` Runtime installation | PASS; server, HAL library, V4L2 backend and GStreamer plugin are the four installed artifacts | Host installation, not an image or board filesystem |
| ASan/UBSan host suite with LeakSanitizer disabled | 18/18 non-gRPC CTest PASS; gRPC integration FAIL with the same first UBSan bool-load and ASan oversized-allocation signatures recorded before this candidate | R5-F-SAN-01 remains unresolved; no full sanitizer PASS or leak-freedom claim |
| BBB and Pi 3 B+ Buildroot toolchain application cross-builds with `-Werror`; ARM C11/C++17 ABI probes; Runtime install | PASS; each server is ARM EABI5 hard-float, the named direct dependency files exist in target staging or Runtime output, and each Runtime install has four artifacts; all 78 ABI values and 19 HAL exports match the accepted baseline | Cross-build and file presence do not verify loader search paths. The Buildroot package's `libgstcamstreamsrc.so` alias in `/usr/lib` still needs final-image inspection; no firmware or board acceptance |
| Isolated actual-script failure fixtures and forced post-PLAYING session failure | 33/33 reconstructed fixture scenarios PASS; forced host and sanitizer test exits 1 as intended with cleanup diagnostic | The original Phase 1 runner was unavailable at its recorded external path; the replacement is explicitly reconstructed from preserved scenario evidence and current scripts. No live host or board service was signaled |
| clang-format 14, shell syntax, Buildroot `check-package -b`, public links and Mermaid grammar | PASS; 52 source/header files, 0 package warnings, 131 links, 13 parser checks | Mermaid visual rendering remains NOT VERIFIED without a headless browser |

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

- **R5-F-SAN-01:** the host gRPC integration failure reproduces on accepted baselines and the final multimedia candidate. The first diagnostic is an invalid bool load in `ClientContext::initial_metadata_flags()`, followed by an ASan allocation failure or a later crash in client-context cleanup. An independent loopback reproduces the initial failure without RVM source. Root cause remains unresolved. Scoped progression was accepted previously. Final acceptance still requires an explicit residual-risk decision.
- **M8-BC-06:** the current Pi Wi-Fi source now checks stale/final PID-file removal and required startup preparation. Isolated host failure fixtures pass; Raspberry Pi runtime behavior remains **NOT VERIFIED**.
- **Diagnostic precedence:** error and cleanup diagnostics have an unresolved precedence policy; do not infer a new result contract or claim this behavior corrected by documentation changes.
- **Board acceptance:** BBB genimage preflight, real camera capability/active mode, repeated Stop/Restart, USB/reset logs, Pi network provisioning and both boards' decoded Ubuntu video remain owner-run.
- **Release:** the package uses `SITE_METHOD=local` and `REDISTRIBUTE=NO`. An immutable source revision, owner-selected license, third-party notices, source/history/privacy review and firmware redistribution decision are still required. There is no `LICENSE` file to infer a grant from.

## How to record a hardware result

For each board, record the build-host Git HEAD and status, Buildroot commit and `.config`, image SHA-256, booted hostname, command line and mounted root, runtime file and factory inventory, and chosen capture node. Retain requested and driver-confirmed active caps, generation and state across two complete Configure → Start → observe → Status → Stop → Status cycles, sender logs and `dmesg`. Record Ubuntu receiver caps, decoded count and actual measurement interval for each cycle. Record first/last PTS and any separately observed buffer duration as metadata. Keep Local fakesink handoffs, pre-RTP JPEG count, UDP receipt and decoded frame count separate. Preserve incomplete and failed observations with their cleanup status.

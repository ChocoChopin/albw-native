# DioramaVR: albw-native migration, 2026-12-12

Primary Zelda development moves to spacestate1/albw-native, branch diorama-vr.
Upstream fast-forward e661675b -> 20c9d95b (v0.6.1). Preserve ALBS, original
patches/evidence, independent engine. Original selection rationale:
engine/ARCHITECTURE.md. ALBS serialization evidence:
albs/DIORAMA-ASYNC-SPATIAL.md. Follow native AGENTS.md: LF text, ELF loader
imports, same-build saves, isolated user data and host tests. No public push.

## Stock baseline

B:/DioramaVR/baseline-albw-native-0.6.1/ALBW.exe, untouched official Windows
package v0.6.1, published 2026-12-13 01:14:40 UTC (Dec 12 local).
Downloaded from canonical repo; release SHA256 verified:
e9054bb82a1428cf2fbb5879036a03e57597f419e05cf07565a78a952d0e04d9.
Launcher B:/DioramaVR/Play Zelda Native Stock.cmd uses isolated
B:/DioramaVR/native-stock-data, disables update checks, forces system GL.
Optional first argument is user's decrypted European ROM path; otherwise
stock file selection. Last inspected ROM directory had only USA.
Game not launched or benchmarked. Do not alter original ROM or commit
ROM, assets, binaries or saves.

## Portable core / native renderer

Reuse engine/diorama.h/.cpp: API-neutral stereo view/projection, placement,
geometry rebasing, frame snapshot contract, following, GL [-1,1] depth.
Reuse seated_origin.h. Do not import old PICA rotated clip assumptions.
Native render/render.h has structured ROp; render/interp.h/.c captures
resolved InterpDraw packets with Program, attribute layout, vertex/index
offsets, texture identities, deduplicated state blocks and versioned
surface dependencies. Vertex/index staging uploaded once at seal into
frame-owned VBO/IBO; dependency closure prunes non-top-output passes.
Replay uses private attachment twins and replay-owned samplers/VAO/LUT,
invalidation generations and retirement. Native replay still holds render
lock on GL owner thread; do not claim concurrent replay is ready.
Preserve capture/retirement contract before introducing independent XR
execution. Use native camera/view state; classify world, offscreen effects,
HUD and screen composition explicitly. Preserve introduction geometry,
lighting/fog. native/NEIGHBOUR_TERRAIN.md documents resident neighbors.
Avoid PICA re-decoding and wholesale GL-to-Vulkan rewrite.

## Completed ROM-independent code

windows/diorama/bridge.h/.cpp provides C ABI for native WGL/OpenXR owner
context, linked to existing DioramaVR engine and seated recentering.
Fixed 32-bit fields and float arrays, static struct size checks
(placement 60, eye 144, frame 304 bytes); predicted display time split
into two uint32. No cross-ABI C++ objects, OS handles, embedded pointers
or 64-bit alignment dependence. Caller provides anchor, placement, scale
and near/far; begin acquires both runtime textures, yields actual view
and projection matrices; end releases and submits complete pair.
No rasterization, implicit framebuffer binding, game tick or CPU image
transfer in bridge. Geometry-rebase helper tested against identity,
translation and singular rejection. Standalone only, not integrated into
ALBW.exe / ELF loader imports or native resolved draw graph yet.

## Verified Oculus runtime results

32-bit runtime registered. 32-bit official and locally compiled loaders
discover Oculus 1.210.0 and Rift CV1 with 6DoF. WGL NVIDIA RTX 4070 Ti,
616.92, GL 4.6 compatibility or 4.5 core; Oculus minimum GL 4.0.
xrCreateSession exits 0xC0000005 in Win32, after successful instance,
system and graphics requirements. Reproduced in both GL profiles,
both static SDK and official Khronos 1.1.65 loader DLL, and with D3D11
(device created on runtime's adapter, feature 11_1). Fault module not
identified; evidence points to 32-bit runtime/ABI path, not game or GL
specific. Do not conclude universal x86 incompatibility.
Same bridge Win64, official DLL, explicitly selected native Oculus
manifest: session and both swapchains created, 1344x1600, 3 images per eye,
SRGB8_ALPHA8. Short --frames run stayed IDLE state 1, 897 attempts, 0
submissions; no headset visual validation. One default-runtime control
used SteamVR and succeeded; never use that default for project tests.
No global runtime changed.
Proposed fallback: separate 64-bit native OpenXR presentation host,
GPU-resident cross-process shared textures + explicit synchronization.
Validate actual Win32->Win64 shared-GPU texture handoff before adopting;
no per-frame CPU image readback. Alternative is diagnose x86 runtime
failure. Do not change game graphics to fix session initialization.

## Build environment

WSL actual distro Ubuntu-24.04. Installed cmake ninja-build
g++-mingw-w64-i686-posix gcc/g++-multilib clang-19 lld-19 llvm-19 pkg-config
lib32z1-dev p7zip-full. Upstream CI pin LLVM 23, distro provides 19 (minimum).
Full native build still requires compatible LLVM and SDL3/graphics/audio
dependencies; not built yet. Use WSL ext4 clone, not 30k files over /mnt/b.
32-bit SDK clone /home/chopin/dvr-openxr-sdk, build-win32:
MinGW i686 POSIX C/C++, Ninja, Release, BUILD_LOADER=ON, BUILD_TESTS=OFF,
BUILD_API_LAYERS=OFF, DYNAMIC_LOADER=OFF, C/CXX flags
-DWINAPI_PARTITION_SYSTEM=0. Static loader built; dynamic MinGW import
library empty, use static or official release library.
Official release package in B:/DioramaVR/native-bridge-test/OpenXR.Loader.1.1.65.nupkg,
Win32 files in official-loader, Win64 in official-loader-x64.
Win32 CMake source /mnt/b/DioramaVR/albw-native/windows/diorama,
build /home/chopin/dvr-native-bridge-build, DVR_ENGINE_DIR=/mnt/b/DioramaVR/engine,
DVR_OPENXR_SDK_DIR=/home/chopin/dvr-openxr-sdk, DVR_USE_OFFICIAL_LOADER=ON,
DVR_OPENXR_LOADER_DIR=/mnt/b/DioramaVR/native-bridge-test/official-loader.
For static control set OFF and point at build-win32/src/loader.
64-bit Windows build B:/DioramaVR/native-bridge-test/build-x64,
DVR_ALLOW_WIN64_CONTROL=ON, official-loader-x64, WinLibs toolchain.
Static Win32 probes retained in native-bridge-test; official in official-loader.
Run owner desktop only, no concurrent VR game. Win64 set process-local
XR_RUNTIME_JSON=C:/Program Files/Oculus/Support/oculus-runtime/oculus_openxr_64.json.
dvr_gl_probe --probe discovery, --core-session create both swapchains,
--frames short synthetic test (needs active HMD for real submission).
dvr_dx11_probe is diagnostic control, not replacement renderer.

## Next gates

1. Obtain user's decrypted Europe dump. Verify untouched v0.6.1 native
60Hz, audio, controls, zoom and resident neighbor terrain with isolated data.
2. Validate cross-bitness GPU sharing or resolve Win32 session crash.
Measure synchronization and latency. No global runtime changes.
3. Add resolved-graph native adapter, prove two desktop geometry projections
and correct depth conventions, HUD with pixel evidence. Keep native path.
4. Integrate actual headset and independent 60/90 timing, never make
canonical game wait for headset. Profile separately, retain quality,
validate camera/HUD/culling/terrain/audio. No headset acceptance claim yet.

## 22:09 European CCI and verified stock baseline

User supplied C:/Emulation/ROMs/3DS/00040000000EC400 The Legend of Zelda - A Link Between Worlds (Europe).cci (717828096 bytes). NCSD partition 0 NCCH, product CTR-P-BZLP, program ID 00040000000EC400, no-crypto flag. Upstream tools/extract_code.py passed exact EU .code SHA-1 2aeee593a695f2ce1196b844026567f227472f0b, wrote 6455296 bytes to ignored build/rom/eu_code.bin. Original dump untouched. CCI length differs from README's full file but executable checksum matches. Stock package boots correctly with explicit CCI path. Launcher now defaults to this verified file; optional override retained.

Untouched v0.6.1 baseline, owner session, no other game, isolated native-stock-data. Hardware GL NVIDIA RTX 4070 Ti 616.92, requested GL 3.3, audio WASAPI 32728 Hz source. First cold shader cache run auto-vsync on 120 Hz desktop, changed render scale 1->6 at f300, scripted A presses, quit f1801; 48.76 FPS overall, settled ~51-57 FPS, irregular vsync pacing and first-use shader hitches. No playable field verification from first run. Archive native-stock-data/albw-cold-6x.log.

Second run, isolated layout.cfg render_scale=6, vsync off (software 60 Hz pacing), update_check=0; warmed disk shader cache prewarmed 34/34 shader binaries; exact upstream opening recipe ALBW_PRESS=1800:START,2200:A,2500:DOWN,2650:A; ALBW_ROUTE=at 3950;quit, ALBW_PERF=2, ALBW_PERF_INTERVAL=2. Normal exit f3951. Entered opening scene (area 0:17->8:0 f2711), 3950 presents / ~67s, overall 59.13 FPS, median frame 16.66 ms, p95 17.40 ms, p99 19.94 ms, work99 5.70 ms. Settled t60-66 samples 59.99-60.02 FPS, work99 2.15-2.96 ms, no >20ms frames or held/late count in those windows. Transition shader hitches still present (e.g. 149.97ms max). Archive native-stock-data/albw-warm-6x.log. This is desktop presentation cadence/CPU work timing, NOT a complete GPU utilization measurement, sustained controllable overworld benchmark or XR result. No attached controller was reported at startup. Audio output initialized; subjective sound fidelity not verified. Both tests exited, no game left running. Next focus: separate 64-bit native Oculus presentation from Win32 game; prove GPU-resident shared textures and synchronization without introducing the ALBS serialization bottleneck.

## Spatial camera/HUD bridge checkpoint

User explicitly deprioritized shader compilation; HUD first, camera second.
New windows/diorama/spatial.h/.cpp supplies fixed-layout DvrGlSpatial (52
bytes) and DvrGlSpatialFrame (432 bytes, embeds unchanged v1 world frame).
dvr_gl_xr_begin_spatial builds the world and HUD matrices from the same
xrLocateViews prediction and seated origin. The HUD plane is stage-locked
relative to the recentered seated pose, independent of game-world anchor,
camera pitch, depth and world scale. Provisional defaults: world distance
1.35m, pitch offset 0; HUD plane at (0,.16,-1.20)m, width .72m, aspect 5:3,
identity orientation. These are configurable physical parameters, not
accepted ergonomic defaults. User's prior right-stick request implemented
as a pure elapsed-time update: X controls distance (.35..3.5m), Y pitch
(+/-60deg), deadzone .18, .60m/s and .80rad/s, dt capped .1s. The caller
must gate inputs on gameplay; not connected to controller yet. Pitch
rotates about world anchor; depth translates rather than scales.

Verified native renderer convention from render.c's scanout: raw +X maps
upright +Y, raw +Y maps upright -X. Native camera_rec in sdk/h3d.c supplies
row-major Mtx34 and Mtx44; dvr_gl_native_camera_clip constructs GL raw
world->clip (projection * view, Z=-2Z-W). dvr_gl_upright_to_raw maps upright
target clip to raw targets only if subsequent native scanout rotates them.
HUD transform maps raw native surface homogeneous X/Y onto the same
physical plane in both eyes, ignoring native source Z only for the
FINAL textured HUD quad. It is not to be applied to the original world
vertices or individual HUD draw coordinates.

Both x64 and x86 builds succeeded; dvr_spatial_test.exe on each architecture
passed 50 asymmetric-eye HUD checks (25 points per eye, back-projected
using independent analytic tangent equations), orientation, source-depth
independence, native camera conversion, deadzone, bounded and frame-rate
independent 60/90Hz controls and bit-identical HUD after changing world
camera. Tests are math/ABI, NOT actual game pixels or headset acceptance.
Actual next integration: preserve the native graph and capture actual
UI composition into alpha surface. Native RPROG_FONT_RECT is a positive
layout/font identifier, but not all such draws are necessarily top HUD
(e.g. bottom screen, offscreen panes). RPROG_CLIP is ambiguous: blits/test
quads, not categorically UI. Classify by actual pass/dependencies and
source blend/order, never flatten the entire title or 3D world. Need
full source build, real packet capture, transparent surface and GPU
presentation handoff; no claim that game HUD or right stick already works.

## Native stereo and world-rendering integration

The native renderer can publish a coherent stereo pair and independently
composited HUD or lower-screen surface to the Vulkan/OpenXR presenter using
the versioned GL ring. Version 3 adds panel placement and recenter controls.
Keep the stereo eye matrices and projection derived from the same tracked
pose. Screen transfer alone does not establish a newly rendered world.

The overworld residency policy retains terrain independently of simulation.
Native local visibility registration and conservative optical tile selection
have separate bounds. Preserve original indexed mesh traversal. Expand the
bounded native draw-pointer array before any producer writes to it; changing
the data pointer after model submission invalidates the sort input. A local
model is not a ready replacement for resident geometry merely because its
resource is registered. Bind resident materials through the native lighting
environment routine rather than introducing an arbitrary brightness gain.

The accepted fog method retains the authored mesh and extends its boundary,
preserving original height, material, UV density, blend and projection.
The delayed timing probe measures native and extension GPU costs independently.
Do not make fog head-relative or substitute a post-process overlay.

Keep the native world simulation paused in gear/item menus; continuing
tracked stereo rendering while paused remains an open integration issue.
The current candidate includes focused relative mouse routing to the lower
screen. Panel placement is stored independently from global stage alignment.
Windows audio-session scalar/mute persistence must not alter the native
game volume scale. Background controller input is supported for VR.

Build policy: use a single incremental staging package, verify imports and
hashes, run an isolated smoke test, then replace and launch the active
installation. Preserve saves, preferences, previous verified binaries and
an independent compatibility-test workload. Record exact source revisions,
build inputs and package hashes. An accepted binary is not necessarily
reproducible from an earlier published source checkpoint.

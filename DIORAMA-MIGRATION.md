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

# Yakuza Kenzan — Android Port (`arm64-v8a` / Vulkan)

An Android (`arm64-v8a`, API 29+) port of [`IvanBarbosaFilho/Yakuza-Kenzan-Recomp`](https://github.com/IvanBarbosaFilho/Yakuza-Kenzan-Recomp) (built on `ps3recomp`), targeting flagship Snapdragon / Adreno devices such as the **Samsung Galaxy S23** (Snapdragon 8 Gen 2 / Adreno 740).

> **Legal Notice:** This repository contains **source code and build tooling only**. It contains **no** copyrighted game data, `EBOOT.BIN`/`EBOOT.elf`, PS3 firmware modules (`.sprx`), lifted game C/C++ output, compiled `libInfamous2Game.so`, or prebuilt APKs. You must supply your own legally dumped copy of *Ryu ga Gotoku Kenzan!* and PS3 firmware modules to build and play.

---

## Features

- **Native AArch64 (`arm64-v8a`) recompilation** — split engine (`libmain.so`) + game module (`libInfamous2Game.so`) architecture, no runtime PS3 emulator.
- **Vulkan RSX backend** with **glslang 15.1.0** guest shader translation (HLSL → SPIR-V).
- **30 FPS target defaults** (`KZ_FPS=30`, 720p internal scale, vsync + flip semaphore enabled, rumble off, precise VP math).
- **Dual input support (simultaneous):**
  - **Physical Gamepads:** Bluetooth / USB controllers (DualSense, DualShock 4, Xbox, Backbone, GameSir, etc.) via SDL2 GameController.
  - **Multi-touch DualShock 3 overlay:** Left & Right analog sticks, D-Pad, `△`/`○`/`✕`/`□`, `L1`/`L2`/`L3`, `R1`/`R2`/`R3`, `SELECT`/`START`, `MENU` (triggers the in-game F2 overlay), and a `HIDE TOUCH` / `SHOW TOUCH` toggle pill.
- **In-app Setup & Diagnostics (`SetupActivity`):** Auto-detects `PS3_GAME/USRDIR`, supports optional All-Files Access for `/sdcard/Kenzan`, extracts bundled `EBOOT.elf` on launch, and includes a built-in **View Last Log** viewer (`last_run_err.txt` / `last_run_out.txt`).

---

## Summary of Android / Bionic / ARM64 Changes

### Engine & Port (`engine/`, `port/`, `tools/`)
- **`engine/runtime/game_module/ps3_module_data.c`**:
  - Uses default TLS (`__thread` without `initial-exec`) on `__ANDROID__` because Bionic's `dlopen` rejects large `initial-exec` static TLS blocks.
  - Provides `__attribute__((weak))` definitions for `PS3_MODULE_HVARS` on `__ANDROID__` so non-x86 builds have zero undefined SPU globals (`g_spu_float_rz`, `g_spu_get_wide`, `g_spu_rz_ops`, `g_spu_rz_bad`).
- **`engine/runtime/module/ps3_module_host.c`**: Guards glibc `static_tls_restart()` with `#ifndef __ANDROID__`.
- **`engine/libs/spurs/cellFiber.c`**: Implements cooperative PPU fibers using `pthread_mutex_t`/`pthread_cond_t` under `#elif defined(__ANDROID__)` (Bionic omits `getcontext`/`makecontext`/`swapcontext`/`setcontext`).
- **`engine/libs/input/cellPad.c`**: Adds JNI entry points `nativeSetTouchPadState(...)` and `nativeToggleOverlayMenu()`, and merges touch state with SDL2 physical gamepad input on Port 0 (`pad_android_merge_touch()`).
- **`engine/libs/video/rsx_vulkan_backend.c`**: Uses fullscreen `SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_SHOWN` sized via `SDL_GetCurrentDisplayMode()` on Android.
- **`engine/libs/video/rsx_draw_delta.inc`**: Uses `clock_gettime(CLOCK_MONOTONIC)` fallback for `dl_tsc()` on non-x86.
- **`engine/runtime/memory/vm_guard.c`**: Adds non-x86 stubs for the x86-64 fault decoder/handler.
- **`engine/libs/spurs/native_jobs/job208.c`, `job209.c`, `job210.c`**: Adds non-x86 declined stubs (inFAMOUS 2 AVX2 culling jobs).
- **`engine/runtime/spu/spu_channels.c`**: Uses ARM `yield` instead of `_mm_pause()` on ARM64/ARM; excludes Android from glibc `backtrace()`.
- **`engine/runtime/platform/win32_compat.c`**, **`engine/runtime/spu/spu_coherency.c`**, **`engine/runtime/ppu/ppu_loader.cpp`**, **`engine/runtime/ppu/ppu_fs.cpp`**: Excludes `__ANDROID__` from `pthread_setaffinity_np` and glibc `backtrace()`/`backtrace_symbols_fd()`.
- **`engine/CMakeLists.txt`**: Links `android` and `log` and exposes `SDL2::SDL2` + headers `PUBLIC` on Android.
- **`port/CMakeLists.txt`**: Builds `SHARED` library `libmain.so` with `-Wl,--export-dynamic` on Android.
- **`port/main.cpp`**: Includes `<SDL2/SDL_main.h>`, configures 30 FPS Kenzan env defaults, redirects `stdout`/`stderr` to `$KZ_ANDROID_LOG_DIR/last_run_{out,err}.txt`, and resolves `EBOOT.elf`.
- **`port/stubs.cpp`**: Guards `<execinfo.h>` and `<linux/perf_event.h>` with `!defined(__ANDROID__)`.
- **`tools/build_module.py`**: Adds `--host android` (`--ndk`, `--android-api`, `--engine-lib-dir`), ARMv8.2-A flags without `-ftls-model=initial-exec` or `-fno-plt`, and links `libInfamous2Game.so` against `-lmain -lc -lm -ldl` so Bionic resolves engine symbols via `DT_NEEDED`.

### Android App (`android-app/`)
- Pure Android SDK Java project (zero AndroidX dependencies), `compileSdk 35`, `minSdk 29`, `targetSdk 34`, `arm64-v8a` only, `useLegacyPackaging = true` (required so `dlopen` can load `libInfamous2Game.so` from `nativeLibraryDir`).
- `SetupActivity.java`: Storage detection, optional `MANAGE_EXTERNAL_STORAGE` grant for `/sdcard/Kenzan`, launch controls, and log viewer.
- `KenzanActivity.java`: Extends `org.libsdl.app.SDLActivity`, loads `c++_shared` / `SDL2` / `main`, extracts `assets/EBOOT.elf`, sets environment variables via `Os.setenv()` before `super.onCreate()`, enforces sticky immersive fullscreen + display cutout support, and overlays `TouchOverlayView`.
- `TouchOverlayView.java`: Full multi-touch pointer-ID-tracked DualShock 3 overlay matching `CELL_PAD_CTRL_*` bitmasks in `engine/libs/input/cellPad.h`.

---

## Building From Source

### Prerequisites
- Linux x86_64 host (or WSL2) with CMake 3.20+, Ninja, Python 3.12+ (`capstone`, `pyelftools`, `pycryptodome`, `pyyaml`)
- **Android NDK r27d** (`27.3.13750724`) and Android SDK (`platforms/android-35`, `build-tools/35.0.0`)
- **JDK 21** and **Gradle 8.8**
- **SDL2 `release-2.30.10`** cross-compiled & installed for `arm64-v8a` API 29 (`c++_shared`)
- **glslang `15.1.0`** cross-compiled & installed for `arm64-v8a` API 29 (`c++_shared`)

### 1. Decrypt & Lift Your Own Game Dump
Keep all game/firmware files outside the repository:
1. Unwrap `EBOOT.BIN` → `EBOOT.elf` using `engine/tools/unfself.py`.
2. Decrypt your retail `.sprx` modules (`liblv2`, `libsysmodule`, `libsre`, `pxd_shader_ps3.ppu`, and `mng_*_ps3_release_masspro.ppu`) to `.prx` ELFs.
3. Lift `EBOOT.elf` (with `PPU_DETOUR_CAVES=0xbf0000-0xc10000` and `--code-end 0xc10000` for English-patched/code-cave EBOOTs, or `--code-end 0xb2f730` for unpatched JP, plus `--nonvolatile-locals`), then run `tools/fix_r1_return.py` and `tools/check_jumptables.py`. Also lift embedded SPU ELFs, firmware PRXs, and minigame PRXs into `<PORT_LIFT>` (`recompiled/`, `spu/`, `lle/`, `lle_spu/`).

### 2. Build `libmain.so`
```bash
cmake -S port -B build/engine-android -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-29 \
  -DANDROID_STL=c++_shared \
  -DCMAKE_BUILD_TYPE=Release \
  -DSDL2_DIR="$SDL2_INSTALL/lib/cmake/SDL2" \
  -Dglslang_DIR="$GLSLANG_INSTALL/lib/cmake/glslang" \
  -DPS3RECOMP_DIR="$(pwd)/engine" \
  -DPS3RECOMP_RSX_VULKAN=ON \
  -DPS3RECOMP_REQUIRE_GUEST_PROGRAMS=ON \
  -DPS3RECOMP_BUILD_TESTS=OFF \
  -DPS3RECOMP_RL_ACHIEVEMENTS=OFF \
  -DPS3RECOMP_VULKAN_INCLUDE_DIR="$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include"

cmake --build build/engine-android --target main -j "$(nproc)"
```

### 3. Build `libInfamous2Game.so`
```bash
python3 -I tools/build_module.py \
  --host android \
  --ndk "$ANDROID_NDK" \
  --android-api 29 \
  --engine-lib-dir "$(pwd)/build/engine-android" \
  --port "$PORT_LIFT" \
  --engine "$(pwd)/engine" \
  --out build/module-android \
  --dll-dir build/module-android \
  --jobs 4
```
*(Compiling all 6 large `ppu_recomp_*.cpp` chunks at `-O2` requires ~15 GB RAM and takes substantial CPU time.)*

### 4. Stage Files & Build APK
Copy into `android-app/app/src/main/` (all ignored by `.gitignore`):
- `java/org/libsdl/app/*.java` from SDL2 `android-project/app/src/main/java/org/libsdl/app/`
- `jniLibs/arm64-v8a/`: `libSDL2.so`, `libc++_shared.so`, `libmain.so`, `libInfamous2Game.so` (optionally stripped with `llvm-strip --strip-unneeded`)
- `assets/EBOOT.elf` (your unwrapped `EBOOT.elf`)

Create `android-app/local.properties` with `sdk.dir=/path/to/android-sdk`, then build:
```bash
gradle -p android-app assembleDebug --no-daemon
```
Output: `android-app/app/build/outputs/apk/debug/app-debug.apk`.

---

## On-Device Setup (Galaxy S23 / Android 10+)

1. Install the built APK.
2. Copy your dumped `PS3_GAME` folder to either:
   - `/sdcard/Android/data/com.kenzanrecomp.android/files/game/PS3_GAME` (no extra permission needed), **or**
   - `/sdcard/Kenzan/PS3_GAME` (tap **Grant All-Files Access** on the setup screen first).
3. Launch the app. Pair any Bluetooth/USB controller or use the on-screen multi-touch DualShock 3 controls (`HIDE TOUCH` / `SHOW TOUCH` at top-right, `MENU` at top-center for the in-game F2 overlay).
4. If troubleshooting first boot, tap **View Last Log** in the launcher or inspect:
   `/sdcard/Android/data/com.kenzanrecomp.android/files/logs/last_run_err.txt`

---

## Credits

- Upstream PC port & lifter: [`IvanBarbosaFilho/Yakuza-Kenzan-Recomp`](https://github.com/IvanBarbosaFilho/Yakuza-Kenzan-Recomp)
- Static recompilation engine: `ps3recomp`
- Windowing, audio & controller layer: [SDL2](https://www.libsdl.org/)
- Guest shader translation: [glslang](https://github.com/KhronosGroup/glslang)
- See [`LICENSE`](LICENSE) and [`README.md`](README.md) for upstream licensing and credits.

---

## Status Note

Cross-compilation (`libmain.so`, `libInfamous2Game.so`), AArch64 ELF/`DT_NEEDED`/dynamic symbol verification (0 missing strong/weak symbols, no `STATIC_TLS`), DEX packaging, and APK v2 signing have been verified. On-device runtime testing on a physical Galaxy S23 (Adreno 740) is tracked as community testing — please open an issue with your `last_run_err.txt` if you encounter device-specific Vulkan or driver issues.

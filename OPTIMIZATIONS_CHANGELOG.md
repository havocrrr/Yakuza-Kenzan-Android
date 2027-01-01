# Yakuza Kenzan! Android Port — Performance & Stability Optimizations (v43t)

All changes verified on Samsung Galaxy S23 (`SM-S911B`, Snapdragon 8 Gen 2, Adreno 740, `arm64-v8a`, Android 16) with `SVE_COUNT=0` across all `.so` libraries and zero visual/audio/save regressions.

## Key Optimizations Included
1. **Sofdec `.sfd` Fast ARM64 NEON Video SPU Math (`engine/runtime/spu/spu_helpers.h`, `port/spu_jobs/kz_gion_jobs_register.c`)**
   - Opt-in `#if defined(SPU_FAST_NEON_VIDEO) && SPU_FAST_NEON_VIDEO` (gated on `defined(__ARM_NEON)`) replacing 45-instruction float64 TwoSum software FMA and scalar int<->float bit-packing with native 1-instruction NEON (`vfmaq_f32`, `vcvtq_*`).
   - Added Image 3 (`CFTPS3SPU`) SPURS resume stubs (`kz_img3_resume_0000B078`, `kz_img3_resume_0000B0B8`).
   - Shrinks `MPVPS3SPU` (`000208C8`) `80.9 KB -> 7.6 KB` (10.6x) and `CFTPS3SPU` (`00008760`) `134.9 KB -> 7.8 KB` (17.3x); raises `.sfd` playback from `22.0 FPS -> 31.5-33.3 FPS`.
2. **Pre-Sized Android Vulkan Arenas & Doubled Vertex Cache (`engine/libs/video/rsx_vulkan_backend.c`, `engine/libs/video/rsx_draw_engine.c`)**
   - Raised Android Vulkan arena floors/caps: vertex `24->32 MB` (cap `32->48 MB`), index `8->16 MB` (cap `16->24 MB`).
   - Doubled Android `ENG_VC_SIZE` (`262144u -> 524288u`, `393,216` entries) — eliminates mid-frame arena overflows and `[kz-flush]` stalls.
3. **ARM64 NEON VMX & SPU Fast-Path + Lifted SPU Jobs (`engine/runtime/ppu/ppu_vmx_neon.h`, `engine/runtime/spu/`, `port/spu_jobs/`)**
   - Native ARM64 NEON VMX vector ops (`-DPPU_VMX_NEON=1`), `SPU_LS_FASTPATH=1`, and lifted Gion SPURS jobs (`kz_job_1018B400`, `kz_job_1018EB80`, `kz_job_1018F480`).
4. **Android Runtime, Allocator & PGO Tooling (`engine/runtime/kz_android_perf.*`, `port/main.cpp`, `engine/libs/video/vk_overlay*`)**
   - `MADV_HUGEPAGE`, Scudo `M_DECAY_TIME=1`, Balanced/Aggressive size culling (`g_kz_size_cull_mode`), runtime Turnip toggle, and session-safe timestamped multi-area PGO auto-dump hooks (`45s..1800s`).
5. **Android App Shell & UI/Touch/Save Fixes (`android-app/.../*.java`)**
   - Updated `KenzanActivity.java`, `OverlayConfig.java`, `SetupActivity.java`, and `TouchOverlayView.java` with touch overlay improvements and save-path fixes.

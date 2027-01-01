#include <time.h>
#include "../engine/runtime/kz_android_perf.h"
/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows, macOS and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"
#include "ps3emu/ps3_ftrace.h"   /* PS3_FTRACE: present spans */
#include "ps3emu/ps3_toggles.h"  /* PS3_TOGGLE_FILE: knobs switched while the game runs */
#ifdef __ANDROID__
#include <sys/resource.h>
#endif
static volatile unsigned long long s_kz_drain_ns = 0;
static volatile unsigned long long s_kz_pres_ns = 0;
static volatile unsigned long long s_kz_kickw_ns = 0;
extern "C" unsigned long long kz_android_drain_ns(void) { return __atomic_load_n(&s_kz_drain_ns, __ATOMIC_RELAXED); }
extern "C" unsigned long long kz_android_pres_ns(void) { return __atomic_load_n(&s_kz_pres_ns, __ATOMIC_RELAXED); }
extern "C" unsigned long long kz_android_kickw_ns(void) { return __atomic_load_n(&s_kz_kickw_ns, __ATOMIC_RELAXED); }
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
/* macos_host.m: App Nap off for the run; USER_INTERACTIVE QoS with PS3_QOS=1. */
extern "C" void infamous2_host_begin_activity(void);
extern "C" int  infamous2_host_qos_enabled(void);
extern "C" void infamous2_host_qos_self(void);
#else
static inline void infamous2_host_begin_activity(void) {}
static inline int  infamous2_host_qos_enabled(void) { return 0; }
static inline void infamous2_host_qos_self(void) {}
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/mman.h>   /* the guest window (guest_vm_map_flat) */
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void infamous2_apply_patches(const char* elf_path);   /* game_patches.cpp: PS3_PATCHES */
void infamous2_apply_aspect(const char* elf_path);    /* game_patches.cpp: PS3_ASPECT (hor+) */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
void     cellGame_init_from_paramsfo(const char* sfo_path);  /* libs/system/cellGame.c */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);
/* toolkit ppu_loader.cpp (ppu-mem): the guest window's reservation, the hot ranges in large pages
 * with PS3_LARGE_PAGES; a toolkit without it links ppu_vm_reserve_plain below (the old one). */
uint8_t* ppu_vm_reserve(uint64_t size);

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
unsigned cellGcm_flip_request_count(void);
int      cellGcm_drain_sema_blocked(void);
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* D3D12 on Windows, Metal on Apple, and the null backend's headless software
 * path anywhere else -- the same selection runtime/host/host_posix.c and the
 * toolkit's boot harness make. All three expose the same three entry points,
 * so the frame clock below is backend-agnostic. */
#if defined(PS3RECOMP_RSX_VULKAN) && !defined(__APPLE__)
/* Vulkan when the toolkit is built with it (-DPS3RECOMP_RSX_VULKAN=ON), ahead
 * of D3D12: it is the backend that runs the shared draw engine, where the
 * inFAMOUS 2 render fixes live (the D3D12 backend drives the older live_draw
 * path and shows this title black). */
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#elif defined(_WIN32)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: a host thread calls cellGcmTickVBlank/TickFlip, which invoke the
 * handlers the guest registered, and drains the GCM FIFO. Without this the
 * title initialises, registers its handlers and then waits forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

/* GCM_FLIP_IMMEDIATE=1: complete the flip when the frame is presented instead
 * of on the next 16 ms vblank tick. The title waits on the flip before it
 * starts the next frame, and on a frame that takes ~70 ms the tick costs it
 * ~8 ms on average for nothing. */
static int g_flip_immediate = 0;

#if defined(__APPLE__)
/* PS3RECOMP_METAL_FPS=1: the window title shows display and guest FPS. */
extern "C" void rsx_metal_backend_note_guest_frame(void);
#endif

/* game_clock.c: PS3_GCLOCK_LOG (the game's own frame clock, per frame). */
extern "C" void infamous2_gclock_frame(void);
/* Toolkit sys_timer.c: PS3_TB_SCALE, the guest timebase's rate in percent.
 * Weak: a toolkit without the knob links, and the toggle does nothing. */
#if defined(_MSC_VER)
extern "C" volatile int ps3_tb_scale_pct;
#else
extern "C" __attribute__((weak)) volatile int ps3_tb_scale_pct;
#endif

/* v39: Live game-side PPU shadow-range (both +srange frustum & -srange shadow-caster stage mesh culler)
 * and WandererManager ambient pedestrian crowd-cap + active-radius patches (value-guarded at boot).
 * - Shadow frustum range: 0x00B39BF0 (be32 float, original +64.0f = 0x42800000) -> +KZ_SHADOW_RANGE (default 32.0m).
 * - Shadow-caster CPU stage-mesh culler: 0x00B39BC0 (be32 float, original -64.0f = 0xC2800000) -> -KZ_SHADOW_RANGE.
 *   Used strictly in func_001124A4 (shadow-caster pass; immediately restores g_cull_ctx+0xC) & func_0011352C (100% sky-safe).
 * - Ambient pedestrian crowd cap: virtual hook on func_003C1FEC (WandererManager::update, vtable 0x102EF890),
 *   setting this+0x1D8 (max_wanderers) and scaling 0x00B49830/0x00B49828 active/despawn sphere radius live. */
#include "ps3emu/ps3_settings.h"

static inline uint32_t kz_vm_r32(uint32_t ea) {
    uint32_t v = 0;
    memcpy(&v, vm_base + ea, 4);
    return __builtin_bswap32(v);
}
static inline void kz_vm_w32(uint32_t ea, uint32_t v) {
    uint32_t be = __builtin_bswap32(v);
    __atomic_store_n((uint32_t*)(vm_base + ea), be, __ATOMIC_RELEASE);
}
static inline uint32_t kz_f32_to_u32(float f) {
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    return u;
}

static inline float kz_u32_to_f32(uint32_t u) {
    float f = 0.0f;
    memcpy(&f, &u, 4);
    return f;
}

static int s_kz_shadow_pos_ok = 0;
static int s_kz_shadow_neg_ok = 0;
static int s_kz_wrad_ok = 0;

/* v43: Live sky-safe per-prop stage mesh cull distance (meters; 0 = Vanilla Off, default 55m).
 * Exported so libInfamous2Game.so can read it live via dlsym(RTLD_DEFAULT, "g_kz_prop_cull_dist"). */
extern "C" __attribute__((visibility("default"))) volatile float g_kz_prop_cull_dist = 55.0f;

/* v43l: Live size-biased per-mesh stage culling (0 = Off, 1 = Gentle [default], 2 = Balanced, 3 = Aggressive).
 * Trims tiny distant clutter meshes while keeping 5m+ structures at full KZ_PROP_DIST. */
extern "C" __attribute__((visibility("default"))) volatile int32_t g_kz_size_cull_mode = 1;

static int kz_size_cull_apply(const char* val) {
    int32_t m = (val && val[0]) ? (int32_t)atoi(val) : 1;
    if (m < 0) m = 0;
    if (m > 3) m = 3;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", (int)m);
    setenv("KZ_SIZE_CULL", buf, 1);
    __atomic_store_n(&g_kz_size_cull_mode, m, __ATOMIC_RELEASE);
    fprintf(stderr, "[kz_ppu_patch] size_cull_mode=%d (%s)\n", (int)m,
            m == 0 ? "Off" : (m == 1 ? "Gentle" : (m == 2 ? "Balanced" : "Aggressive")));
    return 0;
}

static int kz_prop_dist_apply(const char* val) {
    float d = (val && val[0]) ? (float)atof(val) : 55.0f;
    if (d <= 0.5f) {
        d = 0.0f;
        setenv("KZ_PROP_DIST", "0", 1);
    } else {
        if (d < 20.0f) d = 20.0f;
        if (d > 200.0f) d = 200.0f;
        char buf[16];
        snprintf(buf, sizeof(buf), "%.0f", d);
        setenv("KZ_PROP_DIST", buf, 1);
    }
    __atomic_store_n((uint32_t*)&g_kz_prop_cull_dist, kz_f32_to_u32(d), __ATOMIC_RELEASE);
    fprintf(stderr, "[kz_ppu_patch] prop_cull_dist=%.1fm (sky-safe)\n", d);
    return 0;
}

static float kz_radius_for_crowd_cap(uint32_t cap) {
    if (cap >= 182u) return 32.0f; /* Vanilla */
    if (cap >= 28u)  return 24.0f; /* High (32) */
    if (cap >= 18u)  return 22.0f; /* Medium (20) */
    if (cap >= 10u)  return 20.0f; /* Low (12, v38 verified) */
    return 16.0f;                  /* Minimal (6) */
}

static void kz_write_wanderer_radius(float wrad) {
    if (!vm_base || !s_kz_wrad_ok) return;
    if (wrad < 10.0f) wrad = 10.0f;
    if (wrad > 32.0f) wrad = 32.0f;
    const float wrad_alt = wrad * 0.875f; /* preserve 28/32 ratio */
    kz_vm_w32(0x00B49830u, kz_f32_to_u32(wrad));
    kz_vm_w32(0x00B49828u, kz_f32_to_u32(wrad_alt));
    fprintf(stderr, "[kz_ppu_patch] wanderer_radius 0x00B49830/28 -> %.1fm/%.1fm\n", wrad, wrad_alt);
}

static int kz_shadow_range_apply(const char* val) {
    if (!vm_base || (!s_kz_shadow_pos_ok && !s_kz_shadow_neg_ok)) return 0;
    float srange = (val && val[0]) ? (float)atof(val) : 32.0f;
    if (srange < 8.0f) srange = 8.0f;
    if (srange > 64.0f) srange = 64.0f;
    if (s_kz_shadow_pos_ok) kz_vm_w32(0x00B39BF0u, kz_f32_to_u32(srange));
    if (s_kz_shadow_neg_ok) kz_vm_w32(0x00B39BC0u, kz_f32_to_u32(-srange));
    fprintf(stderr, "[kz_ppu_patch] shadow_range live: 0x00B39BF0=+%.1fm (ok=%d), 0x00B39BC0=-%.1fm (ok=%d)\n",
            srange, s_kz_shadow_pos_ok, srange, s_kz_shadow_neg_ok);
    return 1;
}

static void kz_preload_overlay_kz_vars(void) {
    const char* p = getenv("PS3_OVERLAY_INI");
    if (!p || !p[0]) return;
    FILE* f = fopen(p, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char* s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == '#' || *s == ';' || *s == '[' || !*s || *s == '\n' || *s == '\r') continue;
        char* eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = s; char* v = eq + 1;
        for (char* e = eq - 1; e >= k && (*e == ' ' || *e == '\t'); e--) *e = 0;
        while (*v == ' ' || *v == '\t') v++;
        char* ve = v + strlen(v);
        while (ve > v && (ve[-1] == '\n' || ve[-1] == '\r' || ve[-1] == ' ' || ve[-1] == '\t')) *--ve = 0;
        if (!strcmp(k, "KZ_SHADOW_RANGE") || !strcmp(k, "KZ_CROWD_CAP") || !strcmp(k, "KZ_WANDERER_RADIUS") || !strcmp(k, "KZ_AUDIO_LITTLE") || !strcmp(k, "KZ_PROP_DIST") || !strcmp(k, "KZ_SIZE_CULL")) {
            if (!getenv(k) && v[0]) {
                setenv(k, v, 0);
                fprintf(stderr, "[kz_ppu_patch] loaded from overlay.ini: %s=%s\n", k, v);
            }
        } else if ((!strcmp(k, "PS3RECOMP_VK_PIPE_ASYNC") || !strcmp(k, "KZ_TURNIP") || !strcmp(k, "KZ_TURNIP_TURBO")) && v[0]) {
            const char* low4g_t = getenv("KZ_LOW_MEM_4GB");
            if (low4g_t && low4g_t[0] == '1' && (!strcmp(k, "KZ_TURNIP") || !strcmp(k, "KZ_TURNIP_TURBO"))) {
                setenv(k, "0", 1);
                fprintf(stderr, "[kz_ppu_patch] 4GB Lite: forcing %s=0 (stock Vulkan)\n", k);
            } else {
                setenv(k, v, 1);
                fprintf(stderr, "[kz_ppu_patch] loaded from overlay.ini: %s=%s\n", k, v);
            }
        }
    }
    fclose(f);
}

static void kz_apply_ppu_draw_patches(void) {
    if (!vm_base) return;
    kz_preload_overlay_kz_vars();

    /* 1. Shadow range: value-guard both +64.0f (0x00B39BF0) and -64.0f (0x00B39BC0) at boot. */
    const uint32_t orig_pos = kz_vm_r32(0x00B39BF0u);
    const uint32_t orig_neg = kz_vm_r32(0x00B39BC0u);
    s_kz_shadow_pos_ok = (orig_pos == 0x42800000u) ? 1 : 0;
    s_kz_shadow_neg_ok = (orig_neg == 0xC2800000u) ? 1 : 0;
    if (!s_kz_shadow_pos_ok)
        fprintf(stderr, "[kz_ppu_patch] shadow_range +64 skipped (0x00B39BF0=0x%08X != 0x42800000)\n", orig_pos);
    if (!s_kz_shadow_neg_ok)
        fprintf(stderr, "[kz_ppu_patch] shadow_caster -64 skipped (0x00B39BC0=0x%08X != 0xC2800000)\n", orig_neg);
    if (s_kz_shadow_pos_ok || s_kz_shadow_neg_ok) {
        ps3_setting_register("KZ_SHADOW_RANGE", kz_shadow_range_apply);
        const char* se = getenv("KZ_SHADOW_RANGE");
        kz_shadow_range_apply((se && se[0]) ? se : "32");
    }

    /* v42: live-switchable Audio mixer LITTLE-core offload (default On = 1). */
    ps3_setting_register("KZ_AUDIO_LITTLE", [](const char* val) -> int {
        int on = (val && val[0]) ? (atoi(val) != 0) : 0;
        setenv("KZ_AUDIO_LITTLE", on ? "1" : "0", 1);
        kz_perf_set_audio_little(on);
        return 0;
    });
    { const char* ae = getenv("KZ_AUDIO_LITTLE");
      kz_perf_set_audio_little((ae && ae[0]) ? (atoi(ae) != 0) : 0); }

    /* v43: live-switchable sky-safe per-prop draw distance (default 55m). */
    ps3_setting_register("KZ_PROP_DIST", kz_prop_dist_apply);
    { const char* pe = getenv("KZ_PROP_DIST");
      kz_prop_dist_apply((pe && pe[0]) ? pe : "55"); }
    ps3_setting_register("KZ_SIZE_CULL", kz_size_cull_apply);
    { const char* se = getenv("KZ_SIZE_CULL");
      kz_size_cull_apply((se && se[0]) ? se : "1"); }

    /* 2. v38/v39: WandererManager active/despawn sphere radius (sky-safe, ambient Wanderers only). */
    const uint32_t orig32 = kz_vm_r32(0x00B49830u);
    const uint32_t orig28 = kz_vm_r32(0x00B49828u);
    s_kz_wrad_ok = (orig32 == 0x42000000u && orig28 == 0x41E00000u) ? 1 : 0;
    if (s_kz_wrad_ok) {
        const char* we = getenv("KZ_WANDERER_RADIUS");
        const char* ce = getenv("KZ_CROWD_CAP");
        int cap = (ce && ce[0]) ? atoi(ce) : 12;
        if (cap < 0) cap = 0;
        if (cap > 190) cap = 190;
        float wrad = (we && we[0]) ? (float)atof(we) : kz_radius_for_crowd_cap((uint32_t)cap);
        kz_write_wanderer_radius(wrad);
    } else {
        fprintf(stderr, "[kz_ppu_patch] wanderer_radius skipped (0x00B49830=0x%08X 0x00B49828=0x%08X)\n",
                orig32, orig28);
    }
}

static void present_guest_frame(void)
{
    infamous2_gclock_frame();
    const uint64_t ft_t0 = PS3_FT_ON() ? ps3_ft_now() : 0;
    rsx_backend_present();
    if (ft_t0) ps3_ft_span(PS3_FT_PRESENT, 0, 0, 0, ft_t0, ps3_ft_now());
#if defined(__APPLE__)
    rsx_metal_backend_note_guest_frame();
#endif
    if (g_flip_immediate) cellGcmTickFlip();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

/* cellSysutil.c: the in-game menu's Quit game (REQUEST_EXITGAME, then exit 0). */
extern "C" void ps3_host_quit(const char* why);
/* cellGcmSys.c: the frame clock's idle wait, woken early by a FIFO kick. */
extern "C" void cellGcm_fifo_kick_wait(unsigned ms);
#ifdef PORT_PGO_GEN
extern "C" int __llvm_profile_write_file(void);   /* compiler-rt profile runtime */
extern "C" void __llvm_profile_set_filename(const char*);
#endif
/* The game module (slim split, 2026-11-14): the lifted code is a DLL / .so the engine binds at the
 * start of main (ps3emu/ps3_module.h); PGO training instruments the module, not the engine. */
#include "ps3emu/ps3_module.h"

extern "C" void ppu_register_function(uint64_t addr, void (*fn)(ppu_context*));
static void (*s_kz_orig_crowd_update)(ppu_context*) = nullptr;
static uint32_t s_kz_crowd_cap = 12u;
static uint32_t s_kz_crowd_last_logged_max = 0xFFFFFFFFu;
static int s_kz_crowd_hook_armed = 0;
static int s_kz_crowd_despawn_frames = 0;

static void kz_write_wanderer_radius_raw(float r32, float r28) {
    if (!vm_base || !s_kz_wrad_ok) return;
    kz_vm_w32(0x00B49830u, kz_f32_to_u32(r32));
    kz_vm_w32(0x00B49828u, kz_f32_to_u32(r28));
}

static int kz_crowd_cap_apply(const char* val) {
    if (!s_kz_crowd_hook_armed) return 0;
    int cap = (val && val[0]) ? atoi(val) : 12;
    if (cap < 0) cap = 0;
    if (cap > 190) cap = 190;
    const uint32_t old_cap = __atomic_exchange_n(&s_kz_crowd_cap, (uint32_t)cap, __ATOMIC_ACQ_REL);
    const uint32_t target_max = (cap >= 182) ? 190u : (uint32_t)(cap + 8);
    if ((uint32_t)cap < old_cap && s_kz_wrad_ok) {
        /* v40: Instant despawn pulse -- func_003BCFAC despawns ambient Wanderers beyond (g_wanderer_radius + 2.5m),
         * with zero divisions on radius. Setting -2.4f yields a 0.1m sphere so excess already-spawned street NPCs
         * cleanly despawn via the game's native path; kz_crowd_update_hook restores the preset radius once cur <= cap. */
        kz_write_wanderer_radius_raw(-2.4f, -2.4f);
        __atomic_store_n(&s_kz_crowd_despawn_frames, 20, __ATOMIC_RELEASE);
        fprintf(stderr, "[kz_ppu_patch] WandererManager live cap=%d (max_wanderers=%u, despawn pulse armed)\n",
                cap, target_max);
    } else {
        __atomic_store_n(&s_kz_crowd_despawn_frames, 0, __ATOMIC_RELEASE);
        kz_write_wanderer_radius(kz_radius_for_crowd_cap((uint32_t)cap));
        fprintf(stderr, "[kz_ppu_patch] WandererManager live cap=%d (max_wanderers=%u)\n", cap, target_max);
    }
    return 1;
}

/* v38/v39/v40: Verified WandererManager::update() hook (0x003C1FEC, vtable 0x102EF890 + 0x0C).
 * - func_003C0D28 (ctor) sets this+0x1D8 = 0xBE (190, max_wanderers) and this+0x1DC = 0 (cur_wanderers).
 * - func_003C29DC (spawner) computes avail = clamp(max_wanderers - cur_wanderers - 8, 0, 30).
 * - func_003BDEF8 (allocator) spawns 0x520B "Wanderer" (0x1009BD78) street pedestrians only when cur < max.
 * Setting this+0x1D8 to target_max supports live raising & lowering; despawn pulse clears excess NPCs immediately. */
static void kz_crowd_update_hook(ppu_context* ctx) {
    if (vm_base && ctx) {
        const uint32_t this_ea = (uint32_t)ctx->gpr[3];
        if (this_ea >= 0x00010000u && this_ea < 0xC0000000u && (this_ea & 3u) == 0u) {
            const uint32_t vt = kz_vm_r32(this_ea);
            if (vt == 0x102EF890u) {
                const uint32_t cap = __atomic_load_n(&s_kz_crowd_cap, __ATOMIC_ACQUIRE);
                const uint32_t target_max = (cap >= 182u) ? 190u : (cap + 8u);
                const uint32_t orig_max = kz_vm_r32(this_ea + 0x1D8u);
                if (orig_max != target_max && orig_max <= 256u) {
                    const uint32_t cur = kz_vm_r32(this_ea + 0x1DCu);
                    kz_vm_w32(this_ea + 0x1D8u, target_max);
                    if (s_kz_crowd_last_logged_max != target_max) {
                        s_kz_crowd_last_logged_max = target_max;
                        fprintf(stderr, "[kz_ppu_patch] WandererManager updated: this=0x%08X max %u -> %u (cap=%u, cur=%u)\n",
                                this_ea, orig_max, target_max, cap, cur);
                    }
                }
                const int df = __atomic_load_n(&s_kz_crowd_despawn_frames, __ATOMIC_ACQUIRE);
                if (__builtin_expect(df > 0, 0)) {
                    const uint32_t cur = kz_vm_r32(this_ea + 0x1DCu);
                    if (cur <= cap || df <= 1) {
                        __atomic_store_n(&s_kz_crowd_despawn_frames, 0, __ATOMIC_RELEASE);
                        const float wrad = kz_radius_for_crowd_cap(cap);
                        kz_write_wanderer_radius(wrad);
                        fprintf(stderr, "[kz_ppu_patch] WandererManager despawn pulse complete: cur=%u cap=%u -> radius=%.1fm\n",
                                cur, cap, wrad);
                    } else {
                        __atomic_store_n(&s_kz_crowd_despawn_frames, df - 1, __ATOMIC_RELEASE);
                    }
                }
            }
        }
    }
    if (s_kz_orig_crowd_update) s_kz_orig_crowd_update(ctx);
}

static void kz_install_crowd_cap_hook(void) {
    const char* ce = getenv("KZ_CROWD_CAP");
    int cap = (ce && ce[0]) ? atoi(ce) : 12;
    if (cap < 0) cap = 0;
    if (cap > 190) cap = 190;
    if (!function_table || !function_table_count) {
        fprintf(stderr, "[kz_ppu_patch] crowd_cap skipped (no module function_table)\n");
        return;
    }
    const uint64_t n = function_table_count;
    for (uint64_t i = 0; i < n; i++) {
        if (function_table[i].addr == 0x003C1FECULL && function_table[i].func) {
            s_kz_orig_crowd_update = (void (*)(ppu_context*))function_table[i].func;
            __atomic_store_n(&s_kz_crowd_cap, (uint32_t)cap, __ATOMIC_RELEASE);
            ppu_register_function(0x003C1FECULL, kz_crowd_update_hook);
            s_kz_crowd_hook_armed = 1;
            ps3_setting_register("KZ_CROWD_CAP", kz_crowd_cap_apply);
            const uint32_t target_max = (cap >= 182) ? 190u : (uint32_t)(cap + 8);
            fprintf(stderr, "[kz_ppu_patch] WandererManager live hook armed: cap=%d (max_wanderers=%u, hook 0x003C1FEC)\n",
                    cap, target_max);
            return;
        }
    }
    fprintf(stderr, "[kz_ppu_patch] crowd_cap skipped (0x003C1FEC not found in function_table)\n");
}

static DWORD WINAPI frame_clock(LPVOID)
{
    /* PS3_QOS=1: this thread walks the FIFO, encodes the draws and presents --
     * half of every frame. It starts at QOS_CLASS_DEFAULT like any pthread. */
    infamous2_host_qos_self();
#ifdef __ANDROID__
    setpriority(PRIO_PROCESS, 0, -4);
#endif
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = "ps3recomp";

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");

    /* Pacing knobs (see tools/profile_run.sh for the A/B that sets them). */
    { const char* e = getenv("GCM_FLIP_IMMEDIATE"); g_flip_immediate = e ? atoi(e) : 0; }
    int sema_fast_poll = 0;
    { const char* e = getenv("GCM_SEMA_FASTPOLL"); sema_fast_poll = e ? atoi(e) : 0; }
    /* PS3_FRAMECLOCK_US=<us>: the sleep between two passes of this loop.
     * The FIFO has no doorbell: a put the guest writes, a flip it asks for,
     * waits here until the next pass, so this is also the latency of every
     * one of those. It was a fixed 4 ms; in the New Marais walk the RSX
     * thread sat idle ~4 ms after each flip request; 1 ms gave +2..+5% fps
     * (live A/B 2026-10-22, each stretch against its neighbours; 35.9 vs
     * 33.8 fps over the whole window, mean frame 27.8 vs 29.6 ms).
     * Default 1000; 4000 is the old pacing. Read live (PS3_TOGGLE_FILE). */
    int clock_us_env = 1000;
    { const char* e = getenv("PS3_FRAMECLOCK_US"); if (e && atoi(e) > 0) clock_us_env = atoi(e); }
    /* PS3_HOT_QOS=1: this thread walks the FIFO and encodes every draw; keep
     * it on a performance core alongside the SPU threads (lv2_register.c). */
    { const char* e = getenv("PS3_HOT_QOS");
      if (e && atoi(e)) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); }

    /* PS3_TB_SCALE=<percent>: the guest timebase runs at that rate (toolkit
     * sys_timer.c). inFAMOUS 2 takes its frame delta from mftb, so 33 makes
     * it step its simulation as if it ran at 3x the frame rate (slowed down
     * in wall time): a frame-rate-dependence check that does not need a fast
     * machine. Default 100. Read live here (PS3_TOGGLE_FILE). */
    int tb_scale_env = 100;
    { const char* e = getenv("PS3_TB_SCALE"); if (e && atoi(e) > 0) tb_scale_env = atoi(e); }

    ULONGLONG next_tick = GetTickCount64();
    /* (Kenzan) KZ_VBLANK_HZ=<hz>: the vblank tick from a microsecond clock at that rate (the 120 FPS
     * patch wants 120 Hz; 8 ms steps would be 125 Hz and the game 4% fast). Unset: the 16 ms tick. */
    long long vb_period_us = 0, vb_next_us = 0;
    { const char* e = getenv("KZ_VBLANK_HZ"); const int hz = e ? atoi(e) : 0;
      if (hz >= 30 && hz <= 480) { vb_period_us = (1000000LL + hz / 2) / hz;
          fprintf(stderr, "[frameclock] vblank at %d Hz (%lld us)\n", hz, vb_period_us); } }
    struct timespec vb_ts;

    for (;;) {
        /* GCM_SEMA_FASTPOLL=1: while the drain is parked on a semaphore acquire
         * (the SPU lighting label), re-check every 1 ms instead of every 4. */
        {   int us = ps3_toggle_get("PS3_FRAMECLOCK_US", clock_us_env);
            if (us <= 0) us = clock_us_env;
            #ifdef __ANDROID__
            { static int s_rn = 0; if (!s_rn) { s_rn = 1; pthread_setname_np(pthread_self(), "rsx_drain"); kz_perf_pin_render_core("rsx_drain"); } }
#endif
            if (sema_fast_poll && cellGcm_drain_sema_blocked() && us > 1000) us = 1000;
#if defined(_WIN32) || defined(__ANDROID__)
            /* Wake immediately on FIFO put/semaphore/flip instead of sleeping 1-4ms. */
            { const uint64_t _w0 = ps3_ft_now(); cellGcm_fifo_kick_wait((unsigned)((us + 999) / 1000)); __atomic_add_fetch(&s_kz_kickw_ns, ps3_ft_now() - _w0, __ATOMIC_RELAXED); }
#else
            usleep((useconds_t)us);
#endif
        }
        ULONGLONG now = GetTickCount64();
        /* PS3_TOGGLE_FILE=<path>: re-read every 250 ms when it changed, so an
         * A/B flips a knob inside one run (tools/ab_live.sh). Without the
         * variable this is one predictable branch. */
        ps3_toggles_poll();

        {   const int tb = ps3_toggle_get("PS3_TB_SCALE", tb_scale_env);
            if (&ps3_tb_scale_pct && tb > 0 && tb != ps3_tb_scale_pct) ps3_tb_scale_pct = tb; }

        long long vb_now_us = 0;
        if (vb_period_us) { clock_gettime(CLOCK_MONOTONIC, &vb_ts); vb_now_us = (long long)vb_ts.tv_sec * 1000000LL + vb_ts.tv_nsec / 1000;
                            if (!vb_next_us) vb_next_us = vb_now_us; }
        int fired = 0;
        while ((vb_period_us ? (vb_now_us - vb_next_us >= 0) : ((long long)(now - next_tick) >= 0)) && fired < 240) {
            cellGcmTickVBlank();
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                const uint64_t _p0 = ps3_ft_now();
                present_guest_frame();
                const uint64_t _p1 = ps3_ft_now();
                __atomic_add_fetch(&s_kz_pres_ns, _p1 - _p0, __ATOMIC_RELAXED);
#ifdef __ANDROID__
                { static uint64_t s_adpf_last = 0;
                  if (s_adpf_last && _p1 > s_adpf_last) kz_perf_report_frame_ns(_p1 - s_adpf_last);
                  s_adpf_last = _p1; }
#endif
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) {
                const uint64_t _d0 = ps3_ft_now();
                cellGcm_rsx_process_fifo();
                __atomic_add_fetch(&s_kz_drain_ns, ps3_ft_now() - _d0, __ATOMIC_RELAXED);
            }
            if (vb_period_us) vb_next_us += vb_period_us; else
            next_tick += 16;             /* ~60 Hz */
            fired++;
        }
        if (fired >= 240) { next_tick = now; if (vb_period_us) vb_next_us = vb_now_us; }   /* fell too far behind -- resync */

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            if (cellGcm_take_flip_pending()) {
                const uint64_t _p0 = ps3_ft_now();
                present_guest_frame();
                const uint64_t _p1 = ps3_ft_now();
                __atomic_add_fetch(&s_kz_pres_ns, _p1 - _p0, __ATOMIC_RELAXED);
#ifdef __ANDROID__
                { static uint64_t s_adpf_last2 = 0;
                  if (s_adpf_last2 && _p1 > s_adpf_last2) kz_perf_report_frame_ns(_p1 - s_adpf_last2);
                  s_adpf_last2 = _p1; }
#endif
            }
            { const uint64_t _d0 = ps3_ft_now(); cellGcm_rsx_process_fifo(); __atomic_add_fetch(&s_kz_drain_ns, ps3_ft_now() - _d0, __ATOMIC_RELAXED); }

            /* Window events at most every 4 ms, as before PS3_FRAMECLOCK_US:
             * a windowed pump is a dispatch_sync to the main thread, and this
             * loop now runs every 1 ms. */
            static ULONGLONG last_pump = 0;
            if (now - last_pump >= 4 || now < last_pump) {
                last_pump = now;
                if (rsx_backend_pump() != 0) {
                    rsx_ok = 0;              /* window closed */
                    /* The red button quits like F1 > Quit game / Cmd+Q, instead
                     * of leaving the process running with no window. */
                    ps3_host_quit("window closed");
                    continue;
                }
            }
            /* Present a flip the drain just reached, now: the drain stops at
             * the flip, so the batch is exactly the finished frame, and the
             * guest is waiting on this flip before it starts the next one.
             * Consuming the pending flag here matters -- this used to present
             * on the flip count changing and leave the flag set, so the check
             * above re-showed the same frame on the next pass with no draws:
             * every frame was presented twice. Before the first flip present
             * freely, so the window is not blank during boot. */
            if (cellGcm_take_flip_pending()) {
                const uint64_t _p0 = ps3_ft_now();
                present_guest_frame();
                __atomic_add_fetch(&s_kz_pres_ns, ps3_ft_now() - _p0, __ATOMIC_RELAXED);
            }
            else if (cellGcm_flip_request_count() == 0)
                rsx_backend_present();
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

#ifdef _WIN32
extern "C" uint8_t* ppu_vm_reserve_plain(uint64_t size)
{
    return (uint8_t*)VirtualAlloc(NULL, (SIZE_T)size, MEM_RESERVE, PAGE_READWRITE);
}
#pragma comment(linker, "/alternatename:ppu_vm_reserve=ppu_vm_reserve_plain")
#endif

#ifndef _WIN32
/* The guest window off Windows, 4 GB aligned. The HLE turns a host pointer
 * back into a guest address by truncating it to 32 bits (GUEST_EA; toolkit
 * runtime/memory/vm.h), which holds only while the low 32 bits of vm_base are
 * zero. The old calloc'd arena sat on no such boundary, so every truncated
 * pointer named another guest address, a different one each run: silent
 * corruption, not a crash. Over-map by 4 GB and trim the head and tail (mmap
 * can hand back part of a mapping: no retry, no race). MAP_NORESERVE and lazy
 * backing: only the pages the title touches cost memory, like the Windows
 * reservation's commit on first touch.
 * guest_vm_map_flat is from ThiagoFraga761/infamous2-pc (runtime/memory/
 * guest_vm.h in its work/patches/ps3recomp.patch), MIT License, Copyright (c)
 * 2026 the infamous2-recomp contributors. */
static uint8_t* guest_vm_map_flat(size_t size)
{
    const size_t align = (size_t)0x100000000ull;
    size = (size + 0xFFFFu) & ~(size_t)0xFFFFu;   /* whole pages on any host (<= 64 KB) */
    uint8_t* raw = (uint8_t*)mmap(NULL, size + align, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED)
        return NULL;
    uint8_t* base = (uint8_t*)(((uintptr_t)raw + align - 1u) & ~(uintptr_t)(align - 1u));
    uint8_t* end = raw + size + align;
    if (base > raw)
        munmap(raw, (size_t)(base - raw));
    if (end > base + size)
        munmap(base + size, (size_t)(end - (base + size)));
    return base;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = ppu_vm_reserve(VM_SIZE);   /* = VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE) unless PS3_LARGE_PAGES */
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#else
    /* The whole 32-bit guest space + the 64K guard, as on Windows: 4 GB aligned
     * and backed lazily by the OS (guest_vm_map_flat above), so every guest
     * offset is valid and no OOB guard is needed. */
    vm_base = guest_vm_map_flat((size_t)VM_SIZE);
    ppu_vm_size = 0;
#if defined(MADV_HUGEPAGE)
    const char* low4g = getenv("KZ_LOW_MEM_4GB");
    if (vm_base && !(low4g && low4g[0] == '1')) {
        /* Hint 2 MB THP on dense, non-wtrack PPU regions (skip null guard 0x0 and RSX IO >= 0x48400000). */
        int r_data = madvise(vm_base + 0x00200000u, 0x00E00000u, MADV_HUGEPAGE);
        int r_heap = madvise(vm_base + 0x40600000u, 0x07C00000u, MADV_HUGEPAGE);
        fprintf(stderr, "[kz-perf] madvise(MADV_HUGEPAGE): data=%s heap=%s\n",
                r_data == 0 ? "ok" : "unsupported",
                r_heap == 0 ? "ok" : "unsupported");
    } else if (vm_base) {
        fprintf(stderr, "[kz-perf] 4GB Lite mode: skipping MADV_HUGEPAGE to keep 4KB RSS minimal\n");
    }
#endif
#endif
    ps3_module_sync();   /* the game module's copy of vm_base */
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

#ifdef _WIN32
/* ---------------------------------------------------------------------------
 * Started with no arguments (GitHub #29): Steam's "Add a Non-Steam Game",
 * Playnite, or a shortcut pointed at Infamous2Recomp.exe itself. tools\play.ps1
 * -Attach <this pid> sets the session up exactly as "Play inFAMOUS 2.cmd" does
 * (the game-folder link and file checks, the save backup, the settings, the
 * session folder play\<date-time>) and writes the game's variables to a file.
 * This process takes them, writes its own stdout.log / stderr.log there and
 * runs as that session's game, so its window stays the process the launcher
 * started: Steam Input and the Steam overlay find the game. play.ps1 stays
 * beside it as it does for a game it starts itself (the thread record, the
 * update check, summary.txt when the game ends).
 * Returns 1 with argc/argv set to the ELF, 0 when there is no tools\play.ps1
 * above the exe (the usage line as before), -1 when it failed (already shown).
 * -----------------------------------------------------------------------*/
#include <string>

static std::wstring bare_tail(const wchar_t* path, size_t max_chars)
{
    std::wstring out;
    FILE* f = _wfopen(path, L"rb");
    if (!f) return out;
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    if (s.size() > max_chars) s = s.substr(s.size() - max_chars);
    int w = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (w > 0) {
        out.resize((size_t)w);
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], w);
    }
    return out;
}

static int bare_fail(const wchar_t* what, const wchar_t* log)
{
    std::wstring msg = what;
    std::wstring tail = log ? bare_tail(log, 1500) : std::wstring();
    if (!tail.empty()) msg += L"\n\nLast lines of the launcher's output:\n\n" + tail;
    MessageBoxW(NULL, msg.c_str(), L"inFAMOUS 2", MB_OK | MB_ICONWARNING);
    return -1;
}

static int bare_start(int* argc, char*** argv)
{
    static wchar_t exe[2048], root[2048], ps1[2100];
    DWORD n = GetModuleFileNameW(NULL, exe, 2048);
    if (!n || n >= 2048) return 0;
    wcscpy(root, exe);
    int found = 0;
    for (int up = 0; up < 6 && !found; up++) {          /* <port>\work\port\build\Infamous2Recomp.exe */
        wchar_t* s = wcsrchr(root, L'\\');
        if (!s) break;
        *s = 0;
        _snwprintf(ps1, 2099, L"%ls\\tools\\play.ps1", root);
        ps1[2099] = 0;
        found = GetFileAttributesW(ps1) != INVALID_FILE_ATTRIBUTES;
    }
    if (!found) return 0;

    wchar_t tmp[MAX_PATH + 1], envf[MAX_PATH + 64], logf[MAX_PATH + 64];
    if (!GetTempPathW(MAX_PATH + 1, tmp)) return bare_fail(L"Windows has no temporary folder for the game.", NULL);
    const DWORD pid = GetCurrentProcessId();
    _snwprintf(envf, MAX_PATH + 63, L"%lsinf2-start-%lu.env", tmp, (unsigned long)pid);
    _snwprintf(logf, MAX_PATH + 63, L"%lsinf2-start-%lu.log", tmp, (unsigned long)pid);
    envf[MAX_PATH + 63] = logf[MAX_PATH + 63] = 0;
    DeleteFileW(envf);

    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE hlog = CreateFileW(logf, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    static wchar_t cmd[8192];
    _snwprintf(cmd, 8191, L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File \"%ls\" -Attach %lu -EnvFile \"%ls\"",
               ps1, (unsigned long)pid, envf);
    cmd[8191] = 0;
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW | (hlog != INVALID_HANDLE_VALUE ? STARTF_USESTDHANDLES : 0);
    si.wShowWindow = SW_HIDE;
    si.hStdInput = NULL;
    si.hStdOutput = si.hStdError = hlog;
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, root, &si, &pi)) {
        if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);
        return bare_fail(L"The game could not start Windows PowerShell to set itself up.\n"
                         L"Start it with \"Play inFAMOUS 2.cmd\" in the port's folder instead.", NULL);
    }
    if (hlog != INVALID_HANDLE_VALUE) CloseHandle(hlog);

    /* play.ps1 writes <file>.part and renames it, so the file is whole once it exists. It may wait first:
     * the game lock (a test run), the save backup. Ten minutes, then give up. */
    const ULONGLONG t0 = GetTickCount64();
    int ok = 0;
    for (;;) {
        if (GetFileAttributesW(envf) != INVALID_FILE_ATTRIBUTES) { ok = 1; break; }
        if (WaitForSingleObject(pi.hProcess, 100) == WAIT_OBJECT_0) {
            ok = GetFileAttributesW(envf) != INVALID_FILE_ATTRIBUTES;
            break;
        }
        if (GetTickCount64() - t0 > 600000) break;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);   /* play.ps1 goes on beside the game */
    if (!ok)
        return bare_fail(L"The game could not set itself up (tools\\play.ps1 stopped).", logf);

    FILE* f = _wfopen(envf, L"rb");
    if (!f) return bare_fail(L"The game could not read its settings from the launcher.", logf);
    std::string all;
    {
        char buf[4096];
        size_t r;
        while ((r = fread(buf, 1, sizeof buf, f)) > 0) all.append(buf, r);
        fclose(f);
    }
    DeleteFileW(envf);
    if (all.size() >= 3 && (unsigned char)all[0] == 0xEF && (unsigned char)all[1] == 0xBB && (unsigned char)all[2] == 0xBF)
        all.erase(0, 3);

    std::wstring elf, dir, so, se;
    int ended = 0;
    size_t pos = 0;
    while (pos < all.size()) {
        size_t e = all.find('\n', pos);
        if (e == std::string::npos) e = all.size();
        std::string line = all.substr(pos, e - pos);
        pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "END") { ended = 1; break; }
        size_t eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        int wn = MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), NULL, 0);
        if (wn <= 0) continue;
        std::wstring w((size_t)wn, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, line.data(), (int)line.size(), &w[0], wn);
        size_t weq = w.find(L'=');
        std::wstring k = w.substr(0, weq), v = w.substr(weq + 1);
        if (k == L"PS3_START_ELF") elf = v;
        else if (k == L"PS3_START_DIR") dir = v;
        else if (k == L"PS3_START_STDOUT") so = v;
        else if (k == L"PS3_START_STDERR") se = v;
        else {
            SetEnvironmentVariableW(k.c_str(), v.c_str());   /* the OS block (SDL reads it) ... */
            _wputenv_s(k.c_str(), v.c_str());                /* ... and the C runtime's (getenv) */
        }
    }
    if (!ended || elf.empty())
        return bare_fail(L"The game's settings from the launcher were incomplete.", logf);
    if (!so.empty()) _wfreopen(so.c_str(), L"w", stdout);
    if (!se.empty()) _wfreopen(se.c_str(), L"w", stderr);
    if (!dir.empty()) SetCurrentDirectoryW(dir.c_str());
    DeleteFileW(logf);

    /* argv[1] in the code page the C runtime gives every argument (what play.ps1's start passes) */
    static char elf_a[4096];
    if (!WideCharToMultiByte(CP_ACP, 0, elf.c_str(), -1, elf_a, sizeof elf_a, NULL, NULL))
        return bare_fail(L"The game's file path could not be read.", NULL);
    static char* nargv[3];
    nargv[0] = (*argv)[0];
    nargv[1] = elf_a;
    nargv[2] = NULL;
    *argc = 2;
    *argv = nargv;
    printf("[start] no arguments: set up by tools\\play.ps1 -Attach (session %ls)\n", dir.c_str());
    return 1;
}
#endif

extern "C" void infamous2_gpu_light_install(void);   /* gpu_light.c */
extern "C" void infamous2_gpu_ssao_install(void);    /* gpu_ssao.c */
extern "C" void infamous2_edge_watch_install(void);  /* edge_watch.c (PS3_EDGE_WATCH) */

#ifdef __ANDROID__
#include <SDL2/SDL_main.h>
#include <android/log.h>
#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

extern "C" __thread ppu_context* g_active_ctx;
extern "C" __thread uint32_t g_last_hle_nid;
extern "C" __thread const char* g_last_hle_name;

static struct sigaction s_and_prev_sig[32];
static int s_and_prev_valid[32];
static volatile int s_and_in_crash = 0;
static unsigned char s_and_main_altstack[65536];
static unsigned char s_and_guest_altstack[65536];
static char s_and_crash_buf[4096];
static char s_and_crash_path[1024];

static void and_install_altstack(unsigned char* buf, size_t sz)
{
    stack_t ss;
    memset(&ss, 0, sizeof ss);
    ss.ss_sp = buf;
    ss.ss_size = sz;
    sigaltstack(&ss, nullptr);
}

static size_t and_cb_str(size_t pos, const char* s)
{
    if (!s) s = "(null)";
    while (*s && pos + 1 < sizeof s_and_crash_buf)
        s_and_crash_buf[pos++] = *s++;
    return pos;
}

static size_t and_cb_hex(size_t pos, uint64_t v, int min_digits)
{
    static const char hx[] = "0123456789ABCDEF";
    char tmp[16];
    int n = 0;
    do {
        tmp[n++] = hx[v & 0xFu];
        v >>= 4;
    } while (v && n < 16);
    while (n < min_digits && n < 16) tmp[n++] = '0';
    while (n > 0 && pos + 1 < sizeof s_and_crash_buf)
        s_and_crash_buf[pos++] = tmp[--n];
    return pos;
}

static size_t and_cb_dec(size_t pos, int64_t v)
{
    if (v < 0) {
        if (pos + 1 < sizeof s_and_crash_buf) s_and_crash_buf[pos++] = '-';
        uint64_t u = (uint64_t)(-(v + 1)) + 1u;
        char tmp[20];
        int n = 0;
        do { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; } while (u && n < 20);
        while (n > 0 && pos + 1 < sizeof s_and_crash_buf) s_and_crash_buf[pos++] = tmp[--n];
        return pos;
    }
    uint64_t u = (uint64_t)v;
    char tmp[20];
    int n = 0;
    do { tmp[n++] = (char)('0' + (u % 10u)); u /= 10u; } while (u && n < 20);
    while (n > 0 && pos + 1 < sizeof s_and_crash_buf) s_and_crash_buf[pos++] = tmp[--n];
    return pos;
}

static const char* and_sig_name(int sig)
{
    switch (sig) {
    case SIGSEGV: return "SIGSEGV";
    case SIGBUS:  return "SIGBUS";
    case SIGABRT: return "SIGABRT";
    case SIGILL:  return "SIGILL";
    case SIGFPE:  return "SIGFPE";
    case SIGSYS:  return "SIGSYS";
    default:      return "SIG?";
    }
}

static size_t and_cb_dladdr(size_t pos, const char* label, uintptr_t addr)
{
    pos = and_cb_str(pos, label);
    pos = and_cb_str(pos, "=0x");
    pos = and_cb_hex(pos, addr, 1);
    Dl_info di;
    if (addr && dladdr((const void*)addr, &di) && di.dli_fname) {
        const char* base = di.dli_fname;
        for (const char* p = di.dli_fname; *p; p++)
            if (*p == '/') base = p + 1;
        pos = and_cb_str(pos, " (");
        pos = and_cb_str(pos, base);
        pos = and_cb_str(pos, "+0x");
        pos = and_cb_hex(pos, addr - (uintptr_t)di.dli_fbase, 1);
        pos = and_cb_str(pos, ")");
    }
    return pos;
}

static uint64_t and_vm_read64_safe(uint32_t ea)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | vm_base[(size_t)ea + (size_t)i];
    return v;
}

static void and_cb_append_proc_status(size_t* ppos)
{
    size_t pos = *ppos;
    int fd = open("/proc/self/status", O_RDONLY);
    if (fd < 0) return;
    char sbuf[2048];
    ssize_t n = read(fd, sbuf, sizeof(sbuf) - 1);
    close(fd);
    if (n <= 0) return;
    sbuf[n] = 0;
    pos = and_cb_str(pos, "[CRASH] status:\n");
    const char* line = sbuf;
    while (*line) {
        const char* end = line;
        while (*end && *end != '\n') end++;
        const char* keys[] = { "VmPeak:", "VmSize:", "VmRSS:", "Threads:" };
        bool keep = false;
        for (const char* k : keys) {
            size_t kl = strlen(k);
            if ((size_t)(end - line) >= kl && memcmp(line, k, kl) == 0) { keep = true; break; }
        }
        if (keep) {
            pos = and_cb_str(pos, "[CRASH]   ");
            for (const char* c = line; c < end && pos + 2 < sizeof s_and_crash_buf; c++)
                s_and_crash_buf[pos++] = *c;
            if (pos + 1 < sizeof s_and_crash_buf) s_and_crash_buf[pos++] = '\n';
        }
        line = *end ? end + 1 : end;
    }
    *ppos = pos;
}

static void and_crash_handler(int sig, siginfo_t* si, void* uctx)
{
    if (__atomic_exchange_n(&s_and_in_crash, 1, __ATOMIC_SEQ_CST)) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        sigaction(sig, &dfl, nullptr);
        if (sig == SIGABRT) raise(sig);
        return;
    }

    const uintptr_t fault = si ? (uintptr_t)si->si_addr : 0;
    const uintptr_t vmb = (uintptr_t)vm_base;
    const bool in_vm = (vmb != 0 && fault >= vmb && fault < vmb + VM_SIZE);

    size_t pos = 0;
    pos = and_cb_str(pos, "\n[CRASH] signal=");
    pos = and_cb_dec(pos, sig);
    pos = and_cb_str(pos, " (");
    pos = and_cb_str(pos, and_sig_name(sig));
    pos = and_cb_str(pos, ") code=");
    pos = and_cb_dec(pos, si ? si->si_code : 0);
    pos = and_cb_str(pos, " addr=0x");
    pos = and_cb_hex(pos, fault, 1);
    pos = and_cb_str(pos, " tid=");
    pos = and_cb_dec(pos, (int64_t)syscall(SYS_gettid));
    if (in_vm) {
        pos = and_cb_str(pos, " guest_ea=0x");
        pos = and_cb_hex(pos, fault - vmb, 8);
    }
    pos = and_cb_str(pos, "\n");

#if defined(__aarch64__)
    if (uctx) {
        const ucontext_t* uc = (const ucontext_t*)uctx;
        const uintptr_t pc = (uintptr_t)uc->uc_mcontext.pc;
        const uintptr_t lr = (uintptr_t)uc->uc_mcontext.regs[30];
        const uintptr_t sp = (uintptr_t)uc->uc_mcontext.sp;
        pos = and_cb_str(pos, "[CRASH] ");
        pos = and_cb_dladdr(pos, "pc", pc);
        pos = and_cb_str(pos, " ");
        pos = and_cb_dladdr(pos, "lr", lr);
        pos = and_cb_str(pos, " sp=0x");
        pos = and_cb_hex(pos, sp, 1);
        pos = and_cb_str(pos, "\n");
    }
#endif

    ppu_context* ctx = g_active_ctx;
    if (ctx) {
        pos = and_cb_str(pos, "[CRASH] guest tid=");
        pos = and_cb_dec(pos, (int64_t)ctx->thread_id);
        pos = and_cb_str(pos, " cia=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->cia, 8);
        pos = and_cb_str(pos, " lr=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->lr, 8);
        pos = and_cb_str(pos, " ctr=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->ctr, 8);
        pos = and_cb_str(pos, " r1=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->gpr[1], 8);
        pos = and_cb_str(pos, " r3=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->gpr[3], 8);
        pos = and_cb_str(pos, " r4=0x");
        pos = and_cb_hex(pos, (uint32_t)ctx->gpr[4], 8);
        pos = and_cb_str(pos, "\n[CRASH] last_hle=0x");
        pos = and_cb_hex(pos, g_last_hle_nid, 8);
        pos = and_cb_str(pos, " (");
        pos = and_cb_str(pos, g_last_hle_name ? g_last_hle_name : "");
        pos = and_cb_str(pos, ")\n");

        if (!in_vm && vmb != 0) {
            uint32_t gsp = (uint32_t)ctx->gpr[1];
            if (gsp >= 0x10000u && gsp < 0xEFF00000u && (gsp & 3u) == 0u) {
                pos = and_cb_str(pos, "[CRASH] guest_chain:");
                for (int d = 0; d < 12 && gsp >= 0x10000u && gsp < 0xEFF00000u; d++) {
                    uint32_t next = (uint32_t)and_vm_read64_safe(gsp);
                    if (!next || next <= gsp || next >= 0xEFF00000u || (next & 3u) != 0u) break;
                    uint32_t glr = (uint32_t)and_vm_read64_safe(next + 16u);
                    pos = and_cb_str(pos, " 0x");
                    pos = and_cb_hex(pos, glr, 8);
                    gsp = next;
                }
                pos = and_cb_str(pos, "\n");
            }
        }
    }

    and_cb_append_proc_status(&pos);
    s_and_crash_buf[pos] = 0;

    size_t off = 0;
    while (off < pos) {
        ssize_t w = write(2, s_and_crash_buf + off, pos - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    fsync(2);
    if (s_and_crash_path[0]) {
        int cfd = open(s_and_crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (cfd >= 0) {
            size_t coff = 0;
            while (coff < pos) {
                ssize_t w = write(cfd, s_and_crash_buf + coff, pos - coff);
                if (w <= 0) break;
                coff += (size_t)w;
            }
            fsync(cfd);
            close(cfd);
        }
    }
    __android_log_print(ANDROID_LOG_FATAL, "KenzanRecomp", "%s", s_and_crash_buf);

    if (sig == SIGABRT) {
        struct sigaction dfl;
        memset(&dfl, 0, sizeof dfl);
        dfl.sa_handler = SIG_DFL;
        sigemptyset(&dfl.sa_mask);
        sigaction(SIGABRT, &dfl, nullptr);
        raise(SIGABRT);
        return;
    }

    if (sig > 0 && sig < 32 && s_and_prev_valid[sig]) {
        const struct sigaction& prev = s_and_prev_sig[sig];
        if ((prev.sa_flags & SA_SIGINFO) && prev.sa_sigaction) {
            prev.sa_sigaction(sig, si, uctx);
            return;
        }
        if (prev.sa_handler && prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN) {
            prev.sa_handler(sig);
            return;
        }
    }
    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    sigaction(sig, &dfl, nullptr);
}

static void android_install_crash_handler(void)
{
    and_install_altstack(s_and_main_altstack, sizeof s_and_main_altstack);
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL, SIGFPE, SIGSYS };
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = and_crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (int s : sigs) {
        if (sigaction(s, &sa, &s_and_prev_sig[s]) == 0)
            s_and_prev_valid[s] = 1;
    }
}


static void and_mkdir_p(const char* path)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static int and_dir_is_writable(const char* dir)
{
    and_mkdir_p(dir);
    char probe[1024];
    snprintf(probe, sizeof probe, "%s/.kz_write_probe", dir);
    int fd = open(probe, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    close(fd);
    unlink(probe);
    return 1;
}

static void and_copy_file_no_overwrite(const char* src_path, const char* dst_path)
{
    struct stat st;
    if (stat(dst_path, &st) == 0) return; /* never overwrite existing persistent file */
    int in_fd = open(src_path, O_RDONLY);
    if (in_fd < 0) return;
    int out_fd = open(dst_path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (out_fd < 0) { close(in_fd); return; }
    char buf[65536];
    ssize_t n;
    while ((n = read(in_fd, buf, sizeof buf)) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
            if (w <= 0) { close(in_fd); close(out_fd); unlink(dst_path); return; }
            off += w;
        }
    }
    close(in_fd);
    close(out_fd);
}

static void and_copy_tree_no_overwrite(const char* src_dir, const char* dst_dir, int depth)
{
    if (depth > 12) return;
    DIR* d = opendir(src_dir);
    if (!d) return;
    and_mkdir_p(dst_dir);
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char sp[1024], dp[1024];
        snprintf(sp, sizeof sp, "%s/%s", src_dir, e->d_name);
        snprintf(dp, sizeof dp, "%s/%s", dst_dir, e->d_name);
        struct stat st;
        if (lstat(sp, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            and_copy_tree_no_overwrite(sp, dp, depth + 1);
        } else if (S_ISREG(st.st_mode)) {
            and_copy_file_no_overwrite(sp, dp);
        }
    }
    closedir(d);
}

static void android_setup_env_and_logs(int* argc, char*** argv)
{
#ifdef M_DECAY_TIME
    mallopt(M_DECAY_TIME, 1);
#endif
    auto set_default = [](const char* k, const char* v) {
        if (!getenv(k) || !getenv(k)[0]) setenv(k, v, 1);
    };
    const char* orig_workdir = getenv("KZ_ANDROID_WORK_DIR");
    const char* persist_root = "/sdcard/Kenzan";
    int using_persist = 0;
    if (and_dir_is_writable(persist_root)) {
        using_persist = 1;
        and_mkdir_p("/sdcard/Kenzan/gamedata/dev_hdd0/home/00000001/savedata");
        and_mkdir_p("/sdcard/Kenzan/gamedata/dev_hdd0/game");
        and_mkdir_p("/sdcard/Kenzan/gamedata/trophies");
        and_mkdir_p("/sdcard/Kenzan/mods");
        and_mkdir_p("/sdcard/Kenzan/shader_cache");

        /* Migrate any existing saves/configs from app-private Android/data into /sdcard/Kenzan
         * without overwriting files that already exist in /sdcard/Kenzan. */
        if (orig_workdir && orig_workdir[0] && strcmp(orig_workdir, persist_root) != 0) {
            char old_gd[1024], old_f[1024], new_f[1024];
            snprintf(old_gd, sizeof old_gd, "%s/gamedata", orig_workdir);
            and_copy_tree_no_overwrite(old_gd, "/sdcard/Kenzan/gamedata", 0);
            static const char* cfgs[] = { "kenzan.ini", "overlay.ini", "input.toml" };
            for (const char* c : cfgs) {
                snprintf(old_f, sizeof old_f, "%s/%s", orig_workdir, c);
                snprintf(new_f, sizeof new_f, "%s/%s", persist_root, c);
                and_copy_file_no_overwrite(old_f, new_f);
            }
        }

        setenv("KZ_ANDROID_WORK_DIR", persist_root, 1);
        setenv("PS3_GAMEDATA_ROOT", "/sdcard/Kenzan/gamedata", 1);
        setenv("PS3_HDD0_ROOT", "/sdcard/Kenzan/gamedata/dev_hdd0", 1);
        setenv("PS3_LOOSE_MODS_DIR", "/sdcard/Kenzan/mods", 1);
        setenv("KZ_INI", "/sdcard/Kenzan/kenzan.ini", 1);
        setenv("PS3_OVERLAY_INI", "/sdcard/Kenzan/overlay.ini", 1);
        setenv("PS3_INPUT_MAP", "/sdcard/Kenzan/input.toml", 1);
        setenv("PS3RECOMP_SPIRV_CACHE", "/sdcard/Kenzan/shader_cache", 1);
        setenv("PS3RECOMP_VK_SHADER_CACHE", "/sdcard/Kenzan/shader_cache", 1);

        struct stat vfs_st;
        if (stat("/sdcard/Kenzan/PS3_GAME/USRDIR", &vfs_st) == 0 && S_ISDIR(vfs_st.st_mode)) {
            setenv("PS3_VFS_ROOT", persist_root, 1);
        }
    }
    const char* workdir = getenv("KZ_ANDROID_WORK_DIR");
    if (workdir && workdir[0]) {
        chdir(workdir);
        if (!getenv("PS3_GAMEDATA_ROOT") || !getenv("PS3_GAMEDATA_ROOT")[0]) {
            char gd[1024];
            snprintf(gd, sizeof gd, "%s/gamedata", workdir);
            mkdir(gd, 0755);
            setenv("PS3_GAMEDATA_ROOT", gd, 1);
        }
    }
    set_default("KZ_FPS", "30");
    set_default("PS3_TITLE", "Ryu ga Gotoku Kenzan! (Android 30fps)");
    set_default("PS3_NP_STRICT_OFFLINE", "1");
    set_default("PS3_VERBOSE", "0");
    set_default("KZ_FLIPMARK", "1");
    set_default("GCM_SEMA_ACQUIRE", "1");
    set_default("GCM_SEMA_ACQUIRE_MS", "50");
    set_default("GCM_NO_TITLE_RECYCLE", "1");
    set_default("KZ_FLIPSEMA", "1");
    set_default("KZ_VSYNC", "0");
    setenv("PS3RECOMP_RSX_SPLIT", "0", 1);
    setenv("PS3_RSX_SPLIT", "0", 1);
    setenv("PS3_USLEEP_SPIN_US", "15", 1);
    setenv("PS3RECOMP_VK_TQ_WAKE_KB", "64", 1);
    set_default("PS3_POLLTOP", "0");
    set_default("PS3_RUMBLE", "0");
    set_default("PS3RECOMP_SHADOW_RES", "1");
    set_default("PS3RECOMP_VP_PRECISE", "0");
    set_default("PS3RECOMP_RENDER_SCALE", "720p");
    set_default("PS3_NATIVE_JOBS", "0");
    set_default("PS3_NATIVE_CULL", "0");
    set_default("PS3_NATIVE_ANIM", "0");
    set_default("PS3RECOMP_VK_WINDOW", "1");
    set_default("PS3RECOMP_VK_GUEST_PROGRAMS", "1");
    set_default("PS3RECOMP_VK_PRESENT", "fifo");
    set_default("PS3RECOMP_AA", "off");
    set_default("PS3RECOMP_UPSCALE", "bilinear");
    set_default("PS3RECOMP_SHARPEN", "0");
    set_default("PS3RECOMP_ANISO", "4");
    setenv("KZ_TURNIP", "0", 1);
    set_default("KZ_TURNIP_TURBO", "0");
    /* v22 S23 Vulkan/RSX tuning: BARBATCH auto-selects (1 on Turnip, 0 on stock Qualcomm for UBWC safety) */
    setenv("PS3RECOMP_WTRACK", "1", 1);
    setenv("PS3RECOMP_VK_FIF", "2", 1);
    setenv("PS3RECOMP_VK_STAGE_MB", "48", 1);
    set_default("PS3RECOMP_VK_TEXSUB_MB", "96");
    set_default("PS3RECOMP_ENG_TEXCACHE_MB", "128");
    set_default("PS3RECOMP_ENG_TEXCACHE", "1536");
    set_default("PS3RECOMP_VRAM_PRESSURE", "1");
    set_default("PS3RECOMP_VRAM_BUDGET_MB", "1536");
    set_default("PS3RECOMP_VRAM_LOG", "15");
    set_default("PS3RECOMP_VK_DEAD_IMG", "256");
    set_default("PS3RECOMP_VK_BT", "1");
    /* v43d: Safe async pipeline compile — 1 nice=10 worker offloads cold 60-154ms compiles while
     * SKIP_BLEND=0 + SKIP_STENCIL=0 + WAIT_US=4000 prevent v18b's blended/G-buffer flicker.
     * PREWARM=0 + RECIPES=0 keep all live pipelines inside Android's 1280/big_mem LRU trimmer. */
    setenv("PS3RECOMP_VK_PIPE_COLD_SYNC", "0", 1);
    setenv("PS3RECOMP_VK_PIPE_ASYNC", "1", 1);
    setenv("PS3RECOMP_VK_PIPE_SKIP_BLEND", "0", 1);
    setenv("PS3RECOMP_VK_PIPE_SKIP_STENCIL", "0", 1);
    setenv("PS3RECOMP_VK_PIPE_WAIT_US", "12000", 1);
    setenv("PS3RECOMP_VK_PIPE_HOLD_MS", "0", 1);
    setenv("PS3RECOMP_VK_PIPE_THREADS", "1", 1);
    setenv("PS3RECOMP_VK_PIPE_PREWARM", "0", 1);
    setenv("PS3RECOMP_VK_PIPE_RECIPES", "0", 1);
    auto clamp_max_int = [](const char* k, int max_v) {
        const char* cur = getenv(k);
        if (cur && cur[0]) {
            int v = atoi(cur);
            if (v > max_v) {
                char buf[32];
                snprintf(buf, sizeof buf, "%d", max_v);
                setenv(k, buf, 1);
            }
        }
    };
    /* Clamp oversized launcher defaults to keep RSS/KGSL well below Android LMK threshold. */
    clamp_max_int("PS3RECOMP_ENG_TEXCACHE_MB", 128);
    clamp_max_int("PS3RECOMP_VK_TEXSUB_MB", 128);
    clamp_max_int("PS3RECOMP_ENG_TEXCACHE", 1536);
    clamp_max_int("PS3RECOMP_VRAM_BUDGET_MB", 1536);
    clamp_max_int("PS3RECOMP_VK_STAGE_MB", 48);
    auto clamp_min_int = [](const char* k, int min_v) {
        const char* cur = getenv(k);
        if (cur && cur[0]) {
            int v = atoi(cur);
            if (v < min_v) {
                char buf[32];
                snprintf(buf, sizeof buf, "%d", min_v);
                setenv(k, buf, 1);
            }
        }
    };
    const char* low4g_m = getenv("KZ_LOW_MEM_4GB");
    if (low4g_m && low4g_m[0] == '1') {
        setenv("KZ_TURNIP", "0", 1);
        setenv("PS3RECOMP_VK_STAGE_MB", "24", 1);
        clamp_max_int("PS3RECOMP_ENG_TEXCACHE_MB", 80);
        clamp_max_int("PS3RECOMP_VK_TEXSUB_MB", 80);
        clamp_max_int("PS3RECOMP_ENG_TEXCACHE", 1024);
        clamp_max_int("PS3RECOMP_VRAM_BUDGET_MB", 512);
        clamp_max_int("PS3RECOMP_VK_DEAD_IMG", 128);
        fprintf(stderr, "[kz-mem] 4GB Lite budgets active: vram<=512MB tex<=80MB stage=24MB dead_img<=128 turnip=0\n");
    } else {
        clamp_min_int("PS3RECOMP_VK_DEAD_IMG", 256);
        clamp_min_int("PS3RECOMP_VRAM_BUDGET_MB", 1024);
    }
    /* v24: complete flips immediately on present (saves ~8 ms/frame vblank stall in Gion)
     * and fast-poll semaphore acquires; use light 150 us GCM spin to avoid 1 ms tick lag. */
    set_default("GCM_FLIP_IMMEDIATE", "1");
    set_default("GCM_SEMA_FASTPOLL", "1");
    setenv("PS3_SPU_SPIN_US", "0", 1);
    setenv("PS3RECOMP_GCM_SPIN_US", "150", 1);
    setenv("PS3RECOMP_VK_TQ_SPIN_US", "0", 1);
    /* Run all later-registered atexit handlers (limits/cache save), then exit cleanly
     * before C++ static mutex destructors race against live PPU/SPU/RSX threads. */
    atexit([]() { fflush(NULL); _exit(0); });

    const char* logdir = getenv("KZ_ANDROID_LOG_DIR");
    if (logdir && logdir[0]) {
        mkdir(logdir, 0755);
        snprintf(s_and_crash_path, sizeof s_and_crash_path, "%s/last_crash.txt", logdir);
        char outp[1024], errp[1024];
        snprintf(outp, sizeof outp, "%s/last_run_out.txt", logdir);
        snprintf(errp, sizeof errp, "%s/last_run_err.txt", logdir);
        freopen(outp, "w", stdout);
        freopen(errp, "w", stderr);
        static char out_buf[4096], err_buf[4096];
        setvbuf(stdout, out_buf, _IOLBF, sizeof out_buf);
        setvbuf(stderr, err_buf, _IOLBF, sizeof err_buf);
        fprintf(stderr, "[kz-storage] mode=%s gamedata=%s vfs=%s\n",
                using_persist ? "persistent(/sdcard/Kenzan)" : "app-private(grant All-Files Access to persist)",
                getenv("PS3_GAMEDATA_ROOT") ? getenv("PS3_GAMEDATA_ROOT") : "(null)",
                getenv("PS3_VFS_ROOT") ? getenv("PS3_VFS_ROOT") : "(null)");
    }

    static char eboot_buf[1024];
    const char* vfs = getenv("PS3_VFS_ROOT");
    const char* fallback = getenv("KZ_ANDROID_EBOOT");
    eboot_buf[0] = 0;
    if (vfs && vfs[0]) {
        char cand[1024];
        snprintf(cand, sizeof cand, "%s/PS3_GAME/USRDIR/EBOOT.elf", vfs);
        if (FILE* f = fopen(cand, "rb")) { fclose(f); snprintf(eboot_buf, sizeof eboot_buf, "%s", cand); }
    }
    if (!eboot_buf[0] && fallback && fallback[0]) {
        snprintf(eboot_buf, sizeof eboot_buf, "%s", fallback);
    }
    if (*argc < 2 && eboot_buf[0]) {
        static char* nargv[3];
        nargv[0] = (*argc > 0 && (*argv)[0]) ? (*argv)[0] : (char*)"KenzanRecomp";
        nargv[1] = eboot_buf;
        nargv[2] = nullptr;
        *argc = 2;
        *argv = nargv;
    }
    __android_log_print(ANDROID_LOG_INFO, "KenzanRecomp",
                        "Starting Android 30fps build: eboot=%s vfs=%s workdir=%s gamedata=%s mod=%s",
                        eboot_buf, vfs ? vfs : "(null)",
                        workdir ? workdir : "(null)",
                        getenv("PS3_GAMEDATA_ROOT") ? getenv("PS3_GAMEDATA_ROOT") : "(null)",
                        getenv("PS3_GAME_MODULE") ? getenv("PS3_GAME_MODULE") : "(null)");
}
#endif

int main(int argc, char** argv)
{
#ifdef _WIN32
    /* No ELF given: a launcher started the exe itself (bare_start above, GitHub #29). */
    if (argc < 2 && bare_start(&argc, &argv) < 0)
        return 2;
#elif defined(__ANDROID__)
    android_setup_env_and_logs(&argc, &argv);
    android_install_crash_handler();
#endif
    if (argc < 2) {
        printf("usage: %s <PPU ELF>\n", argv[0]);
        return 2;
    }
    /* The game module first: the lifted code's own registrations (SPU images, firmware modules,
     * hooks) run here, and everything below finds them. A missing or mismatched module is a
     * message and an exit (PS3_GAME_MODULE=<path>: another module file). */
    if (ps3_module_attach() != 0)
        return 3;
    /* PS3RECOMP_ENG_GPU_LIGHT: the SPU light job's pixel work moves to the GPU. */
    infamous2_gpu_light_install();
    infamous2_gpu_ssao_install();
    infamous2_edge_watch_install();

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
    /* PS3_SAMPLE=<ms>: the runtime's sampling profiler (ppu_loader.cpp), which
     * only the toolkit's boot harness ever started. No-op when unset. */
    { extern void ps3_sampler_start(void); ps3_sampler_start(); }
#endif

    printf("=== ps3recomp game runner ===\n");

    /* Before any thread exists: keep macOS from App-Napping or timer-throttling
     * the run, and with PS3_QOS=1 put the main thread (the guest's own when
     * headless) at USER_INTERACTIVE; the PPU/SPU threads then do the same at
     * their entry. */
    infamous2_host_begin_activity();
    infamous2_host_qos_self();
#if defined(__APPLE__)
    printf("[host] App Nap off; thread QoS %s\n", infamous2_host_qos_enabled()
           ? "USER_INTERACTIVE for PPU/SPU/RSX threads (PS3_QOS=1)"
           : "left at the system default (PS3_QOS=1 raises it)");
#endif

    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }
    infamous2_apply_patches(argv[1]);   /* community patches from the player's RPCS3 patch.yml */
    infamous2_apply_aspect(argv[1]);    /* PS3_ASPECT: the cameras' aspect ratio, hor+ */
    kz_apply_ppu_draw_patches();

    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);

    /* Real title id, from the game's own PARAM.SFO. Without it cellGame keeps
     * its BLES00000 placeholder and builds every /dev_hdd0/game/<id> path from
     * that. Same lookup as runtime/ppu/tests/boot_main.cpp. */
    {
        static const char* const kSfoLayouts[] = {
            "%s/PS3_GAME/PARAM.SFO",   /* vfs root = disc root      */
            "%s/../PARAM.SFO",         /* vfs root = .../USRDIR     */
            "%s/PARAM.SFO",            /* vfs root = the game dir   */
        };
        char sfo[1100];
        int found = 0;
        for (size_t i = 0; i < sizeof kSfoLayouts / sizeof kSfoLayouts[0]; i++) {
            snprintf(sfo, sizeof sfo, kSfoLayouts[i], ppu_vfs_root);
            FILE* f = fopen(sfo, "rb");
            if (f) { fclose(f); found = 1; break; }
        }
        if (!found)
            snprintf(sfo, sizeof sfo, "%s/PS3_GAME/PARAM.SFO", ppu_vfs_root);
        cellGame_init_from_paramsfo(sfo);
    }

    ppu_recomp_register();   /* lifted function table -> address map */
    kz_install_crowd_cap_hook(); /* v38: verified WandererManager cap (this+0x1D8) */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);
    /* PGO training (an instrumented game module, or an instrumented single exe): the scripted runs
     * end in a kill, which skips the profile runtime's atexit writer. PS3_PGO_DUMP_AT=<s>[,<s>...]:
     * write the counters at those times (each write replaces the file). */
#ifndef PORT_PGO_GEN
#ifdef __ANDROID__
    if (ps3_module_current() && ps3_module_current()->profile_dump) {
        static char pgo_path[256];
        time_t now_t = time(NULL);
        struct tm tm_buf;
        if (localtime_r(&now_t, &tm_buf)) {
            snprintf(pgo_path, sizeof(pgo_path),
                     "/sdcard/Kenzan/kenzan_pgo_%04d%02d%02d_%02d%02d%02d.profraw",
                     tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                     tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec);
        } else {
            snprintf(pgo_path, sizeof(pgo_path),
                     "/sdcard/Kenzan/kenzan_pgo_%ld.profraw", (long)now_t);
        }
        if (ps3_module_current()->profile_path)
            ps3_module_current()->profile_path(pgo_path);
        setenv("LLVM_PROFILE_FILE", pgo_path, 0);
        setenv("PS3_PGO_DUMP_AT", "45,90,135,180,240,300,360,420,480,540,600,660,720,780,840,900,1020,1140,1260,1380,1500,1620,1740,1800", 0);
        fprintf(stderr, "[pgo] Android multi-area auto-dump enabled -> %s (45s..1800s)\n", pgo_path);
    }
#endif
    if (getenv("PS3_PGO_DUMP_AT") && ps3_module_current() && ps3_module_current()->profile_dump)
#else
#ifdef __ANDROID__
    __llvm_profile_set_filename("/sdcard/Kenzan/libmain_pgo.profraw");
    setenv("LLVM_PROFILE_FILE", "/sdcard/Kenzan/libmain_pgo.profraw", 1);
    setenv("PS3_PGO_DUMP_AT", "45,90,135,180,240,300", 0);
    fprintf(stderr, "[pgo] libmain Android auto-dump enabled -> /sdcard/Kenzan/libmain_pgo.profraw at 45,90,135,180,240,300s\n");
#endif
#endif
    { static auto pgo_dump = [](LPVOID) -> DWORD {
          const char* e = getenv("PS3_PGO_DUMP_AT");
          ULONGLONG t0 = GetTickCount64();
          for (const char* p = e; p && *p;) {
              char* q; double s = strtod(p, &q); if (q == p) break;
              ULONGLONG due = t0 + (ULONGLONG)(s * 1000);
              while (GetTickCount64() < due) Sleep(200);
#ifdef PORT_PGO_GEN
              int rc = __llvm_profile_write_file();
#else
              int rc = ps3_module_profile_dump();
#endif
              fprintf(stderr, "[pgo] profile written at %.0f s (rc=%d)\n", s, rc);
              p = *q == ',' ? q + 1 : q;
          }
          return 0; };
      if (getenv("PS3_PGO_DUMP_AT")) CreateThread(NULL, 0, pgo_dump, NULL, 0, NULL); }
    ps3_module_sync();   /* (again, before any lifted code runs) the module's copies of the engine's pointers */
    #ifdef __ANDROID__
    pthread_setname_np(pthread_self(), "ppu_main");
#endif
    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

#if defined(__APPLE__)
    /* AppKit only runs on the process's main thread: the backend creates the
     * window and pumps its events with dispatch_sync onto the main queue. With
     * the guest on the main thread nothing ever serviced that queue, so the
     * frame clock blocked in its first event pump, the FIFO stopped draining
     * and the title spun for ever on a fence -- a grey window that never drew.
     * Windowed, the guest runs on its own thread (the 256 MB host stack every
     * guest thread gets) and the main thread turns the run loop, which drains
     * the main queue. Headless never touches AppKit and keeps the old layout. */
    int rc;
    if (!getenv("HEADLESS") && !getenv("PS3RECOMP_METAL_HEADLESS")) {
        struct boot_args { uint32_t entry; int rc; volatile int done; };
        static boot_args ba;
        ba.entry = entry; ba.rc = 0; ba.done = 0;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256u * 1024u * 1024u);
        pthread_t th;
        auto body = [](void* a) -> void* {
            boot_args* b = (boot_args*)a;
            infamous2_host_qos_self();   /* the guest's main thread */
            b->rc = ppu_run(b->entry, STACK_TOP);
            __atomic_store_n(&b->done, 1, __ATOMIC_RELEASE);
            CFRunLoopStop(CFRunLoopGetMain());
            return nullptr;
        };
        if (pthread_create(&th, &attr, body, &ba) != 0) {
            fprintf(stderr, "[boot] could not start the guest thread\n");
            return 1;
        }
        pthread_attr_destroy(&attr);
        while (!__atomic_load_n(&ba.done, __ATOMIC_ACQUIRE))
            CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
        pthread_join(th, nullptr);
        rc = ba.rc;
    } else {
        rc = ppu_run(entry, STACK_TOP);
    }
#elif defined(__ANDROID__)
    int rc = 0;
    {
        struct and_boot_args { uint32_t entry; int rc; };
        and_boot_args ba = { entry, 0 };
        auto body = [](void* a) -> void* {
            and_boot_args* b = (and_boot_args*)a;
            and_install_altstack(s_and_guest_altstack, sizeof s_and_guest_altstack);
            pthread_setname_np(pthread_self(), "ppu_main");
            kz_perf_pin_prime_core("ppu_main");
            b->rc = ppu_run(b->entry, STACK_TOP);
            return nullptr;
        };
        static const size_t kTryStacks[] = { 16u << 20, 8u << 20 };
        pthread_t th;
        bool spawned = false;
        for (size_t st : kTryStacks) {
            pthread_attr_t attr;
            pthread_attr_init(&attr);
            if (pthread_attr_setstacksize(&attr, st) == 0 &&
                pthread_create(&th, &attr, body, &ba) == 0) {
                pthread_attr_destroy(&attr);
                fprintf(stderr, "[boot] Android main guest thread stack: %zu MB\n", st >> 20);
                pthread_join(th, nullptr);
                rc = ba.rc;
                spawned = true;
                break;
            }
            pthread_attr_destroy(&attr);
        }
        if (!spawned) {
            fprintf(stderr, "[boot] Android main guest thread fallback to SDLThread stack\n");
            rc = ppu_run(entry, STACK_TOP);
        }
    }
#else
    int rc = ppu_run(entry, STACK_TOP);
#endif
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    int exit_rc = g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
#ifdef __ANDROID__
    fflush(stdout);
    fflush(stderr);
    _exit(exit_rc);
#endif
    return exit_rc;
}

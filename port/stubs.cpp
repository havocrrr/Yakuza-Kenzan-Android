/* Ryu ga Gotoku Kenzan! (BLJM-60064) on the LLE engine: the port's hooks and diagnostics. */
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ps3emu/ps3types.h"
#include "ps3emu/error_codes.h"
#include "sys_ppu_thread.h"
extern "C" uint8_t* vm_base;

#ifndef _WIN32
#include <pthread.h>
#include <unistd.h>
#include <dirent.h>
#endif

/* The game's own PRX modules load through the engine's PRX loader: pxd_shader_ps3.ppu.sprx is
 * lifted into lle/pxd_shader (tools/lift_firmware_module.py) and registered by file name, like the
 * firmware. Nothing to load by hand. */
extern "C" void ps3_load_prx_modules(void)
{
}

/* ---------------------------------------------------------------------------
 * KZ_DUMP_AT=<s>: every <s> seconds, print each guest thread's PC, LR, SP and
 * a guest call chain walked through the PPC64 stack back chain ([sp] = caller's
 * sp, [caller sp + 16] = saved LR). Linux stand-in for boot_main's Windows-only
 * hang watchdog: answers "where is the main thread stuck" without ptrace.
 * Values come from the thread's ppu_context, so a thread inside lifted code
 * shows where it last synced (calls, syscalls) -- close enough to name the loop.
 * -------------------------------------------------------------------------*/
extern "C" __attribute__((weak)) ppu_context* volatile g_ppu_main_ctx;   /* absent in the LLE engine: main is a regular guest thread */
extern "C" uint8_t* vm_base;
static uint64_t vm_read64(uint32_t ea)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | vm_base[(size_t)ea + i];
    return v;
}

/* The title's IO base: its GCM context pointer is at 0x104150F0 (EBOOT data); context->begin is
 * IO offset 0x1000. */
static uint32_t kz_iob(void)
{
    const uint32_t gctx = (uint32_t)(vm_read64(0x104150F0u) >> 32);
    return gctx ? ((uint32_t)(vm_read64(gctx) >> 32) & ~0xFFFFFu) : 0x18E00000u;
}

static void kz_dump_ctx(const char* name, int tid, const ppu_context* c, uint32_t prof_pc)
{
    uint32_t sp = (uint32_t)c->gpr[1];
    fprintf(stderr, "[kzdump] tid=%-2d %-22s cia=%08X lr=%08X sp=%08X prof=%08X r3=%08X r4=%08X\n",
            tid, name, (uint32_t)c->cia, (uint32_t)c->lr, sp, prof_pc,
            (uint32_t)c->gpr[3], (uint32_t)c->gpr[4]);
    fprintf(stderr, "[kzdump]        chain:");
    for (int d = 0; d < 16 && sp && sp < 0xF0000000u; d++) {
        uint32_t back = (uint32_t)vm_read64(sp);
        if (!back || back <= sp) break;
        uint32_t lr = (uint32_t)vm_read64(back + 16);
        fprintf(stderr, " %08X", lr);
        sp = back;
    }
    fprintf(stderr, "\n");
}

#ifndef _WIN32
static void* kz_dump_thread(void* arg)
{
    unsigned every = (unsigned)(uintptr_t)arg;
    for (int round = 1;; round++) {
        if (every) sleep(every);   /* 0: one round now (the KZ_BT_TRIGGER file) */
        fprintf(stderr, "[kzdump] ---- %u s ----\n", every * round);
        {
            /* GCM: control put/get (0x20002000 in this runtime), the default context
             * (ctx_out 0x104150F0: begin/end/current), labels 0x40/0x41, and the
             * frame fence func_005C6E08 polls: label ptr at TOC-0x3DC8, expected at
             * [[TOC-0x3E6C]] (TOC 0xBE0328). */
            auto r32 = [](uint32_t ea) { return (uint32_t)(vm_read64(ea) >> 32); };
            /* layout-free: labels/control from the engine's inject base, the IO base from the
             * title's own GCM context (its pointer lives at 0x104150F0 in the EBOOT's data). */
            const uint32_t inj = ppu_hle_inject_base;
            const uint32_t gctx = r32(0x104150F0u);
            uint32_t lab = r32(0xBE0328u - 0x3DC8u), exp_p = r32(0xBE0328u - 0x3E6Cu);
            const int gok = (gctx && gctx + 0x10u < 0xF0000000u);
            fprintf(stderr, "[kzdump] gcm put=%08X get=%08X ctx@%08X cb=%08X begin=%08X end=%08X cur=%08X "
                    "label40=%08X label41=%08X fence@%08X=%08X expect@%08X=%08X\n",
                    r32((inj + 0x2000u)), r32((inj + 0x2004u)), gctx,
                    gok ? r32(gctx + 0xCu) : 0, gok ? r32(gctx) : 0,
                    gok ? r32(gctx + 4u) : 0, gok ? r32(gctx + 8u) : 0,
                    r32((inj + 0x400u)), r32((inj + 0x410u)), lab, lab ? r32(lab) : 0,
                    exp_p, exp_p ? r32(exp_p) : 0);
            /* The words at get (IO offset 0 = EA 0x18E00000 for this title's ioAddr). */
            uint32_t get = r32((inj + 0x2004u));
            if (get < 0x600000u) {
                fprintf(stderr, "[kzdump] fifo@%05X:", get);
                for (int w = -4; w < 20; w++) fprintf(stderr, " %08X", r32(kz_iob() + get + w * 4));
                fprintf(stderr, "\n");
            }
            /* The CALL target at io 0x1000 (0x00F00002 -> io 0xF00000 = EA 0x19D00000). */
            fprintf(stderr, "[kzdump] io1000: %08X  call@19D00000:", r32((kz_iob() + 0x1000u)));
            for (int w = 0; w < 16; w++) fprintf(stderr, " %08X", r32(0x19D00000u + w * 4));
            fprintf(stderr, "\n");
            /* io 0..0x1000 (EA 0x18E00000): the target of the CALL 0 at io 0x1064. */
            uint32_t nz = 0, first_nz = 0xFFFFFFFFu;
            for (uint32_t o = 0; o < 0x1000u; o += 4)
                if (r32(kz_iob() + o)) { nz++; if (first_nz == 0xFFFFFFFFu) first_nz = o; }
            fprintf(stderr, "[kzdump] io0..1000: %u nonzero words, first at %X; io1060:", nz, first_nz);
            for (int w = 0; w < 8; w++) fprintf(stderr, " %08X", r32((kz_iob() + 0x1058u) + w * 4));
            fprintf(stderr, "\n");
        }
        if (getenv("KZ_JC_DUMP")) {   /* the job chain the main thread runs before its EventFlagWait */
            fprintf(stderr, "[kzjc] cmds@18C86C90:");
            for (int w = 0; w < 16; w++) fprintf(stderr, " %016llX", (unsigned long long)vm_read64(0x18C86C90u + w * 8));
            fprintf(stderr, "\n[kzjc] guard@18C86980:");
            for (int w = 0; w < 8; w++) fprintf(stderr, " %08X", (uint32_t)(vm_read64(0x18C86980u + w * 4) >> 32));
            fprintf(stderr, "\n[kzjc] jc@18C86B80:");
            for (int w = 0; w < 16; w++) fprintf(stderr, " %08X", (uint32_t)(vm_read64(0x18C86B80u + w * 4) >> 32));
            fprintf(stderr, "\n");
        }
        if (round == 2 && getenv("KZ_MEMSCAN")) {
            /* Every place in IO-mapped memory that would release semaphore 3 (label base + 0x30):
             * NV406E OFFSET 0x30 then RELEASE, or NV4097 back-end SET_SEMAPHORE_OFFSET 0x30. */
            int hits = 0;
            for (uint32_t ea = kz_iob(); ea < (kz_iob() + 0x1200000u) && hits < 40; ea += 4) {
                const uint32_t w0 = (uint32_t)(vm_read64(ea) >> 32), w1 = (uint32_t)(vm_read64(ea + 4) >> 32);
                if (((w0 & 0xFFFF) == 0x0064 || (w0 & 0x1FFFF) == 0x1D6C) && (w0 >> 18) == 1 && w1 == 0x30) {
                    fprintf(stderr, "[kzscan] 0x%08X (io %06X):", ea, ea - kz_iob());
                    for (int k = 0; k < 6; k++) fprintf(stderr, " %08X", (uint32_t)(vm_read64(ea + k * 4) >> 32));
                    fprintf(stderr, "\n"); hits++;
                }
            }
            fprintf(stderr, "[kzscan] %d hit(s)\n", hits);
        }
        if (round == 1 && getenv("KZ_RING_DUMP")) {
            fprintf(stderr, "[kzring]");
            for (uint32_t o = 0x1000; o < 0x11D0; o += 4)
                fprintf(stderr, "%s%04X:%08X", (o & 0x1F) ? " " : "\n[kzring] ", o,
                        (uint32_t)(vm_read64(kz_iob() + o) >> 32));
            fprintf(stderr, "\n");
        }
        if (&g_ppu_main_ctx && g_ppu_main_ctx) {
            kz_dump_ctx("(main)", 0, g_ppu_main_ctx, 0);
            /* func_005C6E08's wait: while (*(*r30) + 2 <= r30[1]) usleep(30). */
            uint32_t r30 = (uint32_t)g_ppu_main_ctx->gpr[30];
            auto rd = [](uint32_t ea) { return (uint32_t)(vm_read64(ea) >> 32); };
            uint32_t pc = r30 ? rd(r30) : 0;
            fprintf(stderr, "[kzdump] wait r30=%08X counter@%08X=%08X target=%08X r29=%08X r31=%08X\n",
                    r30, pc, pc ? rd(pc) : 0, r30 ? rd(r30 + 4) : 0,
                    (uint32_t)g_ppu_main_ctx->gpr[29], (uint32_t)g_ppu_main_ctx->gpr[31]);
        }
        for (int i = 0; i < PPU_THREAD_MAX; i++) {
            ppu_thread_info* t = &g_ppu_threads[i];
            if (t->state != 1 && t->state != 2) continue;
            kz_dump_ctx(t->name, i + 1, &t->ctx, t->prof_pc);
        }
        fflush(stderr);
        if (!every) break;
    }
    return nullptr;
}

/* KZ_FLIPMARK=1: once a second, "[kzflips] <s> s flips=<n>" -- the guest flip count the
 * PAD_CLOCK=flips schedule of PAD_SCRIPT runs on, lined up with the [fs] opens around it. */
extern "C" unsigned cellGcm_flip_request_count(void);
static void* kz_flipmark_thread(void*)
{
    for (unsigned s = 1;; s++) {
        sleep(1);
        fprintf(stderr, "[kzflips] %u s flips=%u\n", s, cellGcm_flip_request_count());
        /* the main thread's stack pointer: it ended up 256 KB down a callback stack in the
         * 0xD0 region (crash at the first cutscene); say when it leaves the main stack */
        if (&g_ppu_main_ctx && g_ppu_main_ctx) {
            static uint32_t last_hi = 0;
            const uint32_t r1 = (uint32_t)g_ppu_main_ctx->gpr[1];
            if ((r1 >> 24) != last_hi || s % 30 == 0)
                fprintf(stderr, "[kzr1] %u s main r1=%016llX cia=%08X lr=%08X\n", s,
                        (unsigned long long)g_ppu_main_ctx->gpr[1], (uint32_t)g_ppu_main_ctx->cia, (uint32_t)g_ppu_main_ctx->lr);
            last_hi = r1 >> 24;
        }
    }
    return nullptr;
}
__attribute__((constructor)) static void kz_flipmark_start(void)
{
    if (!getenv("KZ_FLIPMARK")) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, kz_flipmark_thread, nullptr) == 0) pthread_detach(th);
}

__attribute__((constructor)) static void kz_dump_start(void)
{
    const char* e = getenv("KZ_DUMP_AT");
    unsigned s = e ? (unsigned)atoi(e) : 0;
    if (!s) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, kz_dump_thread, (void*)(uintptr_t)s) == 0) pthread_detach(th);
}
#endif

/* ---------------------------------------------------------------------------
 * KZ_BT_AT=<s>: once, <s> seconds in, every host thread of the process prints
 * its native backtrace (signal SIGRTMIN+5 -> backtrace()). Lifted functions are
 * named func_<guest address>, so the native stack IS the guest call chain,
 * innermost first. Addresses are printed relative to the executable's load base;
 * resolve them with tools/kz_symbolize.sh. No ptrace needed.
 * -------------------------------------------------------------------------*/
#if !defined(_WIN32) && !defined(__ANDROID__)
#include <execinfo.h>
#include <signal.h>
#include <dirent.h>
#include <sys/uio.h>
#include <link.h>
#include <dlfcn.h>
#include <sys/syscall.h>

static uintptr_t s_kz_exe_base;
static int kz_phdr_cb(struct dl_phdr_info* info, size_t, void*)
{
    if (!info->dlpi_name || !info->dlpi_name[0]) { s_kz_exe_base = info->dlpi_addr; return 1; }
    return 0;
}

static void kz_bt_handler(int)
{
    void* fr[48];
    int n = backtrace(fr, 48);
    char line[1024];
    int len = snprintf(line, sizeof line, "[kzbt] tid=%ld comm=", (long)syscall(SYS_gettid));
    char comm[32] = {0};
    pthread_getname_np(pthread_self(), comm, sizeof comm);
    len += snprintf(line + len, sizeof line - len, "%s:", comm);
    /* Each frame as <file tag><offset>: "e" = the engine exe, "m" = the game module (.so), so
     * tools/kz_symbolize.py resolves it against the right binary. */
    for (int i = 1; i < n && len < (int)sizeof line - 32; i++) {
        Dl_info di;
        if (dladdr(fr[i], &di) && di.dli_fbase) {
            const char* nm = di.dli_fname ? strrchr(di.dli_fname, '/') : nullptr;
            const unsigned long off = (unsigned long)((uintptr_t)fr[i] - (uintptr_t)di.dli_fbase);
            if (nm && strstr(nm, "Infamous2Game")) len += snprintf(line + len, sizeof line - len, " m%lx", off);
            else if (nm && strstr(nm, ".so"))       len += snprintf(line + len, sizeof line - len, " %s+%lx%s%s", nm + 1, off,
                                                                    di.dli_sname ? ":" : "", di.dli_sname ? di.dli_sname : "");
            else                                    len += snprintf(line + len, sizeof line - len, " e%lx", off);
        } else {
            len += snprintf(line + len, sizeof line - len, " ?%lx", (unsigned long)(uintptr_t)fr[i]);
        }
    }
    line[len++] = '\n';
    if (write(2, line, len) < 0) {}
}

/* KZ_BT_EVERY=<s>: repeat the dump every <s> seconds after the first (a session the user drives:
 * whatever froze, the last round before they closed the window shows where). */
static void* kz_bt_thread(void* arg)
{
    sleep((unsigned)(uintptr_t)arg);
    dl_iterate_phdr(kz_phdr_cb, nullptr);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = kz_bt_handler;
    sigaction(SIGRTMIN + 5, &sa, nullptr);
    const char* ev = getenv("KZ_BT_EVERY");
    const unsigned every = ev ? (unsigned)atoi(ev) : 0;
    for (unsigned round = 1;; round++) {
        fprintf(stderr, "[kzbt-round] %u\n", round);
        pid_t pid = getpid(), self = (pid_t)syscall(SYS_gettid);
        DIR* d = opendir("/proc/self/task");
        if (!d) return nullptr;
        while (struct dirent* e = readdir(d)) {
            pid_t t = (pid_t)atoi(e->d_name);
            if (t <= 0 || t == self) continue;
            syscall(SYS_tgkill, pid, t, SIGRTMIN + 5);
            usleep(20000);
        }
        closedir(d);
        if (!every) break;
        sleep(every);
    }
    return nullptr;
}

/* KZ_BT_TRIGGER=<file>: the handler is armed at startup, and every time <file> appears
 * (touch it while the game is frozen) it is removed and every thread prints its stack. */
static void* kz_dump_thread(void* arg);
static void kz_bt_all_threads(void)
{
    fprintf(stderr, "[kzbt-round] trigger\n");
    pid_t pid = getpid(), self = (pid_t)syscall(SYS_gettid);
    DIR* d = opendir("/proc/self/task");
    if (!d) return;
    while (struct dirent* e = readdir(d)) {
        pid_t t = (pid_t)atoi(e->d_name);
        if (t <= 0 || t == self) continue;
        syscall(SYS_tgkill, pid, t, SIGRTMIN + 5);
        usleep(20000);
    }
    closedir(d);
}
static void* kz_bt_trigger_thread(void* arg)
{
    const char* path = (const char*)arg;
    pthread_setname_np(pthread_self(), "kz bt trigger");
    for (;;) {
        sleep(1);
        if (access(path, F_OK) == 0) { unlink(path); kz_bt_all_threads(); sleep(1); kz_dump_thread(nullptr); }
    }
    return nullptr;
}

__attribute__((constructor)) static void kz_bt_start(void)
{
    if (const char* tp = getenv("KZ_BT_TRIGGER")) {
        if (*tp) {
            dl_iterate_phdr(kz_phdr_cb, nullptr);
            struct sigaction sa; memset(&sa, 0, sizeof sa);
            sa.sa_handler = kz_bt_handler;
            sigaction(SIGRTMIN + 5, &sa, nullptr);
            unlink(tp);
            pthread_t th;
            if (pthread_create(&th, nullptr, kz_bt_trigger_thread, (void*)tp) == 0) pthread_detach(th);
        }
    }
    const char* e = getenv("KZ_BT_AT");
    unsigned s = e ? (unsigned)atoi(e) : 0;
    if (!s) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, kz_bt_thread, (void*)(uintptr_t)s) == 0) pthread_detach(th);
}
#endif

/* ---------------------------------------------------------------------------
 * KZ_WATCH_EA=<hex guest EA>: a hardware write watchpoint (perf breakpoint, 8 bytes) on
 * that guest address, inherited by every thread the main thread creates afterwards. Each
 * write is reported (thread, value, host backtrace with lifted function names) -- writes
 * by the main thread only when the value looks like the (sin, cos) float pair that
 * clobbered func_0089D804's count slot at 0x0FEFF4D8. Armed from ppu_run (engine).
 * -------------------------------------------------------------------------*/
#if !defined(_WIN32) && !defined(__ANDROID__)
#include <errno.h>
#include <linux/perf_event.h>
#include <linux/hw_breakpoint.h>
static uint64_t s_kzw_host; static uint32_t s_kzw_ea; static pid_t s_kzw_main;
static volatile int s_kzw_n;
static void kz_watch_trap(int, siginfo_t* si, void*)
{
    if (!s_kzw_host) return;
    const uint8_t* p = (const uint8_t*)(uintptr_t)s_kzw_host;
    const uint32_t hi = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
    const uint32_t lo = ((uint32_t)p[4] << 24) | ((uint32_t)p[5] << 16) | ((uint32_t)p[6] << 8) | p[7];
    const pid_t tid = (pid_t)syscall(SYS_gettid);
    /* only the clobber's shape: (small float, ~1.0f) -- the (sin, cos) of a small angle */
    if ((lo & 0xFF000000u) != 0x3F000000u || hi < 0x30000000u || hi >= 0x3C000000u) return;
    void* fr[40]; int n = backtrace(fr, 40);
    /* one report per distinct (thread kind, 3 innermost frames) */
    static uintptr_t seen[256][4]; static int nseen;
    uintptr_t key[4] = { (uintptr_t)(tid == s_kzw_main), n > 1 ? (uintptr_t)fr[1] : 0, n > 2 ? (uintptr_t)fr[2] : 0, n > 3 ? (uintptr_t)fr[3] : 0 };
    for (int i = 0; i < nseen; i++) if (!memcmp(seen[i], key, sizeof key)) return;
    if (nseen >= 256) return;
    memcpy(seen[nseen++], key, sizeof key);
    char line[1400]; int len = snprintf(line, sizeof line, "[kzbt] tid=%ld comm=kzwatch-%s-%08X-%08X:",
                                        (long)tid, tid == s_kzw_main ? "main" : "other", hi, lo);
    for (int i = 1; i < n && len < (int)sizeof line - 40; i++) {
        Dl_info di;
        if (dladdr(fr[i], &di) && di.dli_fbase) {
            const char* nm = di.dli_fname ? strrchr(di.dli_fname, '/') : nullptr;
            const unsigned long off = (unsigned long)((uintptr_t)fr[i] - (uintptr_t)di.dli_fbase);
            if (nm && strstr(nm, "Infamous2Game")) len += snprintf(line + len, sizeof line - len, " m%lx", off);
            else if (nm && strstr(nm, ".so"))       len += snprintf(line + len, sizeof line - len, " %s+%lx", nm + 1, off);
            else                                    len += snprintf(line + len, sizeof line - len, " e%lx", off);
        }
    }
    line[len++] = '\n';
    if (write(2, line, len) < 0) {}
    (void)si;
}
/* KZ_WATCHR_TRIGGER=<file>: while the game runs, write "<hex guest EA> [seconds]" (or "pad": the
 * game's copy of port 0's digital buttons, **(u32*)0x00BDB7D8 + 0x198) to the file and every thread
 * gets a hardware read/write breakpoint (perf, 2 bytes) on it for that long (default 8 s). Each
 * distinct host call chain that touches it is reported once as a [kzbt] line (tools/kz_symbolize.py
 * names the lifted functions), with the value it saw. */
static uint64_t s_kzr_host; static volatile int s_kzr_on; static uint32_t s_kzr_mask; static unsigned long s_kzr_hits; static int s_kzr_exec;
extern "C" uint32_t ppu_vm_size;                            /* guest memory size (0 = 4 GB) */
extern "C" __thread void* g_active_ctx;                       /* the running guest thread's ppu_context */
extern "C" void ppu_dump_guest_stack(void*, const char*);    /* its guest call chain (ppu_loader.cpp) */
extern "C" void kz_coh_stats(void);                          /* spu_coherency.c: reserved-page ages */
extern "C" void kz_store_stats(double secs);                 /* spu_coherency.c: careful stores per page */
extern "C" unsigned kz_coh_expire(int age_s);                /* spu_coherency.c: stale reservation marks cleared */
static void kz_watchr_trap(int, siginfo_t*, void*)
{
    if (!s_kzr_on) return;
    __atomic_add_fetch(&s_kzr_hits, 1, __ATOMIC_RELAXED);
    if (s_kzr_exec) {   /* an execute breakpoint on lifted code: the guest call chain, first 6 hits */
        if (s_kzr_hits <= 6) {
            char l[96]; const int n = snprintf(l, sizeof l, "[kzexec] hit %lu tid=%ld\n", s_kzr_hits, (long)syscall(SYS_gettid));
            if (write(2, l, n) < 0) {}
            if (g_active_ctx) ppu_dump_guest_stack(g_active_ctx, "kzexec");
        }
        return;
    }
    /* read the watched word through the kernel: a user load here would hit the breakpoint again
     * (SIGTRAP is blocked in the handler, so it re-fires on return: an endless trap loop) */
    uint8_t p[4] = {0};
    { struct iovec lo = { p, 4 }, re = { (void*)(uintptr_t)s_kzr_host, 4 };
      if (process_vm_readv(getpid(), &lo, 1, &re, 1, 0) != 4) return; }
    const unsigned v = ((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
    if (s_kzr_mask && !(v & s_kzr_mask)) return;   /* only while the watched bits are set */
    void* fr[40]; int n = backtrace(fr, 40);
    static uintptr_t seen[512][4]; static int nseen;
    uintptr_t key[4] = { n > 1 ? (uintptr_t)fr[1] : 0, n > 2 ? (uintptr_t)fr[2] : 0, n > 3 ? (uintptr_t)fr[3] : 0, n > 4 ? (uintptr_t)fr[4] : 0 };
    for (int i = 0; i < nseen; i++) if (!memcmp(seen[i], key, sizeof key)) return;
    if (nseen >= 512) return;
    memcpy(seen[nseen++], key, sizeof key);
    char line[1400]; int len = snprintf(line, sizeof line, "[kzbt] tid=%ld comm=kzwatchr-%08X:", (long)syscall(SYS_gettid), v);
    for (int i = 1; i < n && len < (int)sizeof line - 40; i++) {
        Dl_info di;
        if (dladdr(fr[i], &di) && di.dli_fbase) {
            const char* nm = di.dli_fname ? strrchr(di.dli_fname, '/') : nullptr;
            const unsigned long off = (unsigned long)((uintptr_t)fr[i] - (uintptr_t)di.dli_fbase);
            if (nm && strstr(nm, "Infamous2Game")) len += snprintf(line + len, sizeof line - len, " m%lx", off);
            else if (nm && strstr(nm, ".so"))       len += snprintf(line + len, sizeof line - len, " %s+%lx", nm + 1, off);
            else                                    len += snprintf(line + len, sizeof line - len, " e%lx", off);
        }
    }
    line[len++] = '\n';
    if (write(2, line, len) < 0) {}
    if (g_active_ctx) ppu_dump_guest_stack(g_active_ctx, "kzwatchr");
}
/* Function coverage for an instrumented lift (PPU_MM_SNAP -> KZ_COV_HOOK): every lifted function
 * registers its counter on its first call. "cov start" zeroes them, "cov dump <file>" writes
 * "<count> <name>" for every function that ran since -- two windows (idle / a button held) diffed
 * name the code a button reaches. */
static struct { const char* name; unsigned int* n; } s_kzcov[200000];
static volatile int s_kzcov_n;
static int s_kzcov_lk;
extern "C" __attribute__((visibility("default"))) void kz_cov_reg(const char* name, unsigned int* n)
{
    while (__atomic_exchange_n(&s_kzcov_lk, 1, __ATOMIC_ACQUIRE)) {}
    if (s_kzcov_n < 200000) { s_kzcov[s_kzcov_n].name = name; s_kzcov[s_kzcov_n].n = n; s_kzcov_n++; }
    __atomic_store_n(&s_kzcov_lk, 0, __ATOMIC_RELEASE);
}
static void kz_cov_cmd(char* arg)
{
    if (!strncmp(arg, "start", 5)) {
        for (int i = 0; i < s_kzcov_n; i++) *s_kzcov[i].n = 0;
        fprintf(stderr, "[kzcov] start (%d functions known)\n", s_kzcov_n);
    } else if (!strncmp(arg, "dump ", 5)) {
        char* fn = arg + 5; fn[strcspn(fn, "\r\n ")] = 0;
        FILE* f = fopen(fn, "w"); int k = 0;
        for (int i = 0; f && i < s_kzcov_n; i++) if (*s_kzcov[i].n) { fprintf(f, "%u %s\n", *s_kzcov[i].n, s_kzcov[i].name); k++; }
        if (f) fclose(f);
        fprintf(stderr, "[kzcov] dump %s: %d functions ran\n", fn, k);
    }
}
static void* kz_watchr_thread(void* arg)
{
    const char* tf = (const char*)arg;
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = kz_watchr_trap; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    static int expire = -1;
    if (expire < 0) { const char* e = getenv("KZ_COH_EXPIRE"); expire = !(e && *e == '0'); }
    unsigned tick = 0, total = 0;
    for (;;) {
        usleep(300000);
        if (expire && (++tick % 7u) == 0) {   /* ~2 s: stale reservation marks back to the fast path */
            const unsigned n = kz_coh_expire(3);
            total += n;
            if (n && total <= 2000) fprintf(stderr, "[kzcoh] expired %u stale reserved pages (%u so far)\n", n, total);
        }
        FILE* f = fopen(tf, "r"); if (!f) continue;
        char buf[512] = {0}; if (!fgets(buf, sizeof buf, f)) buf[0] = 0; fclose(f); remove(tf);
        /* "exec <hex offset in the game module> [seconds]": a hardware execute breakpoint there */
        s_kzr_exec = 0;
        if (!strncmp(buf, "exec ", 5)) {
            char* e3; const unsigned long off = strtoul(buf + 5, &e3, 16);
            int secs = (int)strtol(e3, nullptr, 10); if (secs <= 0) secs = 10;
            uint64_t base = 0; const char* mp0 = getenv("PS3_GAME_MODULE"); char mpr[PATH_MAX]; const char* mp = mp0 && realpath(mp0, mpr) ? mpr : mp0;   /* maps has the resolved path */
            FILE* mf = fopen("/proc/self/maps", "r"); char ml[600];
            while (mf && fgets(ml, sizeof ml, mf)) {
                unsigned long lo, fo; char path[400] = {0};
                if (sscanf(ml, "%lx-%*lx %*s %lx %*s %*s %399s", &lo, &fo, path) == 3 && fo == 0 && mp && !strcmp(path, mp)) { base = lo; break; }
            }
            if (mf) fclose(mf);
            if (!base) { fprintf(stderr, "[kzexec] module base not found\n"); continue; }
            s_kzr_exec = 1; s_kzr_hits = 0; s_kzr_mask = 0;
            sigaction(SIGTRAP, &sa, nullptr);
            static long xf[512]; int nx = 0;
            DIR* d2 = opendir("/proc/self/task"); struct dirent* de2;
            while (d2 && (de2 = readdir(d2)) && nx < 512) {
                const long tid = strtol(de2->d_name, nullptr, 10); if (tid <= 0) continue;
                struct perf_event_attr a; memset(&a, 0, sizeof a);
                a.type = PERF_TYPE_BREAKPOINT; a.size = sizeof a;
                a.bp_type = HW_BREAKPOINT_X; a.bp_addr = base + off; a.bp_len = sizeof(long);
                a.sample_period = 1; a.exclude_kernel = 1; a.exclude_hv = 1; a.sigtrap = 1; a.remove_on_exec = 1;
                const long fd = syscall(SYS_perf_event_open, &a, (pid_t)tid, -1, -1, 0);
                if (fd >= 0) xf[nx++] = fd;
            }
            if (d2) closedir(d2);
            s_kzr_on = 1;
            fprintf(stderr, "[kzexec] module+%lx (host %p): %d threads armed for %d s\n", off, (void*)(uintptr_t)(base + off), nx, secs);
            sleep((unsigned)secs);
            s_kzr_on = 0;
            for (int i = 0; i < nx; i++) close((int)xf[i]);
            fprintf(stderr, "[kzexec] off: %lu hits\n", s_kzr_hits); s_kzr_hits = 0; s_kzr_exec = 0;
            continue;
        }
        uint32_t ea; char* ep = buf;
        if (!strncmp(buf, "cov ", 4)) { kz_cov_cmd(buf + 4); continue; }
        if (!strncmp(buf, "cohstat", 7)) { kz_coh_stats(); continue; }
        if (!strncmp(buf, "storestat", 9)) {   /* zero, wait N s (default 3), report */
            int secs = atoi(buf + 9); if (secs <= 0) secs = 3;
            kz_store_stats(1.0); sleep((unsigned)secs); kz_store_stats((double)secs); continue; }
        /* "find <hex value> [<hex value>...]": every aligned guest word in the heaps (0x10000000..0x10800000,
         * 0x30000000..0x50000000) equal to one of them -- objects by their vtable pointer */
        if (!strncmp(buf, "find ", 5)) {
            uint32_t want[8]; int nw = 0; char* q = buf + 5;
            while (nw < 8) { char* e2; const unsigned long v = strtoul(q, &e2, 16); if (e2 == q) break; want[nw++] = (uint32_t)v; q = e2; }
            static const uint32_t rg[2][2] = { { 0x00010000u, 0x0FF00000u }, { 0x0FF00000u, 0xD0000000u } };   /* the whole user space */
            int hits = 0;
            for (int r = 0; r < 2; r++)
                for (uint32_t a = rg[r][0]; a < rg[r][1] && hits < 2000; a += 4) {
                    if ((a & 0xFFFFFu) == 0 && ppu_vm_size && a >= ppu_vm_size) break;
                    const uint8_t* m = vm_base + a;
                    const uint32_t w = ((uint32_t)m[0] << 24) | ((uint32_t)m[1] << 16) | ((uint32_t)m[2] << 8) | m[3];
                    for (int i = 0; i < nw; i++) if (w == want[i]) { fprintf(stderr, "[kzfind] %08X at %08X\n", w, a); hits++; }
                }
            fprintf(stderr, "[kzfind] done, %d hits\n", hits);
            continue;
        }
        /* "peek <spec> [seconds] [words]": no breakpoint -- sample the words every 2 ms and log each change */
        const int peek = !strncmp(buf, "peek ", 5);
        if (peek) { memmove(buf, buf + 5, strlen(buf + 5) + 1); }
        if (!strncmp(buf, "pad", 3)) {
            /* TOC slot -> the variable -> the pad block (func_0058157C: r31 = [r2-0x4B50], base = [r31]) */
            const uint8_t* q = vm_base + 0x00BDB7D8u;
            const uint32_t var = ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3];
            q = vm_base + var;
            ea = (((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3]); ep = buf + 3;
            if (*ep == '+') ea += (uint32_t)strtoul(ep + 1, &ep, 16); else ea += 0x198u;   /* "pad+<hex offset>" */
        } else ea = (uint32_t)strtoul(buf, &ep, 16);
        int secs = (int)strtol(ep, &ep, 10); if (secs <= 0) secs = 8;
        if (peek) {
            int nw = (int)strtol(ep, nullptr, 10); if (nw <= 0 || nw > 16) nw = 4;
            uint32_t last[16]; memset(last, 0xFF, sizeof last);
            struct timespec t0, t; clock_gettime(CLOCK_MONOTONIC, &t0);
            fprintf(stderr, "[kzpeek] guest %08X, %d words, %d s\n", ea, nw, secs);
            for (;;) {
                clock_gettime(CLOCK_MONOTONIC, &t);
                const double el = (double)(t.tv_sec - t0.tv_sec) + (double)(t.tv_nsec - t0.tv_nsec) * 1e-9;
                if (el > secs) break;
                int ch = 0; uint32_t now[16];
                for (int i = 0; i < nw; i++) { const uint8_t* q = vm_base + ea + 4u * i;
                    now[i] = ((uint32_t)q[0] << 24) | ((uint32_t)q[1] << 16) | ((uint32_t)q[2] << 8) | q[3]; if (now[i] != last[i]) ch = 1; }
                if (ch) { char l[400]; int n = snprintf(l, sizeof l, "[kzpeek] t=%.3f", el);
                    for (int i = 0; i < nw; i++) n += snprintf(l + n, sizeof l - n, " %08X", now[i]);
                    fprintf(stderr, "%s\n", l); memcpy(last, now, sizeof now); }
                usleep(2000);
            }
            fprintf(stderr, "[kzpeek] off\n");
            continue;
        }
        s_kzr_mask = (uint32_t)strtoul(ep, nullptr, 16);   /* "pad+4 20 8000": report only with those bits set */
        s_kzr_host = (uint64_t)(uintptr_t)(vm_base + ea);
        sigaction(SIGTRAP, &sa, nullptr);
        static long fds[512]; int nf = 0;
        DIR* d = opendir("/proc/self/task");
        struct dirent* de;
        while (d && (de = readdir(d)) && nf < 512) {
            const long tid = strtol(de->d_name, nullptr, 10); if (tid <= 0) continue;
            struct perf_event_attr a; memset(&a, 0, sizeof a);
            a.type = PERF_TYPE_BREAKPOINT; a.size = sizeof a;
            a.bp_type = HW_BREAKPOINT_RW; a.bp_addr = s_kzr_host & ~3ull; a.bp_len = HW_BREAKPOINT_LEN_4;
            a.sample_period = 1; a.exclude_kernel = 1; a.exclude_hv = 1; a.sigtrap = 1; a.remove_on_exec = 1;
            const long fd = syscall(SYS_perf_event_open, &a, (pid_t)tid, -1, -1, 0);
            if (fd >= 0) fds[nf++] = fd;
        }
        if (d) closedir(d);
        s_kzr_on = 1;
        fprintf(stderr, "[kzwatchr] guest %08X (host %p): %d threads armed for %d s, mask %08X\n", ea, (void*)(uintptr_t)s_kzr_host, nf, secs, s_kzr_mask);
        sleep((unsigned)secs);
        s_kzr_on = 0;
        for (int i = 0; i < nf; i++) close((int)fds[i]);
        fprintf(stderr, "[kzwatchr] off: %lu traps\n", s_kzr_hits); s_kzr_hits = 0;
    }
    return nullptr;
}
extern "C" void kz_watch_arm_main(void)
{
    { const char* rt = getenv("KZ_WATCHR_TRIGGER");
      if (rt && *rt) { pthread_t th; if (pthread_create(&th, nullptr, kz_watchr_thread, (void*)rt) == 0) pthread_detach(th); } }
    const char* e = getenv("KZ_WATCH_EA");
    if (!e || !*e) return;
    s_kzw_ea = (uint32_t)strtoul(e, nullptr, 16);
    s_kzw_host = (uint64_t)(uintptr_t)(vm_base + s_kzw_ea);
    s_kzw_main = (pid_t)syscall(SYS_gettid);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = kz_watch_trap; sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGTRAP, &sa, nullptr);
    struct perf_event_attr a; memset(&a, 0, sizeof a);
    a.type = PERF_TYPE_BREAKPOINT; a.size = sizeof a;
    a.bp_type = HW_BREAKPOINT_W; a.bp_addr = s_kzw_host; a.bp_len = HW_BREAKPOINT_LEN_8;
    a.sample_period = 1; a.exclude_kernel = 1; a.exclude_hv = 1;
    a.inherit = 1; a.inherit_thread = 1; a.sigtrap = 1; a.remove_on_exec = 1;
    long fd = syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
    fprintf(stderr, "[kzwatch] armed on guest %08X (host %p): fd=%ld%s%s\n", s_kzw_ea, (void*)(uintptr_t)s_kzw_host, fd,
            fd < 0 ? " errno=" : "", fd < 0 ? strerror(errno) : "");
}
#endif

#ifdef __ANDROID__
#include <malloc.h>

extern "C" unsigned kz_coh_expire(int age_s);
extern "C" void rsx_vulkan_request_trim_memory(int level);
struct rsx_vk_android_stats {
    unsigned gpu_mb, peak_mb;
    unsigned vram_allocs, vram_fails, vram_lost;
    unsigned ts_blocks, ts_live;
    unsigned vb_chunks, vb_live, vb_mb;
    unsigned arenas_mb;
    unsigned pipes_main, pipes_bg, smod_cnt;
    unsigned scm_kb, fb_count;
    unsigned tex_entries, tex_mb;
    unsigned long long tex_dropped;
    unsigned vc_entries, vc_mb, ic_entries, ic_mb;
    unsigned long long flushes, draws;
    unsigned dsets, dead_img, dead_fb, dead_vb;
    unsigned scalar_fp, scalar_vp, scalar_regs;
    unsigned pipes_live, pipes_big, pipes_evicted;
    unsigned long long presents, gpu_wait_ns, flush_wait_ns, acq_wait_ns, tq_wait_ns;
    unsigned long long vc_hit, vc_new, ic_hit, pair_hit, fd_fast, vc_hashed_kb, ic_hashed_kb;
    unsigned spv_opt_n;
    unsigned long long spv_opt_in_kb, spv_opt_out_kb;
};
extern "C" void rsx_vulkan_android_mem_stats_ex(rsx_vk_android_stats* out);
extern "C" unsigned long long kz_android_drain_ns(void);
extern "C" unsigned long long kz_android_pres_ns(void);
extern "C" unsigned long long kz_android_kickw_ns(void);
extern "C" unsigned long long rsx_vk_tq_busy_ns(void);
extern "C" void spu_kz_atomic_read(unsigned long long*, unsigned long long*, unsigned long long*, unsigned long long*);
extern "C" void spu_kz_ib_read(unsigned long long*, unsigned long long*, unsigned long long*, unsigned long long*);
extern "C" void spu_kz_snapshot_pcs(char* out, size_t cap);
extern "C" void spu_interp_perf_read(unsigned long long* steps, unsigned long long* ns, unsigned long long* entries);
extern "C" unsigned long long rsx_wt_fault_count(void);

static void kz_android_purge_heap(int aggressive)
{
#if defined(M_PURGE_ALL)
    if (aggressive) { mallopt(M_PURGE_ALL, 0); return; }
#endif
#if defined(M_PURGE)
    mallopt(M_PURGE, 0);
#else
    (void)aggressive;
#endif
}

struct kz_meminfo {
    long total_kb, free_kb, avail_kb, cached_kb, sunreclaim_kb, slab_kb;
    long pagetables_kb, shmem_kb, swap_total_kb, swap_free_kb, cma_free_kb;
    long kgsl_kb, gpu_total_kb;
    char vendor[192];
};

static void kz_android_read_meminfo_full(kz_meminfo* out)
{
    memset(out, 0, sizeof *out);
    out->total_kb = out->free_kb = out->avail_kb = out->cached_kb = -1;
    out->sunreclaim_kb = out->slab_kb = out->pagetables_kb = -1;
    out->shmem_kb = out->swap_total_kb = out->swap_free_kb = out->cma_free_kb = -1;
    out->kgsl_kb = out->gpu_total_kb = -1;
    size_t vlen = 0;
    if (FILE* mf = fopen("/proc/meminfo", "r")) {
        char line[192];
        while (fgets(line, sizeof line, mf)) {
            char key[64];
            long val = 0;
            if (sscanf(line, "%63[^:]: %ld", key, &val) != 2) continue;
            if (!strcmp(key, "MemTotal")) out->total_kb = val;
            else if (!strcmp(key, "MemFree")) out->free_kb = val;
            else if (!strcmp(key, "MemAvailable")) out->avail_kb = val;
            else if (!strcmp(key, "Cached")) out->cached_kb = val;
            else if (!strcmp(key, "SUnreclaim")) out->sunreclaim_kb = val;
            else if (!strcmp(key, "Slab")) out->slab_kb = val;
            else if (!strcmp(key, "PageTables")) out->pagetables_kb = val;
            else if (!strcmp(key, "Shmem")) out->shmem_kb = val;
            else if (!strcmp(key, "SwapTotal")) out->swap_total_kb = val;
            else if (!strcmp(key, "SwapFree")) out->swap_free_kb = val;
            else if (!strcmp(key, "CmaFree")) out->cma_free_kb = val;
            else if (val > 0 && (!strncmp(key, "Kgsl", 4) || !strncmp(key, "Gpu", 3) ||
                                 !strncmp(key, "Ion", 3) || !strncmp(key, "Dma", 3) ||
                                 !strncmp(key, "Rbin", 4))) {
                if (!strcmp(key, "KgslShmemUsage")) out->kgsl_kb = val;
                else if (!strcmp(key, "GpuTotal")) out->gpu_total_kb = val;
                if (vlen + 48 < sizeof out->vendor) {
                    int w = snprintf(out->vendor + vlen, sizeof out->vendor - vlen,
                                     "%s%s=%ldMB", vlen ? " " : "", key, val >> 10);
                    if (w > 0) vlen += (size_t)w;
                }
            }
        }
        fclose(mf);
    }
}

static long kz_android_read_vsz_kb(void)
{
    static long pg_kb = 0;
    if (!pg_kb) { long p = sysconf(_SC_PAGESIZE); pg_kb = p > 0 ? (p >> 10) : 4; }
    long vsz = -1;
    if (FILE* f = fopen("/proc/self/statm", "r")) {
        unsigned long long s = 0;
        if (fscanf(f, "%llu", &s) == 1) vsz = (long)(s * (unsigned long long)pg_kb);
        fclose(f);
    }
    return vsz;
}

static void kz_android_log_mem(unsigned elapsed, const char* tag, const kz_meminfo& mi,
                               long* io_last_vsz_kb, long* io_last_avail_kb)
{
    long rss_kb = -1, anon_kb = -1, file_kb = -1, shm_kb = -1;
    long hwm_kb = -1, swp_kb = -1, vsz_kb = -1, pte_kb = -1;
    char thr[16] = "?";
    if (FILE* sf = fopen("/proc/self/status", "r")) {
        char line[192];
        while (fgets(line, sizeof line, sf)) {
            if (!strncmp(line, "VmRSS:", 6)) sscanf(line + 6, "%ld", &rss_kb);
            else if (!strncmp(line, "RssAnon:", 8)) sscanf(line + 8, "%ld", &anon_kb);
            else if (!strncmp(line, "RssFile:", 8)) sscanf(line + 8, "%ld", &file_kb);
            else if (!strncmp(line, "RssShmem:", 9)) sscanf(line + 9, "%ld", &shm_kb);
            else if (!strncmp(line, "VmHWM:", 6)) sscanf(line + 6, "%ld", &hwm_kb);
            else if (!strncmp(line, "VmSwap:", 7)) sscanf(line + 7, "%ld", &swp_kb);
            else if (!strncmp(line, "VmSize:", 7)) sscanf(line + 7, "%ld", &vsz_kb);
            else if (!strncmp(line, "VmPTE:", 6)) sscanf(line + 6, "%ld", &pte_kb);
            else if (!strncmp(line, "Threads:", 8)) sscanf(line + 8, "%15s", thr);
        }
        fclose(sf);
    }
    long pss_kb = -1, pd_kb = -1, swppss_kb = -1;
    if (FILE* rf = fopen("/proc/self/smaps_rollup", "r")) {
        char line[192];
        while (fgets(line, sizeof line, rf)) {
            if (!strncmp(line, "Pss:", 4)) sscanf(line + 4, "%ld", &pss_kb);
            else if (!strncmp(line, "Private_Dirty:", 14)) sscanf(line + 14, "%ld", &pd_kb);
            else if (!strncmp(line, "SwapPss:", 8)) sscanf(line + 8, "%ld", &swppss_kb);
        }
        fclose(rf);
    }
    const struct mallinfo2 m = mallinfo2();
    long dvsz_mb = 0, davail_mb = 0;
    if (io_last_vsz_kb) {
        if (*io_last_vsz_kb >= 0 && vsz_kb >= 0) dvsz_mb = (vsz_kb - *io_last_vsz_kb) >> 10;
        if (vsz_kb >= 0) *io_last_vsz_kb = vsz_kb;
    }
    if (io_last_avail_kb) {
        if (*io_last_avail_kb >= 0 && mi.avail_kb >= 0) davail_mb = (mi.avail_kb - *io_last_avail_kb) >> 10;
        if (mi.avail_kb >= 0) *io_last_avail_kb = mi.avail_kb;
    }
    char pss_s[24] = "?", pd_s[24] = "?", swppss_s[24] = "?";
    if (pss_kb >= 0) snprintf(pss_s, sizeof pss_s, "%ld", pss_kb >> 10);
    if (pd_kb >= 0) snprintf(pd_s, sizeof pd_s, "%ld", pd_kb >> 10);
    if (swppss_kb >= 0) snprintf(swppss_s, sizeof swppss_s, "%ld", swppss_kb >> 10);

    rsx_vk_android_stats vk;
    rsx_vulkan_android_mem_stats_ex(&vk);
    fprintf(stderr,
            "[kzmem] %us (%s) RSS=%ldMB(a=%ld f=%ld s=%ld pss=%s pd=%s) HWM=%ldMB "
            "Swp=%ldMB(pss=%s) Vsz=%ldMB(d=%+ldMB) PTE=%ldkB Thr=%s mal=%llu/%llu/%lluMB | "
            "Avail=%ldMB(d=%+ldMB) Free=%ldMB Cach=%ldMB SUnr=%ldMB SwpFree=%ldMB %s\n",
            elapsed, tag,
            rss_kb >= 0 ? (rss_kb >> 10) : -1,
            anon_kb >= 0 ? (anon_kb >> 10) : -1,
            file_kb >= 0 ? (file_kb >> 10) : -1,
            shm_kb >= 0 ? (shm_kb >> 10) : -1,
            pss_s, pd_s,
            hwm_kb >= 0 ? (hwm_kb >> 10) : -1,
            swp_kb >= 0 ? (swp_kb >> 10) : -1, swppss_s,
            vsz_kb >= 0 ? (vsz_kb >> 10) : -1, dvsz_mb,
            pte_kb, thr,
            (unsigned long long)(m.uordblks >> 20),
            (unsigned long long)(m.hblkhd >> 20),
            (unsigned long long)(m.fordblks >> 20),
            mi.avail_kb >= 0 ? (mi.avail_kb >> 10) : -1, davail_mb,
            mi.free_kb >= 0 ? (mi.free_kb >> 10) : -1,
            mi.cached_kb >= 0 ? (mi.cached_kb >> 10) : -1,
            mi.sunreclaim_kb >= 0 ? (mi.sunreclaim_kb >> 10) : -1,
            mi.swap_free_kb >= 0 ? (mi.swap_free_kb >> 10) : -1,
            mi.vendor);
    fprintf(stderr,
            "[kzvk] %us GPU=%uMB(pk=%uMB n=%u f=%u l=%u) ts=%uMB(%u) vb=%uMB(%uchk,%u) "
            "ar=%uMB pipes=%u+%u(live=%u,big=%u,ev=%u,smod=%u,sc=%u+%u/%u) scm=%uKB fb=%u tex=%u(%uMB,drp=%llu) "
            "vc=%u(%uMB) ic=%u(%uMB) fl=%llu dr=%llu ds=%u dead=%u/%u/%u\n",
            elapsed, vk.gpu_mb, vk.peak_mb, vk.vram_allocs, vk.vram_fails, vk.vram_lost,
            vk.ts_blocks * 2u, vk.ts_live, vk.vb_mb, vk.vb_chunks, vk.vb_live,
            vk.arenas_mb, vk.pipes_main, vk.pipes_bg, vk.pipes_live, vk.pipes_big, vk.pipes_evicted, vk.smod_cnt,
            vk.scalar_fp, vk.scalar_vp, vk.scalar_regs, vk.scm_kb, vk.fb_count,
            vk.tex_entries, vk.tex_mb, vk.tex_dropped,
            vk.vc_entries, vk.vc_mb, vk.ic_entries, vk.ic_mb,
            vk.flushes, vk.draws, vk.dsets, vk.dead_img, vk.dead_fb, vk.dead_vb);
    {
        static unsigned s_prev_elapsed;
        static int s_perf_inited;
        const unsigned long long cur_drn = kz_android_drain_ns();
        const unsigned long long cur_prs = kz_android_pres_ns();
        const unsigned long long cur_kw = kz_android_kickw_ns();
        const unsigned long long cur_tqb = rsx_vk_tq_busy_ns();
        struct timespec _cpu_ts = { 0, 0 };
        clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &_cpu_ts);
        const unsigned long long cur_cpu = (unsigned long long)_cpu_ts.tv_sec * 1000000000ull + (unsigned long long)_cpu_ts.tv_nsec;
        unsigned long long cur_spu_st = 0, cur_spu_ns = 0, cur_spu_en = 0;
        spu_interp_perf_read(&cur_spu_st, &cur_spu_ns, &cur_spu_en);
        const unsigned long long cur_wtf = rsx_wt_fault_count();
        static unsigned long long s_p_pres, s_p_gpu, s_p_fl, s_p_acq, s_p_tq, s_p_drn, s_p_prs, s_p_kw, s_p_tqb, s_p_cpu, s_p_spus, s_p_spun, s_p_wtf, s_p_dr, s_p_fln;
        static unsigned long long s_p_vch, s_p_vcn, s_p_ich, s_p_prh, s_p_fd, s_p_vhk, s_p_ihk;
        if (s_perf_inited && elapsed > s_prev_elapsed) {
            const double dt_s = (double)(elapsed - s_prev_elapsed);
            const unsigned long long dpr = vk.presents - s_p_pres;
            const unsigned long long ddr = vk.draws - s_p_dr;
            const unsigned long long dfln = vk.flushes - s_p_fln;
            const double fps = dpr / dt_s;
            const double ms_fr = dpr ? (dt_s * 1000.0 / (double)dpr) : 0.0;
            const double gpu_ms = dpr ? ((double)(vk.gpu_wait_ns - s_p_gpu) / 1e6 / (double)dpr) : 0.0;
            const double fl_ms = dpr ? ((double)(vk.flush_wait_ns - s_p_fl) / 1e6 / (double)dpr) : 0.0;
            const double acq_ms = dpr ? ((double)(vk.acq_wait_ns - s_p_acq) / 1e6 / (double)dpr) : 0.0;
            const double tq_ms = dpr ? ((double)(vk.tq_wait_ns - s_p_tq) / 1e6 / (double)dpr) : 0.0;
            const double drn_ms = dpr ? ((double)(cur_drn - s_p_drn) / 1e6 / (double)dpr) : 0.0;
            const double prs_ms = dpr ? ((double)(cur_prs - s_p_prs) / 1e6 / (double)dpr) : 0.0;
            const double kw_ms = dpr ? ((double)(cur_kw - s_p_kw) / 1e6 / (double)dpr) : 0.0;
            const double tqb_ms = dpr ? ((double)(cur_tqb - s_p_tqb) / 1e6 / (double)dpr) : 0.0;
            const double cpu_ms = dpr ? ((double)(cur_cpu - s_p_cpu) / 1e6 / (double)dpr) : 0.0;
            const double spui_ms = dpr ? ((double)(cur_spu_ns - s_p_spun) / 1e6 / (double)dpr) : 0.0;
            const unsigned long long spui_k = dpr ? ((cur_spu_st - s_p_spus) / 1000ull / dpr) : 0ull;
            const double dr_fr = dpr ? ((double)ddr / (double)dpr) : 0.0;
            const double fl_fr = dpr ? ((double)dfln / (double)dpr) : 0.0;
            fprintf(stderr,
                    "[kzperf] %us fr=%llu(%.1ffps) ms/fr=%.1f gpu=%.1f fl=%.1f acq=%.1f tq=%.1f drn=%.1f prs=%.1f rsxW=%.1f tqB=%.1f cpu=%.1f spuI=%.1f(%lluk) wtF=%llu "
                    "dr/fr=%.0f fl/fr=%.2f vcH=%llu(+%llu) icH=%llu prH=%llu fd=%llu "
                    "hKB=%llu+%llu spv=%u(%llu->%lluKB)\n",
                    elapsed, dpr, fps, ms_fr, gpu_ms, fl_ms, acq_ms, tq_ms, drn_ms, prs_ms, kw_ms, tqb_ms, cpu_ms, spui_ms, spui_k, cur_wtf - s_p_wtf,
                    dr_fr, fl_fr,
                    vk.vc_hit - s_p_vch, vk.vc_new - s_p_vcn,
                    vk.ic_hit - s_p_ich, vk.pair_hit - s_p_prh, vk.fd_fast - s_p_fd,
                    vk.vc_hashed_kb - s_p_vhk, vk.ic_hashed_kb - s_p_ihk,
                    vk.spv_opt_n, vk.spv_opt_in_kb, vk.spv_opt_out_kb);
            /* Per-thread CPU breakdown via /proc/self/task/<tid>/stat (sampled every 10s). */
            {
                struct ThrPrev { int tid; unsigned long long ut; unsigned long long st; };
                static ThrPrev s_prev_thr[128];
                static int s_prev_n = 0;
                struct ThrCur { int tid; unsigned long long ut; unsigned long long st; unsigned long long dut; unsigned long long dst; unsigned long long dticks; char comm[20]; };
                ThrCur cur[128];
                int ncur = 0;
                const long hz = sysconf(_SC_CLK_TCK);
                DIR* td = opendir("/proc/self/task");
                if (td && hz > 0) {
                    struct dirent* de;
                    while ((de = readdir(td)) != nullptr && ncur < 128) {
                        int tid = atoi(de->d_name);
                        if (tid <= 0) continue;
                        char path[64], buf[512];
                        snprintf(path, sizeof path, "/proc/self/task/%d/stat", tid);
                        FILE* sf = fopen(path, "r");
                        if (!sf) continue;
                        size_t nr = fread(buf, 1, sizeof(buf) - 1, sf);
                        fclose(sf);
                        buf[nr] = 0;
                        char* lp = strchr(buf, '(');
                        char* rp = strrchr(buf, ')');
                        if (!lp || !rp || rp <= lp) continue;
                        size_t clen = (size_t)(rp - lp - 1);
                        if (clen >= sizeof(cur[ncur].comm)) clen = sizeof(cur[ncur].comm) - 1;
                        memcpy(cur[ncur].comm, lp + 1, clen);
                        cur[ncur].comm[clen] = 0;
                        unsigned long long ut = 0, st = 0;
                        int matched = sscanf(rp + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &ut, &st);
                        if (matched != 2) continue;
                        unsigned long long put = 0, pst = 0;
                        for (int i = 0; i < s_prev_n; i++) {
                            if (s_prev_thr[i].tid == tid) { put = s_prev_thr[i].ut; pst = s_prev_thr[i].st; break; }
                        }
                        unsigned long long dut = (ut >= put) ? (ut - put) : 0;
                        unsigned long long dst = (st >= pst) ? (st - pst) : 0;
                        cur[ncur].tid = tid;
                        cur[ncur].ut = ut;
                        cur[ncur].st = st;
                        cur[ncur].dut = dut;
                        cur[ncur].dst = dst;
                        cur[ncur].dticks = dut + dst;
                        ncur++;
                    }
                    closedir(td);
                    for (int i = 0; i < ncur; i++) {
                        s_prev_thr[i].tid = cur[i].tid;
                        s_prev_thr[i].ut = cur[i].ut;
                        s_prev_thr[i].st = cur[i].st;
                    }
                    s_prev_n = ncur;
                    for (int i = 1; i < ncur; i++) {
                        ThrCur key = cur[i];
                        int j = i - 1;
                        while (j >= 0 && cur[j].dticks < key.dticks) { cur[j + 1] = cur[j]; j--; }
                        cur[j + 1] = key;
                    }
                    char line[448];
                    int pos = snprintf(line, sizeof line, "[kzcpu] %us top:", elapsed);
                    int shown = 0;
                    for (int i = 0; i < ncur && shown < 8 && pos < (int)sizeof(line) - 48; i++) {
                        if (cur[i].dticks == 0) break;
                        double ms_f = dpr ? ((double)cur[i].dticks * 1000.0 / (double)hz / (double)dpr) : 0.0;
                        double pct = (double)cur[i].dticks * 100.0 / ((double)hz * dt_s);
                        double spct = cur[i].dticks ? ((double)cur[i].dst * 100.0 / (double)cur[i].dticks) : 0.0;
                        if (spct >= 5.0)
                            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %s=%.0fms(%.0f%%,s%.0f%%)", cur[i].comm, ms_f, pct, spct);
                        else
                            pos += snprintf(line + pos, sizeof(line) - (size_t)pos, " %s=%.0fms(%.0f%%)", cur[i].comm, ms_f, pct);
                        shown++;
                    }
                    unsigned long long cur_llar = 0, cur_pok = 0, cur_pfail = 0, cur_dma = 0;
                    spu_kz_atomic_read(&cur_llar, &cur_pok, &cur_pfail, &cur_dma);
                    static unsigned long long s_p_llar, s_p_pok, s_p_pfail, s_p_dma;
                    unsigned long long d_llar = cur_llar - s_p_llar, d_pok = cur_pok - s_p_pok, d_pfail = cur_pfail - s_p_pfail, d_dma = cur_dma - s_p_dma;
                    s_p_llar = cur_llar; s_p_pok = cur_pok; s_p_pfail = cur_pfail; s_p_dma = cur_dma;
                    unsigned long long cur_ibf = 0, cur_ibm = 0, cur_ibs = 0, cur_ibc = 0;
                    spu_kz_ib_read(&cur_ibf, &cur_ibm, &cur_ibs, &cur_ibc);
                    static unsigned long long s_p_ibf, s_p_ibm, s_p_ibs, s_p_ibc;
                    unsigned long long d_ibf = cur_ibf - s_p_ibf, d_ibm = cur_ibm - s_p_ibm, d_ibs = cur_ibs - s_p_ibs, d_ibc = cur_ibc - s_p_ibc;
                    s_p_ibf = cur_ibf; s_p_ibm = cur_ibm; s_p_ibs = cur_ibs; s_p_ibc = cur_ibc;
                    char spu_pcs[256];
                    spu_kz_snapshot_pcs(spu_pcs, sizeof spu_pcs);
                    fprintf(stderr, "%s | llar=%.1fk/fr pllc=%.1fk(f=%.1fk) dma=%.1fk/fr | ib=%.1fk/%.1fk/%.1fk(c=%.1fk) | spu: %s\n",
                            line,
                            dpr ? (double)d_llar / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_pok / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_pfail / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_dma / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_ibf / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_ibm / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_ibs / 1000.0 / (double)dpr : 0.0,
                            dpr ? (double)d_ibc / 1000.0 / (double)dpr : 0.0,
                            spu_pcs);
                }
            }
        }
        s_perf_inited = 1;
        s_prev_elapsed = elapsed;
        s_p_pres = vk.presents; s_p_gpu = vk.gpu_wait_ns; s_p_fl = vk.flush_wait_ns; s_p_acq = vk.acq_wait_ns;
        s_p_tq = vk.tq_wait_ns; s_p_drn = cur_drn; s_p_prs = cur_prs; s_p_kw = cur_kw; s_p_tqb = cur_tqb; s_p_cpu = cur_cpu; s_p_spus = cur_spu_st; s_p_spun = cur_spu_ns; s_p_wtf = cur_wtf;
        s_p_dr = vk.draws; s_p_fln = vk.flushes;
        s_p_vch = vk.vc_hit; s_p_vcn = vk.vc_new; s_p_ich = vk.ic_hit; s_p_prh = vk.pair_hit;
        s_p_fd = vk.fd_fast; s_p_vhk = vk.vc_hashed_kb; s_p_ihk = vk.ic_hashed_kb;
    }
    fflush(stderr);
}

static void kz_android_log_maps(unsigned elapsed, const char* tag)
{
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return;
    unsigned long long c_kgsl = 0, c_dma = 0, c_scudo = 0, c_dalvik = 0;
    unsigned long long c_dev = 0, c_file = 0, c_arw = 0, c_anone = 0;
    unsigned n_kgsl = 0, n_dma = 0, n_scudo = 0, n_dalvik = 0;
    unsigned n_dev = 0, n_file = 0, n_arw = 0, n_anone = 0;
    struct bucket { char name[44]; unsigned long long bytes; unsigned count; };
    bucket b[64];
    int nb = 0;
    memset(b, 0, sizeof b);
    char line[512];
    while (fgets(line, sizeof line, f)) {
        unsigned long long lo = 0, hi = 0;
        char perms[16] = "";
        if (sscanf(line, "%llx-%llx %15s", &lo, &hi, perms) != 3 || hi <= lo) continue;
        const unsigned long long sz = hi - lo;
        const char* p = line;
        for (int col = 0; col < 5 && *p; col++) {
            while (*p && *p != ' ' && *p != '\t') p++;
            while (*p == ' ' || *p == '\t') p++;
        }
        char path[256];
        size_t plen = 0;
        while (*p && *p != '\n' && *p != '\r' && plen + 1 < sizeof path) path[plen++] = *p++;
        while (plen > 0 && (path[plen - 1] == ' ' || path[plen - 1] == '\t')) plen--;
        path[plen] = 0;

        if (strstr(path, "kgsl")) { c_kgsl += sz; n_kgsl++; }
        else if (strstr(path, "dmabuf") || strstr(path, "ion")) { c_dma += sz; n_dma++; }
        else if (strstr(path, "scudo")) { c_scudo += sz; n_scudo++; }
        else if (strstr(path, "dalvik") || strstr(path, "art")) { c_dalvik += sz; n_dalvik++; }
        else if (!strncmp(path, "/dev/", 5)) { c_dev += sz; n_dev++; }
        else if (path[0] == '/' || path[0] == '[') { c_file += sz; n_file++; }
        else if (perms[0] == 'r' || perms[1] == 'w') { c_arw += sz; n_arw++; }
        else if (!strncmp(perms, "---", 3)) { c_anone += sz; n_anone++; }

        const char* lbl = path;
        if (!path[0]) {
            if (perms[0] == 'r' || perms[1] == 'w') lbl = "(anon-rw)";
            else if (!strncmp(perms, "---", 3)) lbl = "(anon-none)";
            else lbl = "(anon-other)";
        } else if (strlen(path) > 40) {
            lbl = path + strlen(path) - 40;
        }
        int idx = -1;
        for (int i = 0; i < nb; i++) {
            if (!strcmp(b[i].name, lbl)) { idx = i; break; }
        }
        if (idx < 0 && nb < 64) {
            idx = nb++;
            snprintf(b[idx].name, sizeof b[idx].name, "%s", lbl);
        }
        if (idx >= 0) {
            b[idx].bytes += sz;
            b[idx].count++;
        }
    }
    fclose(f);
    fprintf(stderr,
            "[kzmaps] %us (%s) kgsl=%lluMB(%u) dmabuf=%lluMB(%u) scudo=%lluMB(%u) "
            "dalvik=%lluMB(%u) dev=%lluMB(%u) file=%lluMB(%u) anon_rw=%lluMB(%u) anon_none=%lluMB(%u)\n",
            elapsed, tag,
            c_kgsl >> 20, n_kgsl, c_dma >> 20, n_dma, c_scudo >> 20, n_scudo,
            c_dalvik >> 20, n_dalvik, c_dev >> 20, n_dev, c_file >> 20, n_file,
            c_arw >> 20, n_arw, c_anone >> 20, n_anone);
    int used[64] = {0};
    char top[512];
    size_t tlen = 0;
    for (int k = 0; k < 8; k++) {
        int best = -1;
        for (int i = 0; i < nb; i++) {
            if (used[i] || b[i].bytes < (8ull << 20)) continue;
            if (best < 0 || b[i].bytes > b[best].bytes) best = i;
        }
        if (best < 0) break;
        used[best] = 1;
        if (tlen + 64 >= sizeof top) break;
        int w = snprintf(top + tlen, sizeof top - tlen, "%s%s=%lluMB(%u)",
                         tlen ? " " : "", b[best].name, b[best].bytes >> 20, b[best].count);
        if (w > 0) tlen += (size_t)w;
    }
    if (tlen) fprintf(stderr, "[kzmaps-top] %us %s\n", elapsed, top);
    fflush(stderr);
}

static void* kz_android_watchdog_thread(void*)
{
    static int expire = -1;
    if (expire < 0) {
        const char* e = getenv("KZ_COH_EXPIRE");
        expire = !(e && *e == '0');
    }
    unsigned total_expired = 0;
    unsigned last_flips = cellGcm_flip_request_count();
    unsigned same_secs = 0;
    unsigned elapsed = 0;
    unsigned last_trim_crit = 0, last_trim_warn = 0;
    unsigned last_crit_log = 0, last_warn_log = 0;
    unsigned last_spike_log = 0, last_maps_log = 0;
    long last_vsz_kb = -1, last_avail_kb = -1;
    int stall_dumped = 0;
    int snap_done = 0;
    int dumps = 0;

    for (;;) {
        sleep(1);
        elapsed += 1;
        if (expire && (elapsed & 1u) == 0u) {
            const unsigned n = kz_coh_expire(3);
            total_expired += n;
            if (n && total_expired <= 2000)
                fprintf(stderr, "[kzcoh] expired %u stale reserved pages (%u so far)\n", n, total_expired);
        }
        const unsigned flips = cellGcm_flip_request_count();
        if (flips != last_flips) {
            last_flips = flips;
            same_secs = 0;
            stall_dumped = 0;
        } else {
            same_secs += 1;
        }
        kz_meminfo mi;
        kz_android_read_meminfo_full(&mi);
        const long cur_vsz_kb = kz_android_read_vsz_kb();
        int logged_mem = 0;

        const long gpu_kb = mi.kgsl_kb > 0 ? mi.kgsl_kb : mi.gpu_total_kb;
        if ((mi.avail_kb > 0 && mi.avail_kb < 450000) ||
            (mi.swap_free_kb >= 0 && mi.swap_free_kb < 200000) ||
            (gpu_kb > 2150000)) {
            if (!last_trim_crit || elapsed - last_trim_crit >= 3) {
                last_trim_crit = elapsed;
                rsx_vulkan_request_trim_memory(15);
                kz_android_purge_heap(1);
            }
            if (!last_crit_log || elapsed - last_crit_log >= 3) {
                last_crit_log = elapsed;
                kz_android_log_mem(elapsed, "low-crit", mi, &last_vsz_kb, &last_avail_kb);
                logged_mem = 1;
                if (!last_maps_log || elapsed - last_maps_log >= 3) {
                    last_maps_log = elapsed;
                    kz_android_log_maps(elapsed, "low-crit");
                }
            }
        } else if ((mi.avail_kb > 0 && mi.avail_kb < 750000) || (gpu_kb > 1650000)) {
            if (!last_trim_warn || elapsed - last_trim_warn >= 10) {
                last_trim_warn = elapsed;
                rsx_vulkan_request_trim_memory(10);
                kz_android_purge_heap(0);
            }
            if (!last_warn_log || elapsed - last_warn_log >= 10) {
                last_warn_log = elapsed;
                kz_android_log_mem(elapsed, "low-warn", mi, &last_vsz_kb, &last_avail_kb);
                logged_mem = 1;
            }
        }

        const int vsz_spike = (last_vsz_kb >= 0 && cur_vsz_kb >= 0 && cur_vsz_kb - last_vsz_kb >= 65536);
        const int avail_spike = (last_avail_kb >= 0 && mi.avail_kb >= 0 && last_avail_kb - mi.avail_kb >= 153600);
        if (!logged_mem && (vsz_spike || avail_spike) && (!last_spike_log || elapsed - last_spike_log >= 1)) {
            last_spike_log = elapsed;
            kz_android_log_mem(elapsed, "spike", mi, &last_vsz_kb, &last_avail_kb);
            logged_mem = 1;
            if (!last_maps_log || elapsed - last_maps_log >= 2) {
                last_maps_log = elapsed;
                kz_android_log_maps(elapsed, "spike");
            }
        }

        if (!logged_mem && (elapsed % 10 == 0)) {
            kz_android_log_mem(elapsed, "periodic", mi, &last_vsz_kb, &last_avail_kb);
            logged_mem = 1;
        }
        if ((elapsed == 10 || elapsed == 80) && (!last_maps_log || elapsed - last_maps_log >= 2)) {
            last_maps_log = elapsed;
            kz_android_log_maps(elapsed, "periodic");
        }
        if (dumps < 8 && !snap_done && elapsed == 24) {
            snap_done = 1;
            dumps++;
            fprintf(stderr, "[kzdump] snapshot at %u s (flips=%u)\n", elapsed, flips);
            if (!logged_mem) kz_android_log_mem(elapsed, "snapshot", mi, &last_vsz_kb, &last_avail_kb);
            kz_android_log_maps(elapsed, "snapshot");
            kz_dump_thread(nullptr);
        } else if (dumps < 8 && elapsed >= 12 && same_secs >= 6 && !stall_dumped) {
            stall_dumped = 1;
            dumps++;
            fprintf(stderr, "[kzdump] stall detected (flips=%u unchanged for %us)\n", flips, same_secs);
            if (!logged_mem) kz_android_log_mem(elapsed, "stall", mi, &last_vsz_kb, &last_avail_kb);
            kz_android_log_maps(elapsed, "stall");
            kz_dump_thread(nullptr);
        }
        if (last_vsz_kb < 0 && cur_vsz_kb >= 0) last_vsz_kb = cur_vsz_kb;
        if (last_avail_kb < 0 && mi.avail_kb >= 0) last_avail_kb = mi.avail_kb;
    }
    return nullptr;
}

extern "C" void kz_watch_arm_main(void)
{
    static int started = 0;
    if (__atomic_exchange_n(&started, 1, __ATOMIC_ACQUIRE)) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, kz_android_watchdog_thread, nullptr) == 0)
        pthread_detach(th);
}
#endif

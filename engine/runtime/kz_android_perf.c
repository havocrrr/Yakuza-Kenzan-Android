#include "kz_android_perf.h"

#ifdef __ANDROID__
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/resource.h>
#include <unistd.h>
#include <sys/prctl.h>

typedef struct APerformanceHintManager APerformanceHintManager;
typedef struct APerformanceHintSession APerformanceHintSession;

typedef APerformanceHintManager* (*fn_get_mgr_t)(void);
typedef APerformanceHintSession* (*fn_create_sess_t)(
    APerformanceHintManager*, const int32_t*, size_t, int64_t);
typedef int (*fn_report_dur_t)(APerformanceHintSession*, int64_t);
typedef int (*fn_set_threads_t)(APerformanceHintSession*, const pid_t*, size_t);

static pthread_mutex_t s_perf_mu = PTHREAD_MUTEX_INITIALIZER;
static int s_perf_inited = 0;

static unsigned long s_big_mask_words[2] = { 0, 0 };
static unsigned long s_prime_mask_words[2] = { 0, 0 };
static unsigned long s_mid_mask_words[2] = { 0, 0 };
static unsigned long s_little_mask_words[2] = { 0, 0 };
static unsigned s_big_mask = 0, s_prime_mask = 0, s_mid_mask = 0, s_little_mask = 0;
static int s_big_count = 0, s_prime_count = 0, s_mid_count = 0, s_little_count = 0;

static APerformanceHintManager* s_adpf_mgr = NULL;
static APerformanceHintSession* s_adpf_sess = NULL;
static fn_create_sess_t p_create_sess = NULL;
static fn_report_dur_t  p_report_dur  = NULL;
static fn_set_threads_t p_set_threads = NULL;

static int32_t s_tids[16];
static int s_ntids = 0;

static pid_t s_audio_mix_tids[8];
static int   s_naudio_mix_tids = 0;
static int   s_audio_little = -1;

static void kz_perf_init_locked(void)
{
    if (s_perf_inited) return;
    s_perf_inited = 1;

    long freqs[16];
    int ncpu = 0;
    long min_f = 0x7fffffffL, max_f = 0;
    for (int i = 0; i < 16; i++) {
        char path[128];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
        FILE* f = fopen(path, "r");
        if (!f) break;
        long khz = 0;
        if (fscanf(f, "%ld", &khz) == 1 && khz > 0) {
            freqs[i] = khz;
            if (khz < min_f) min_f = khz;
            if (khz > max_f) max_f = khz;
            ncpu = i + 1;
        } else {
            freqs[i] = 0;
        }
        fclose(f);
    }

    if (ncpu > 1 && max_f > min_f) {
        for (int i = 0; i < ncpu; i++) {
            if (freqs[i] == max_f) {
                s_prime_mask_words[0] |= (1UL << i);
                s_prime_mask |= (1u << i);
                s_prime_count++;
                s_big_mask_words[0] |= (1UL << i);
                s_big_mask |= (1u << i);
                s_big_count++;
            } else if (freqs[i] > min_f) {
                s_mid_mask_words[0] |= (1UL << i);
                s_mid_mask |= (1u << i);
                s_mid_count++;
                s_big_mask_words[0] |= (1UL << i);
                s_big_mask |= (1u << i);
                s_big_count++;
            } else if (freqs[i] > 0) {
                s_little_mask_words[0] |= (1UL << i);
                s_little_mask |= (1u << i);
                s_little_count++;
            }
        }
    }
    /* Fallback for 2-tier SoCs without a distinct mid tier */
    if (s_mid_count == 0 && s_big_count > 0) {
        s_mid_mask_words[0] = s_big_mask_words[0];
        s_mid_mask = s_big_mask;
        s_mid_count = s_big_count;
    }

    void* lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (lib) {
        fn_get_mgr_t p_get_mgr = (fn_get_mgr_t)dlsym(lib, "APerformanceHint_getManager");
        p_create_sess = (fn_create_sess_t)dlsym(lib, "APerformanceHint_createSession");
        p_report_dur  = (fn_report_dur_t)dlsym(lib, "APerformanceHint_reportActualWorkDuration");
        p_set_threads = (fn_set_threads_t)dlsym(lib, "APerformanceHint_setThreads");
        if (p_get_mgr && p_create_sess && p_report_dur) {
            s_adpf_mgr = p_get_mgr();
        }
    }

    fprintf(stderr, "[kz-perf] init: ncpu=%d prime=0x%X(%d) mid=0x%X(%d) little=0x%X(%d) (min=%ldkHz max=%ldkHz) adpf=%s\n",
            ncpu, s_prime_mask, s_prime_count, s_mid_mask, s_mid_count, s_little_mask, s_little_count,
            min_f, max_f, s_adpf_mgr ? "ready" : "unavailable");
}

static void kz_perf_pin_mask(const char* name, const char* role,
                             const unsigned long mask_words[2], unsigned mask_val,
                             int add_adpf)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();

    long pin_rc = -1;
    if (mask_val != 0) {
        pin_rc = syscall(SYS_sched_setaffinity, 0, sizeof(unsigned long) * 2, mask_words);
    }

    int32_t tid = (int32_t)syscall(SYS_gettid);
    if (add_adpf) {
        int exists = 0;
        for (int i = 0; i < s_ntids; i++) {
            if (s_tids[i] == tid) { exists = 1; break; }
        }
        if (!exists && s_ntids < 16) {
            s_tids[s_ntids++] = tid;
            if (s_adpf_mgr) {
                if (!s_adpf_sess) {
                    /* 30 FPS target = 33.33 ms */
                    s_adpf_sess = p_create_sess(s_adpf_mgr, s_tids, (size_t)s_ntids, 33333333LL);
                } else if (p_set_threads) {
                    pid_t ptids[16];
                    for (int i = 0; i < s_ntids; i++) ptids[i] = (pid_t)s_tids[i];
                    p_set_threads(s_adpf_sess, ptids, (size_t)s_ntids);
                }
            }
        }
    }

    fprintf(stderr, "[kz-perf] thread=%s role=%s tid=%d mask=0x%X pin=%s adpf=%s(tids=%d)\n",
            name ? name : "?", role, tid, mask_val, pin_rc == 0 ? "ok" : "skip",
            (add_adpf && s_adpf_sess) ? "active" : (add_adpf ? "off" : "none"), s_ntids);
    pthread_mutex_unlock(&s_perf_mu);
}

void kz_perf_pin_big_core(const char* name)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();
    unsigned long m[2] = { s_big_mask_words[0], s_big_mask_words[1] };
    unsigned mv = s_big_mask;
    pthread_mutex_unlock(&s_perf_mu);
    prctl(PR_SET_TIMERSLACK, 1, 0, 0, 0);
    kz_perf_pin_mask(name, "big", m, mv, 1);
}

void kz_perf_pin_prime_core(const char* name)
{
    /* v24: share all 5 big cores (0xF8 = prime+mid) so cpu7 never sits idle when Thread-3 blocks on RSX/SPU */
    kz_perf_pin_big_core(name);
}

void kz_perf_pin_render_core(const char* name)
{
    /* v24: allow rsx_drain and vk_tq onto all 5 big cores (0xF8) including Prime cpu7 */
    kz_perf_pin_big_core(name);
}

void kz_perf_pin_spu_core(const char* name)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();
    /* v34b: keep all 5 SPUs balanced on Prime+Mid (0xF8) at equal nice=5;
     * keep spu_2000 in ADPF session. */
    unsigned long m[2] = { s_big_mask_words[0], s_big_mask_words[1] };
    unsigned mv = s_big_mask;
    int add_adpf = (name && strstr(name, "2000") != NULL) ? 1 : 0;
    pthread_mutex_unlock(&s_perf_mu);
    prctl(PR_SET_TIMERSLACK, 1, 0, 0, 0);
    kz_perf_pin_mask(name, "spu-big", m, mv, add_adpf);
}

void kz_perf_pin_little_core(const char* name)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();
    unsigned long m[2] = { s_little_mask_words[0], s_little_mask_words[1] };
    unsigned mv = s_little_mask;
    pthread_mutex_unlock(&s_perf_mu);
    kz_perf_pin_mask(name, "little", m, mv, 0);
}

void kz_perf_register_audio_mixer(const char* name)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();
    if (s_audio_little < 0) {
        const char* e = getenv("KZ_AUDIO_LITTLE");
        s_audio_little = (e && e[0]) ? (atoi(e) != 0) : 0;
    }
    pid_t tid = (pid_t)syscall(SYS_gettid);
    int exists = 0;
    for (int i = 0; i < s_naudio_mix_tids; i++) {
        if (s_audio_mix_tids[i] == tid) { exists = 1; break; }
    }
    if (!exists && s_naudio_mix_tids < 8) s_audio_mix_tids[s_naudio_mix_tids++] = tid;

    unsigned long m[2] = { 0, 0 };
    unsigned mv = 0;
    const char* role = "audio-any";
    if (s_audio_little && s_little_mask != 0) {
        m[0] = s_little_mask_words[0]; m[1] = s_little_mask_words[1];
        mv = s_little_mask;
        role = "audio-little";
    } else if ((s_big_mask | s_little_mask) != 0) {
        m[0] = s_big_mask_words[0] | s_little_mask_words[0];
        m[1] = s_big_mask_words[1] | s_little_mask_words[1];
        mv = s_big_mask | s_little_mask;
    }
    long rc = (mv != 0) ? syscall(SYS_sched_setaffinity, tid, sizeof(unsigned long) * 2, m) : -1;
    if (!s_audio_little) setpriority(PRIO_PROCESS, tid, -2);
    fprintf(stderr, "[kz-perf] thread=%s role=%s tid=%d mask=0x%X pin=%s (KZ_AUDIO_LITTLE=%d)\n",
            name ? name : "?", role, (int)tid, mv, rc == 0 ? "ok" : "skip", s_audio_little);
    pthread_mutex_unlock(&s_perf_mu);
}

void kz_perf_set_audio_little(int on)
{
    pthread_mutex_lock(&s_perf_mu);
    kz_perf_init_locked();
    s_audio_little = (on != 0);
    unsigned long m[2] = { 0, 0 };
    unsigned mv = 0;
    if (s_audio_little && s_little_mask != 0) {
        m[0] = s_little_mask_words[0]; m[1] = s_little_mask_words[1];
        mv = s_little_mask;
    } else if ((s_big_mask | s_little_mask) != 0) {
        m[0] = s_big_mask_words[0] | s_little_mask_words[0];
        m[1] = s_big_mask_words[1] | s_little_mask_words[1];
        mv = s_big_mask | s_little_mask;
    }
    for (int i = 0; i < s_naudio_mix_tids; i++) {
        long rc = (mv != 0) ? syscall(SYS_sched_setaffinity, s_audio_mix_tids[i], sizeof(unsigned long) * 2, m) : -1;
        setpriority(PRIO_PROCESS, s_audio_mix_tids[i], s_audio_little ? 0 : -2);
        fprintf(stderr, "[kz-perf] live audio-mixer tid=%d -> mask=0x%X (%s) rc=%ld\n",
                (int)s_audio_mix_tids[i], mv, s_audio_little ? "little" : "any", rc);
    }
    pthread_mutex_unlock(&s_perf_mu);
}

void kz_perf_report_frame_ns(uint64_t frame_ns)
{
    if (!s_adpf_sess || !p_report_dur) return;
    if (frame_ns < 1000000ULL) frame_ns = 1000000ULL;
    if (frame_ns > 200000000ULL) frame_ns = 200000000ULL;
    p_report_dur(s_adpf_sess, (int64_t)frame_ns);
}

#else
void kz_perf_pin_big_core(const char* name) { (void)name; }
void kz_perf_pin_prime_core(const char* name) { (void)name; }
void kz_perf_pin_render_core(const char* name) { (void)name; }
void kz_perf_pin_spu_core(const char* name) { (void)name; }
void kz_perf_pin_little_core(const char* name) { (void)name; }
void kz_perf_register_audio_mixer(const char* name) { (void)name; }
void kz_perf_set_audio_little(int on) { (void)on; }
void kz_perf_report_frame_ns(uint64_t frame_ns) { (void)frame_ns; }
#endif

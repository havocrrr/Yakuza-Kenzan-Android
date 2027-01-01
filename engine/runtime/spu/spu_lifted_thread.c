#ifdef __ANDROID__
#include <pthread.h>
#include <sys/resource.h>
#endif
/* spu_lifted_thread.c -- see spu_lifted_thread.h for what this is for. */

#include "spu_lifted_thread.h"
#include "../syscalls/lv2_spu_image.h"
#include "spu_context.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t* vm_base;

/* The lifted-code registry, the dispatcher and the per-context MFC engine
 * table, all in spu_channels.c. */
int  spu_have_function(uint32_t addr);
int  spu_image_of_function(uint32_t addr);
void spu_indirect_branch(struct spu_context* ctx);
int  spu_run_with_halt(void (*entry)(struct spu_context*), struct spu_context* ctx);
void spu_mfc_release(struct spu_context* ctx);

int spu_lifted_thread_available(uint32_t entry)
{
    return spu_have_function(entry & SPU_LS_MASK);
}

void spu_lifted_thread_setup(spu_context* ctx, const spu_lifted_thread_desc* d)
{
    if (!ctx || !d) return;

    spu_context_init(ctx, d->tid);
    ctx->spu_id       = d->tid;
    ctx->spu_group_id = d->group_id;
    ctx->pc           = d->entry & SPU_LS_MASK;

    /* Start the thread in the image its entry point belongs to, rather than in
     * image 0. Zero is the registry's wildcard, so a context that keeps it will
     * happily resolve a later branch into whatever other image registered that
     * LS address -- SPURS loads its kernel, policy modules and job binaries at
     * overlapping addresses, so that is not a rare collision but the normal
     * case. Asking the registry which image owns the entry point gets the same
     * answer the title's own registration order implies, without the lv2 layer
     * having to know any image ids. */
    { int img = d->image_id > 0 ? d->image_id : spu_image_of_function(ctx->pc);
      ctx->image_id = (img >= 0) ? img : 0; }

    if (d->segs) lv2_spu_load_segments((const lv2_spu_seg*)d->segs, d->nsegs, ctx->ls);

    /* sys_spu_thread_argument is four u64s and lv2 puts each in the preferred
     * doubleword of r3..r6 (RPCS3 sys_spu.cpp: gpr[3+i] = from64(0, arg[i])).
     * Lane 0 is the preferred word here, so the u64 occupies lanes 0 and 1 and
     * the rest of the register is zero, which memset already did. */
    for (int a = 0; a < 4; a++) {
        ctx->gpr[3 + a]._u32[0] = (uint32_t)(d->args[a] >> 32);
        ctx->gpr[3 + a]._u32[1] = (uint32_t)d->args[a];
    }

    /* r1 is deliberately left at 0: an SPU image's own crt sets its stack up,
     * and lv2 does not. The job helpers in spu_lifted_job.h do seed it, because
     * they enter a lifted function directly rather than starting a thread. */
}


static spu_context* volatile s_kz_spu_slots[8];

void spu_kz_snapshot_pcs(char* out, size_t cap)
{
    if (!out || cap == 0) return;
    int pos = 0;
    out[0] = 0;
    for (int i = 0; i < 8 && pos < (int)cap - 36; i++) {
        spu_context* c = __atomic_load_n(&s_kz_spu_slots[i], __ATOMIC_ACQUIRE);
        if (!c) continue;
        uint32_t sid = __atomic_load_n(&c->spu_id, __ATOMIC_RELAXED) & 0xFFFFu;
        uint32_t pc  = __atomic_load_n(&c->pc, __ATOMIC_RELAXED) & 0x3FFFFu;
        int img      = __atomic_load_n(&c->image_id, __ATOMIC_RELAXED);
        int ovl      = __atomic_load_n(&c->resident_ovl, __ATOMIC_RELAXED);
        int tsk      = __atomic_load_n(&c->resident_task, __ATOMIC_RELAXED);
        pos += snprintf(out + pos, cap - (size_t)pos, "%s%X=i%d:o%d:t%d@%05X",
                        pos ? " " : "", sid, img, ovl, tsk, pc);
    }
}

void spu_lifted_thread_run(spu_context* ctx, spu_lifted_thread_result* out)
{
    spu_lifted_thread_result r;
    memset(&r, 0, sizeof(r));
    if (!ctx) { if (out) *out = r; return; }

#ifdef __ANDROID__
    { char _tn[16]; snprintf(_tn, sizeof _tn, "spu_%X", ctx->spu_id & 0xFFFFu); pthread_setname_np(pthread_self(), _tn);
      const char* _ne = getenv("PS3_SPU_NICE");
      int _nice = (_ne && *_ne) ? atoi(_ne) : 5;
      setpriority(PRIO_PROCESS, 0, _nice);
      extern void kz_perf_pin_spu_core(const char*); kz_perf_pin_spu_core(_tn); }
#endif
    int _kz_slot = -1;
    for (int _si = 0; _si < 8; _si++) {
        spu_context* _exp = NULL;
        if (__atomic_compare_exchange_n(&s_kz_spu_slots[_si], &_exp, ctx, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
            _kz_slot = _si;
            break;
        }
    }
    fprintf(stderr, "[SPU] tid=0x%X RUNNING lifted image entry=0x%05X (image %d)\n",
            ctx->spu_id, ctx->pc, ctx->image_id);
    fflush(stderr);

    ctx->status = SPU_STATUS_RUNNING;
    /* The dispatcher resolves ctx->pc in ctx->image_id and runs it; the halt
     * landing pad catches an SPU that stops from inside a nested call, and
     * drains the tail-transfer chain when it returns normally. */
    spu_run_with_halt(spu_indirect_branch, ctx);

    /* What the SPU meant by stopping. The SPU-side sys_spu_thread_exit ABI
     * writes the status to SPU_WrOutMbox and then executes stop 0x102; lv2 pops
     * that mailbox value as the thread's exit status. The 14-bit stop code is
     * the selector, not the status (CBEA p97, SPU_Status.StopCode): 0x102
     * THREAD_EXIT carries this thread's status, 0x101 GROUP_EXIT the group's. */
    if (ctx->status == SPU_STATUS_STOPPED_BY_STOP &&
        ctx->stop_code == 0x102u && spu_channel_count(&ctx->ch_out_mbox)) {
        r.exit_status = (int32_t)spu_channel_peek(&ctx->ch_out_mbox);
        spu_channel_clear(&ctx->ch_out_mbox);
    } else if (ctx->status == SPU_STATUS_STOPPED_BY_STOP &&
               ctx->stop_code == 0x101u && spu_channel_count(&ctx->ch_out_mbox)) {
        r.group_exit   = 1;
        r.group_status = (int32_t)spu_channel_peek(&ctx->ch_out_mbox);
        spu_channel_clear(&ctx->ch_out_mbox);
    } else {
        /* Anything else -- a halt from the dispatcher's unresolved-branch
         * unwind, or a stop code outside the exit protocol -- is a fault. The
         * thread still exits with 0, as it does on the fallback path, but the
         * caller is told so it can report or raise an exception event. */
        r.faulted = 1;
        /* (Kenzan) SPU_FAULT_LS_DUMP=<dir>: the faulted thread's whole local store and
         * registers, for finding the code it was running. */
        { const char* d = getenv("SPU_FAULT_LS_DUMP");
          if (d && *d) { char path[512];
              snprintf(path, sizeof path, "%s/fault_tid%X_pc%05X.ls", d, ctx->spu_id, ctx->pc & 0x3FFFFu);
              FILE* f = fopen(path, "wb"); if (f) { fwrite(ctx->ls, 1, 0x40000, f); fclose(f); }
              snprintf(path, sizeof path, "%s/fault_tid%X_pc%05X.regs", d, ctx->spu_id, ctx->pc & 0x3FFFFu);
              f = fopen(path, "w");
              if (f) { for (int i = 0; i < 128; i++) fprintf(f, "r%d %08X %08X %08X %08X\n", i,
                         ctx->gpr[i]._u32[0], ctx->gpr[i]._u32[1], ctx->gpr[i]._u32[2], ctx->gpr[i]._u32[3]);
                       fprintf(f, "stop_code %X status %X\n", ctx->stop_code, ctx->status); fclose(f); }
              fprintf(stderr, "[SPU] fault dump -> %s\n", path); } }
    }

    fprintf(stderr, "[SPU] tid=0x%X stopped (status=0x%X pc=0x%05X code=0x%X) "
            "-> status=%d%s%s\n",
            ctx->spu_id, ctx->status, ctx->pc, ctx->stop_code, r.exit_status,
            r.group_exit ? " group-exit" : "", r.faulted ? " FAULT" : "");
    if (r.faulted) { extern void spu_irq_ring_dump(spu_context*); spu_irq_ring_dump(ctx);
                     spu_ls_watch_dump("thread-fault"); }
    fflush(stderr);

    /* The SPU has stopped, so its MFC engine is idle and the slot it holds in
     * the per-context table can go back. There are eight of those and they used
     * to be claimed for good, which a title only notices once it has started
     * its ninth SPU thread: from there on every thread shares one engine with
     * every other, tags and queue included. This is the natural place to give
     * one back -- the context may be started again (the group is destroyed
     * later, and lv2 keeps the context until then), and a fresh run claims a
     * freshly initialized engine, which is what a fresh SPU thread should get.
     *
     * The fallback and interpreter paths are unchanged: neither runs a context
     * through here, so both keep the engine they had for as long as they had
     * it. */
    if (_kz_slot >= 0) __atomic_store_n(&s_kz_spu_slots[_kz_slot], (spu_context*)NULL, __ATOMIC_RELEASE);
    spu_mfc_release(ctx);

    if (out) *out = r;
}

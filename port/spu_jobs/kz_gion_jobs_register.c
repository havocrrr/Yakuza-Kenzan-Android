/* AOT-lifted Gion SPURS job overlays + SPURS task resume entry stubs
 * for Yakuza Kenzan! (BLJM60064).
 *
 * 1) Three Gion outdoor SPURS jobs captured live via MFC DMA and lifted
 *    with spu_lifter.py --relocatable --reg-locals (images 310, 311, 312).
 * 2) Eight missing SPURS taskset syscall return-resume entry points in
 *    image 2 (CriSoundRenderSpu, 0x101B6300) and image 4 (MPVPS3SPU, 0x101E6E00):
 *      - img 2: 0x21218, 0x21E08
 *      - img 4: 0x16FF4, 0x1DC58, 0x1E780, 0x1EE98, 0x27E48, 0x27E88
 *    Each is the exact post-spu_link() continuation tail already lifted inside
 *    libInfamous2Game.so, registered as a direct entry point so SPURS task
 *    resumes never drop into the SPU interpreter.
 */
#include <stdint.h>
#include <stdio.h>
#include "spu_context.h"
#include "spu_helpers.h"

typedef void (*kz_spu_fn)(spu_context*);

extern void spu_begin_image(int image_id);
extern void spu_register_function(uint32_t addr, kz_spu_fn fn);
extern kz_spu_fn spu_find_function(int image_id, uint32_t addr);
extern void spu_overlay_register_region_reloc(uint32_t content_ea, uint32_t span, int image_id);
extern void spu_indirect_branch(spu_context* ctx);

extern void kz_job_1018B400_spu_recomp_register(void);
extern void kz_job_1018EB80_spu_recomp_register(void);
extern void kz_job_1018F480_spu_recomp_register(void);

/* Tail-jump into an already-registered lifted function in image IMG_ID.
 * Lazily caches the function pointer after ps3_module_attach() populates
 * the registry, then uses SPU_DIRECT (musttail) for zero-overhead dispatch. */
#define KZ_SPU_JUMP_IMG(ctx, IMG_ID, TARGET_PC, CACHE_VAR) do {               \
        kz_spu_fn _fn = __atomic_load_n(&(CACHE_VAR), __ATOMIC_ACQUIRE);      \
        if (__builtin_expect(!_fn, 0)) {                                      \
            _fn = spu_find_function((IMG_ID), (TARGET_PC));                   \
            if (_fn) __atomic_store_n(&(CACHE_VAR), _fn, __ATOMIC_RELEASE);   \
        }                                                                     \
        if (__builtin_expect(_fn != NULL, 1)) {                               \
            SPU_DIRECT((ctx), (TARGET_PC), _fn);                              \
        }                                                                     \
        (ctx)->pc = (TARGET_PC);                                              \
        g_spu_trampoline_fn = spu_indirect_branch;                            \
        return;                                                               \
    } while (0)

/* ---- Image 2 (CriSoundRenderSpu, EA 0x101B6300, LS 0x03000+0x24850) ---- */

static void kz_img2_resume_00021218(spu_context* ctx)
{
    ctx->gpr[1] = spu_ai(ctx->gpr[1], 32);
    ctx->gpr[0] = spu_ls_read128(ctx, ctx->gpr[1]._u32[0] + 0x10);
    SPU_RET(ctx);
}

static void kz_img2_resume_00021E08(spu_context* ctx)
{
    static kz_spu_fn s_fn_21B38 = NULL;
    static kz_spu_fn s_fn_21EBC = NULL;
    ctx->gpr[8] = spu_ls_read128(ctx, 0x2FD0);
    ctx->gpr[4] = spu_ori(ctx->gpr[3], 0);
    ctx->gpr[79] = spu_shufb(ctx->gpr[81], ctx->gpr[8], ctx->gpr[80]);
    spu_ls_write128(ctx, 0x2FD0, ctx->gpr[79]);
    if (ctx->gpr[3]._u32[0] == 0) {
        KZ_SPU_JUMP_IMG(ctx, 2, 0x00021B38u, s_fn_21B38);
    }
    KZ_SPU_JUMP_IMG(ctx, 2, 0x00021EBCu, s_fn_21EBC);
}

/* ---- Image 3 (CFTPS3SPU, EA 0x101DC400, LS 0x03000+0x9D60) ---- */

static void kz_img3_resume_0000B078(spu_context* ctx)
{
    static kz_spu_fn s_fn_B07C = NULL;
    ctx->gpr[6] = spu_ori(ctx->gpr[3], 0);
    KZ_SPU_JUMP_IMG(ctx, 3, 0x0000B07Cu, s_fn_B07C);
}

static void kz_img3_resume_0000B0B8(spu_context* ctx)
{
    ctx->gpr[1] = spu_ai(ctx->gpr[1], 32);
    ctx->gpr[0] = spu_ls_read128(ctx, ctx->gpr[1]._u32[0] + 0x10);
    SPU_RET(ctx);
}

/* ---- Image 4 (MPVPS3SPU, EA 0x101E6E00, LS 0x03000+0x26C90) ---- */

static void kz_img4_resume_00016FF4(spu_context* ctx)
{
    static kz_spu_fn s_fn_17098 = NULL;
    static kz_spu_fn s_fn_17020 = NULL;
    ctx->gpr[61] = spu_il(4824);
    ctx->gpr[60] = spu_il(4836);
    ctx->gpr[59] = spu_a(ctx->gpr[83], ctx->gpr[61]);
    ctx->gpr[58] = spu_ls_read128(ctx, ctx->gpr[83]._u32[0] + ctx->gpr[61]._u32[0]);
    ctx->gpr[57] = spu_a(ctx->gpr[83], ctx->gpr[60]);
    ctx->gpr[56] = spu_ls_read128(ctx, ctx->gpr[83]._u32[0] + ctx->gpr[60]._u32[0]);
    ctx->gpr[55] = spu_rotqby(ctx->gpr[58], ctx->gpr[59]);
    ctx->gpr[54] = spu_rotqby(ctx->gpr[56], ctx->gpr[57]);
    ctx->gpr[81] = spu_cgt(ctx->gpr[54], ctx->gpr[55]);
    if (ctx->gpr[81]._u32[0] == 0) {
        KZ_SPU_JUMP_IMG(ctx, 4, 0x00017098u, s_fn_17098);
    }
    KZ_SPU_JUMP_IMG(ctx, 4, 0x00017020u, s_fn_17020);
}

static void kz_img4_resume_0001DC58(spu_context* ctx)
{
    static kz_spu_fn s_fn_1D6B8 = NULL;
    KZ_SPU_JUMP_IMG(ctx, 4, 0x0001D6B8u, s_fn_1D6B8);
}

static void kz_img4_resume_0001E780(spu_context* ctx)
{
    static kz_spu_fn s_fn_1E398 = NULL;
    KZ_SPU_JUMP_IMG(ctx, 4, 0x0001E398u, s_fn_1E398);
}

static void kz_img4_resume_0001EE98(spu_context* ctx)
{
    static kz_spu_fn s_fn_1EC10 = NULL;
    KZ_SPU_JUMP_IMG(ctx, 4, 0x0001EC10u, s_fn_1EC10);
}

static void kz_img4_resume_00027E48(spu_context* ctx)
{
    static kz_spu_fn s_fn_27E4C = NULL;
    ctx->gpr[6] = spu_ori(ctx->gpr[3], 0);
    KZ_SPU_JUMP_IMG(ctx, 4, 0x00027E4Cu, s_fn_27E4C);
}

static void kz_img4_resume_00027E88(spu_context* ctx)
{
    ctx->gpr[1] = spu_ai(ctx->gpr[1], 32);
    ctx->gpr[0] = spu_ls_read128(ctx, ctx->gpr[1]._u32[0] + 0x10);
    SPU_RET(ctx);
}

__attribute__((constructor))
static void kz_gion_spu_jobs_init(void)
{
    /* Primary Gion outdoor SPURS job: 13,600 B, 142 functions */
    spu_begin_image(310);
    kz_job_1018B400_spu_recomp_register();
    spu_overlay_register_region_reloc(0x1018B400u, 0x3520u, 310);

    /* Relocatable Gion SPURS job (runs at both LS 0x04C00 and 0x08400): 2,192 B, 31 functions */
    spu_begin_image(311);
    kz_job_1018EB80_spu_recomp_register();
    spu_overlay_register_region_reloc(0x1018EB80u, 0x0890u, 311);

    /* Secondary Gion SPURS job: 4,128 B, 11 functions */
    spu_begin_image(312);
    kz_job_1018F480_spu_recomp_register();
    spu_overlay_register_region_reloc(0x1018F480u, 0x1020u, 312);

    /* Missing SPURS taskset resume entries in image 2 (CriSoundRenderSpu) */
    spu_begin_image(2);
    spu_register_function(0x00021218u, kz_img2_resume_00021218);
    spu_register_function(0x00021E08u, kz_img2_resume_00021E08);

    /* Missing SPURS taskset resume entries in image 3 (CFTPS3SPU) */
    spu_begin_image(3);
    spu_register_function(0x0000B078u, kz_img3_resume_0000B078);
    spu_register_function(0x0000B0B8u, kz_img3_resume_0000B0B8);

    /* Missing SPURS taskset resume entries in image 4 (MPVPS3SPU) */
    spu_begin_image(4);
    spu_register_function(0x00016FF4u, kz_img4_resume_00016FF4);
    spu_register_function(0x0001DC58u, kz_img4_resume_0001DC58);
    spu_register_function(0x0001E780u, kz_img4_resume_0001E780);
    spu_register_function(0x0001EE98u, kz_img4_resume_0001EE98);
    spu_register_function(0x00027E48u, kz_img4_resume_00027E48);
    spu_register_function(0x00027E88u, kz_img4_resume_00027E88);

    spu_begin_image(0);
    fprintf(stderr,
            "[kz-spu] registered 3 AOT-lifted Gion SPURS jobs "
            "(img 310=0x1018B400+0x3520, img 311=0x1018EB80+0x0890, img 312=0x1018F480+0x1020) "
            "+ 8 SPURS resume stubs (img 2: 0x21218,0x21E08; img 4: 0x16FF4,0x1DC58,0x1E780,0x1EE98,0x27E48,0x27E88)\n");
}

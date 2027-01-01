/* ppu_vmx_neon.h -- ARM64 NEON forms of the hottest ppu_vmx.h helpers.
 *
 * Included at the bottom of ppu_vmx.h when building for AArch64 with
 * -DPPU_VMX_NEON=1. Every function matches its scalar ppu_vmx.h namesake
 * bit-for-bit on all inputs (NaNs, denormals, infinities, signed zeros,
 * VSCR[NJ] on/off, VSCR[SAT], and aliasing d == a/b/c).
 *
 * Registers stay big-endian in memory (ppu_vmx.h layout): each 32-bit lane
 * is byte-swapped in/out with a single REV32.16B instruction, which LLVM
 * folds/eliminates across chained vector operations.
 */
#ifndef PPU_VMX_NEON_H
#define PPU_VMX_NEON_H

#include <arm_neon.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VMXN_INL static inline __attribute__((always_inline))

VMXN_INL uint32x4_t vmxn_bswap(uint32x4_t x) {
    return vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(x)));
}
VMXN_INL uint32x4_t vmxn_ld(const void* p) {
    uint32x4_t v;
    memcpy(&v, p, 16);
    return vmxn_bswap(v);
}
VMXN_INL void vmxn_st(void* p, uint32x4_t x) {
    uint32x4_t v = vmxn_bswap(x);
    memcpy(p, &v, 16);
}
VMXN_INL uint32x4_t vmxn_nj(uint32_t vscr) {
    return vdupq_n_u32((vscr & VMX_NJ) ? 0xFFFFFFFFu : 0u);
}
/* vmx_flush: with NJ, a lane with exponent 0 keeps only its sign bit. */
VMXN_INL uint32x4_t vmxn_flush(uint32x4_t x, uint32x4_t nj) {
    const uint32x4_t z = vceqq_u32(vandq_u32(x, vdupq_n_u32(0x7F800000u)), vdupq_n_u32(0u));
    const uint32x4_t clr = vandq_u32(vandq_u32(z, nj), vdupq_n_u32(0x7FFFFFFFu));
    return vbicq_u32(x, clr);
}
/* vmx_isnan: (x & 0x7FFFFFFF) > 0x7F800000 */
VMXN_INL uint32x4_t vmxn_isnan(uint32x4_t x) {
    return vcgtq_u32(vandq_u32(x, vdupq_n_u32(0x7FFFFFFFu)), vdupq_n_u32(0x7F800000u));
}
/* vmx_fix: any NaN lane becomes the default QNaN 0x7FC00000 */
VMXN_INL uint32x4_t vmxn_fix(uint32x4_t r) {
    return vbslq_u32(vmxn_isnan(r), vdupq_n_u32(0x7FC00000u), r);
}
/* vmx_vnan2(r, a, b): NaN A (quieted), else NaN B (quieted), else vmx_fix(r) */
VMXN_INL uint32x4_t vmxn_nan2(uint32x4_t r, uint32x4_t a, uint32x4_t b) {
    const uint32x4_t q = vdupq_n_u32(0x7FC00000u);
    r = vmxn_fix(r);
    r = vbslq_u32(vmxn_isnan(b), vorrq_u32(b, q), r);
    return vbslq_u32(vmxn_isnan(a), vorrq_u32(a, q), r);
}
/* vmx_vnan1(r, b): NaN B (quieted), else vmx_fix(r) */
VMXN_INL uint32x4_t vmxn_nan1(uint32x4_t r, uint32x4_t b) {
    const uint32x4_t q = vdupq_n_u32(0x7FC00000u);
    r = vmxn_fix(r);
    return vbslq_u32(vmxn_isnan(b), vorrq_u32(b, q), r);
}
/* CR6 nibble [all, 0, none, 0] from all-ones/zero lane mask */
VMXN_INL uint32_t vmxn_cr6(uint32x4_t mask) {
    const uint32_t mn = vminvq_u32(mask);
    const uint32_t mx = vmaxvq_u32(mask);
    return (mn ? 8u : 0u) | (mx ? 0u : 2u);
}

/* Integer element-wise shifts (word) */
VMXN_INL void vmx_vslw_neon(VMX_D, VMX_A, VMX_B) {
    const uint32x4_t a = vmxn_ld(a_);
    const int32x4_t s = vandq_s32(vreinterpretq_s32_u32(vmxn_ld(b_)), vdupq_n_s32(31));
    vmxn_st(d_, vshlq_u32(a, s));
}
VMXN_INL void vmx_vsrw_neon(VMX_D, VMX_A, VMX_B) {
    const uint32x4_t a = vmxn_ld(a_);
    const int32x4_t s = vnegq_s32(vandq_s32(vreinterpretq_s32_u32(vmxn_ld(b_)), vdupq_n_s32(31)));
    vmxn_st(d_, vshlq_u32(a, s));
}
VMXN_INL void vmx_vsraw_neon(VMX_D, VMX_A, VMX_B) {
    const int32x4_t a = vreinterpretq_s32_u32(vmxn_ld(a_));
    const int32x4_t s = vnegq_s32(vandq_s32(vreinterpretq_s32_u32(vmxn_ld(b_)), vdupq_n_s32(31)));
    vmxn_st(d_, vreinterpretq_u32_s32(vshlq_s32(a, s)));
}
VMXN_INL uint32_t vmx_vcmpequw_neon(VMX_D, VMX_A, VMX_B) {
    uint32x4_t a, b;
    memcpy(&a, a_, 16);
    memcpy(&b, b_, 16);
    const uint32x4_t c = vceqq_u32(a, b);
    memcpy(d_, &c, 16);
    return vmxn_cr6(c);
}

/* Floating-point binary ops (flush_in = 1): vaddfp / vsubfp */
VMXN_INL void vmx_vaddfp_neon(VMX_D, VMX_A, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t x = vmxn_flush(vmxn_ld(a_), nj);
    const uint32x4_t y = vmxn_flush(vmxn_ld(b_), nj);
    const uint32x4_t z = vreinterpretq_u32_f32(vaddq_f32(vreinterpretq_f32_u32(x), vreinterpretq_f32_u32(y)));
    vmxn_st(d_, vmxn_flush(vmxn_nan2(z, x, y), nj));
}
VMXN_INL void vmx_vsubfp_neon(VMX_D, VMX_A, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t x = vmxn_flush(vmxn_ld(a_), nj);
    const uint32x4_t y = vmxn_flush(vmxn_ld(b_), nj);
    const uint32x4_t z = vreinterpretq_u32_f32(vsubq_f32(vreinterpretq_f32_u32(x), vreinterpretq_f32_u32(y)));
    vmxn_st(d_, vmxn_flush(vmxn_nan2(z, x, y), nj));
}

/* vmaxfp / vminfp (flush_in = 0): max(-0,+0)=+0, min(-0,+0)=-0, NaNs by vnan2, output flushed */
VMXN_INL void vmx_vmaxfp_neon(VMX_D, VMX_A, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t x = vmxn_ld(a_), y = vmxn_ld(b_);
    const float32x4_t xf = vreinterpretq_f32_u32(x), yf = vreinterpretq_f32_u32(y);
    uint32x4_t z = vandq_u32(x, y);
    z = vbslq_u32(vcgtq_f32(yf, xf), y, z);
    z = vbslq_u32(vcgtq_f32(xf, yf), x, z);
    vmxn_st(d_, vmxn_flush(vmxn_nan2(z, x, y), nj));
}
VMXN_INL void vmx_vminfp_neon(VMX_D, VMX_A, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t x = vmxn_ld(a_), y = vmxn_ld(b_);
    const float32x4_t xf = vreinterpretq_f32_u32(x), yf = vreinterpretq_f32_u32(y);
    uint32x4_t z = vorrq_u32(x, y);
    z = vbslq_u32(vcltq_f32(yf, xf), y, z);
    z = vbslq_u32(vcltq_f32(xf, yf), x, z);
    vmxn_st(d_, vmxn_flush(vmxn_nan2(z, x, y), nj));
}

/* vmaddfp: flush(fix(fmaf(a, c, b))) with a, b, c flushed */
VMXN_INL void vmx_vmaddfp_neon(VMX_D, VMX_A, VMX_B, VMX_C, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const float32x4_t x = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(a_), nj));
    const float32x4_t y = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(b_), nj));
    const float32x4_t z = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(c_), nj));
    const uint32x4_t r = vreinterpretq_u32_f32(vfmaq_f32(y, x, z));
    vmxn_st(d_, vmxn_flush(vmxn_fix(r), nj));
}
/* vnmsubfp: flush(fix(-fmaf(a, c, -b))) with a, b, c flushed */
VMXN_INL void vmx_vnmsubfp_neon(VMX_D, VMX_A, VMX_B, VMX_C, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const float32x4_t x = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(a_), nj));
    const float32x4_t y = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(b_), nj));
    const float32x4_t z = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(c_), nj));
    const uint32x4_t r = veorq_u32(vreinterpretq_u32_f32(vfmaq_f32(vnegq_f32(y), x, z)), vdupq_n_u32(0x80000000u));
    vmxn_st(d_, vmxn_flush(vmxn_fix(r), nj));
}

/* vrefp / vrsqrtefp (IEEE divide / sqrt, nanmode 2, flush_in = 1) */
VMXN_INL void vmx_vrefp_neon(VMX_D, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t y = vmxn_flush(vmxn_ld(b_), nj);
    const uint32x4_t z = vreinterpretq_u32_f32(vdivq_f32(vdupq_n_f32(1.0f), vreinterpretq_f32_u32(y)));
    vmxn_st(d_, vmxn_flush(vmxn_nan1(z, y), nj));
}
VMXN_INL void vmx_vrsqrtefp_neon(VMX_D, VMX_B, uint32_t vscr) {
    const uint32x4_t nj = vmxn_nj(vscr);
    const uint32x4_t y = vmxn_flush(vmxn_ld(b_), nj);
    const uint32x4_t z = vreinterpretq_u32_f32(vdivq_f32(vdupq_n_f32(1.0f), vsqrtq_f32(vreinterpretq_f32_u32(y))));
    vmxn_st(d_, vmxn_flush(vmxn_nan1(z, y), nj));
}

/* int <-> float conversions */
VMXN_INL void vmx_vcfux_neon(VMX_D, VMX_B, unsigned uimm) {
    const float32x4_t f = vcvtq_f32_u32(vmxn_ld(b_));
    const float32x4_t s = vreinterpretq_f32_u32(vdupq_n_u32((127u - (uimm & 31u)) << 23));
    vmxn_st(d_, vreinterpretq_u32_f32(vmulq_f32(f, s)));
}
VMXN_INL void vmx_vcfsx_neon(VMX_D, VMX_B, unsigned uimm) {
    const float32x4_t f = vcvtq_f32_s32(vreinterpretq_s32_u32(vmxn_ld(b_)));
    const float32x4_t s = vreinterpretq_f32_u32(vdupq_n_u32((127u - (uimm & 31u)) << 23));
    vmxn_st(d_, vreinterpretq_u32_f32(vmulq_f32(f, s)));
}
VMXN_INL void vmx_vctsxs_neon(VMX_D, VMX_B, unsigned uimm, uint32_t* vscr) {
    const float32x4_t s = vreinterpretq_f32_u32(vdupq_n_u32((127u + (uimm & 31u)) << 23));
    const float32x4_t f = vmulq_f32(vreinterpretq_f32_u32(vmxn_ld(b_)), s);
    const uint32x4_t sat = vorrq_u32(vcltq_f32(f, vdupq_n_f32(-2147483648.0f)),
                                     vcgeq_f32(f, vdupq_n_f32(2147483648.0f)));
    if (vmaxvq_u32(sat)) *vscr |= VMX_SAT;
    vmxn_st(d_, vreinterpretq_u32_s32(vcvtq_s32_f32(f)));
}

/* Floating-point compares: ordered, operands flushed, raw all-ones/zero mask */
#define VMXN_CMPF(name, cmp_op) \
VMXN_INL uint32_t name(VMX_D, VMX_A, VMX_B, uint32_t vscr) { \
    const uint32x4_t nj = vmxn_nj(vscr); \
    const float32x4_t x = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(a_), nj)); \
    const float32x4_t y = vreinterpretq_f32_u32(vmxn_flush(vmxn_ld(b_), nj)); \
    const uint32x4_t c = cmp_op(x, y); \
    memcpy(d_, &c, 16); \
    return vmxn_cr6(c); }
VMXN_CMPF(vmx_vcmpeqfp_neon, vceqq_f32)
VMXN_CMPF(vmx_vcmpgefp_neon, vcgeq_f32)
VMXN_CMPF(vmx_vcmpgtfp_neon, vcgtq_f32)

#define vmx_vslw     vmx_vslw_neon
#define vmx_vsrw     vmx_vsrw_neon
#define vmx_vsraw    vmx_vsraw_neon
#define vmx_vcmpequw vmx_vcmpequw_neon
#define vmx_vaddfp   vmx_vaddfp_neon
#define vmx_vsubfp   vmx_vsubfp_neon
#define vmx_vmaxfp   vmx_vmaxfp_neon
#define vmx_vminfp   vmx_vminfp_neon
#define vmx_vmaddfp  vmx_vmaddfp_neon
#define vmx_vnmsubfp vmx_vnmsubfp_neon
#define vmx_vrefp    vmx_vrefp_neon
#define vmx_vrsqrtefp vmx_vrsqrtefp_neon
#define vmx_vcfux    vmx_vcfux_neon
#define vmx_vcfsx    vmx_vcfsx_neon
#define vmx_vctsxs   vmx_vctsxs_neon
#define vmx_vcmpeqfp vmx_vcmpeqfp_neon
#define vmx_vcmpgefp vmx_vcmpgefp_neon
#define vmx_vcmpgtfp vmx_vcmpgtfp_neon

#ifdef __cplusplus
}
#endif
#endif /* PPU_VMX_NEON_H */

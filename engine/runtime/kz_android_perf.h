#ifndef KZ_ANDROID_PERF_H
#define KZ_ANDROID_PERF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void kz_perf_pin_big_core(const char* name);
void kz_perf_pin_prime_core(const char* name);
void kz_perf_pin_render_core(const char* name);
void kz_perf_pin_spu_core(const char* name);
void kz_perf_pin_little_core(const char* name);
void kz_perf_register_audio_mixer(const char* name);
void kz_perf_set_audio_little(int on);
void kz_perf_report_frame_ns(uint64_t frame_ns);

#ifdef __cplusplus
}
#endif

#endif /* KZ_ANDROID_PERF_H */

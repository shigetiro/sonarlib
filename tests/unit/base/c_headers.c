// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: base's public headers must be valid C, because C game code calls the API directly. */
#include <sonar/adpcm.h>
#include <sonar/base/rate.h>
#include <sonar/math.h>
#include <sonar/rate.h>
#include <sonar/time.h>

int sl_test_base_c_headers(void);

int sl_test_base_c_headers(void) {
    sl_mat34 m = sl_mat34_identity();
    m.m[0][3] = 5.0f;
    const sl_mat44 p = sl_mat44_identity();
    const sl_quat q = sl_quat_identity();
    const sl_vec3 v = {1.0f, 2.0f, 3.0f};
    const sl_vec2 uv = {0.5f, 0.25f};
    const sl_vec4 color = {1.0f, 1.0f, 1.0f, 0.5f};
    if (m.m[0][0] != 1.0f || m.m[0][3] != 5.0f || p.m[3][3] != 1.0f || q.w != 1.0f || v.z != 3.0f || uv.y != 0.25f ||
        color.w != 0.5f)
        return 1;

    const sl_rate ntsc = {60000, 1001};
    const sl_rate gameplay = sl_rate_divide(ntsc, 3);
    if (!sl_rate_is_valid(gameplay) || gameplay.num != 20000 || !sl_rate_equal(gameplay, (sl_rate){40000, 2002}))
        return 2;
    if (sl_rate_time_ns(ntsc, 60000) != UINT64_C(1001) * SL_NS_PER_SECOND || sl_rate_count_at_ns(ntsc, 0) != 0)
        return 3;
    if (sl_rate_convert(3, gameplay, ntsc) != 9 || sl_muldiv_u64(UINT64_MAX, 2, 4) != UINT64_MAX / 2)
        return 4;
    const uint64_t now = sl_time_now_ns();
    sl_time_sleep_until_ns(now);
    sl_time_sleep_ns(0);
    if (sl_time_now_ns() < now)
        return 5;
    const int16_t coefs[16] = {0};
    const uint8_t frame[SL_DSP_ADPCM_FRAME_BYTES] = {0x01, 0x70};
    sl_dsp_adpcm_context adpcm = {0, 0, 0};
    uint32_t nibble = 0;
    int16_t sample = 0;
    if (sl_dsp_adpcm_decode(frame, sizeof frame, coefs, &adpcm, &nibble, &sample, 1) != 1 || sample != 14 ||
        sl_dsp_adpcm_index(sl_dsp_adpcm_nibble(14)) != 14)
        return 6;
    return 0;
}

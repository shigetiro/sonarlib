// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/yaz0/yaz0.h>

int sl_test_yaz0_c(void) {
    const unsigned char raw[16] = {'A', 'A', 'A', 'A', 'B', 'B', 'B', 'B', 'A', 'A', 'A', 'A', 'B', 'B', 'B', 'B'};
    unsigned char enc[64];
    unsigned char dec[16];
    size_t enc_len = 0, dec_len = 0, probe = 0;
    if (sl_yaz0_encode(raw, sizeof(raw), enc, sizeof(enc), &enc_len) != SL_OK)
        return 1;
    if (!sl_yaz0_is_compressed(enc, enc_len))
        return 2;
    if (sl_yaz0_decoded_size(enc, enc_len, &probe) != SL_OK || probe != sizeof(raw))
        return 3;
    if (sl_yaz0_decode(enc, enc_len, dec, sizeof(dec), &dec_len) != SL_OK || dec_len != sizeof(raw))
        return 4;
    for (size_t i = 0; i < sizeof(raw); ++i) {
        if (dec[i] != raw[i])
            return 5;
    }
    return 0;
}

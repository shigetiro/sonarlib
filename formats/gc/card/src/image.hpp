// SPDX-License-Identifier: GPL-3.0-or-later
// An opened card image: the reader's state, which points into the caller's image. card.h declares it opaque; the
// reader and the format's tests see its fields.
#pragma once

#include <sonar/fmt/card/card.h>

struct sl_card_image {
    const uint8_t* data;
    size_t size;
    uint32_t directory;   // the current directory copy's block: 1 or 2
    uint32_t block_table; // the current block table copy's block: 3 or 4
    sl_card_image_info info;
};

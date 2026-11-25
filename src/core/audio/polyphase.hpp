// SPDX-License-Identifier: GPL-3.0-or-later
// The AX microcode's four-tap polyphase resampler reads its weights from the DSP's coefficient ROM: four banks of
// 128 phases, four taps each, in 1.15 fixed point. sonarlib carries no ROM. Its default table is computed by the
// formula of Dolphin's free replacement ROM (https://github.com/dolphin-emu/dolphin, commit 86d55480,
// docs/DSP/free_dsp_rom/generate_coefs.py, GPL-2.0-or-later, copyright Dolphin Emulator Project): windowed sincs
// cut off at 0.5, 0.75 and 1 of the console rate's Nyquist frequency in banks 0 to 2, and silence in bank 3. That
// file also patches 23 values to the real ROM's for the GBA link microcode; the AX microcode never reads them, and
// they are left out. A player's own ROM may replace the whole table (sl_audio_desc.polyphase_coefs).
#pragma once

#include <cstdint>

namespace sonar::audio {

constexpr uint32_t polyphase_banks = 4;
constexpr uint32_t polyphase_phases = 128;
constexpr uint32_t polyphase_size = polyphase_banks * polyphase_phases * 4;

// Fills `table` with the default weights, as the ROM orders them: bank, then phase, then tap from the oldest sample.
void polyphase_default(int16_t* table);

} // namespace sonar::audio

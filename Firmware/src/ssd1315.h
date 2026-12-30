// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

namespace ssd1315 {
// Return the detected 7-bit I2C address, or zero for headless operation.
uint8_t begin();
// A group starting with this non-printable marker holds one 18x32 glyph
// in its second cell. The same group is stored in both bottom rows.
constexpr uint8_t ClockGlyph = 0;

// Write three 7x16 cells or one clock glyph, one 8-pixel page per call.
bool write(uint8_t page, uint8_t group, const uint8_t *characters);
}

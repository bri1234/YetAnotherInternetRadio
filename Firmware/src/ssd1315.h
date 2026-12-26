// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

namespace ssd1315 {
// Return the detected 7-bit I2C address, or zero for headless operation.
uint8_t begin();
// Write three adjacent 6x16 cells, one 8-pixel page per call.
bool write(uint8_t page, uint8_t group, const uint8_t *characters);
}

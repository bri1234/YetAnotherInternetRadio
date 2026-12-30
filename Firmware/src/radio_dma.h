// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

constexpr uint32_t RadioDmaMaxWords = 96;
extern uint32_t radioDmaWords;
extern volatile uint32_t radioDmaEmpty;

// Single TX writer. Fill at most the returned number of stereo words and
// commit before leaving the audio task. A full queue returns zero immediately.
extern "C" unsigned radioDmaWriteSpan(uint32_t **dest);
extern "C" void radioDmaCommit(unsigned count);

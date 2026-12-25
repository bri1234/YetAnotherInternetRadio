// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

constexpr uint32_t RadioDmaMaxWords = 128;
extern uint32_t radioDmaWords;
extern volatile uint32_t radioDmaEmpty;

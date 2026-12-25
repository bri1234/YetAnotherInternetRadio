// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>

void monitorMemory();
#ifdef ARDUINO
void radioReport(const char *format, ...);
void recordRing(size_t bytes, size_t capacity);
#else
inline void recordRing(size_t, size_t) {}
#endif

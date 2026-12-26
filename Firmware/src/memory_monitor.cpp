// SPDX-License-Identifier: GPL-3.0-only
#include <Arduino.h>
#include <lwip/stats.h>
#include "memory_monitor.h"
#include "audio.h"
#include <stdarg.h>

extern "C" size_t umm_get_oom_count(void);
extern "C" size_t umm_free_heap_size_min(void);
extern "C" void radio_pool_stats(unsigned *peaks, unsigned *misses);
extern volatile uint8_t radioDmaMin, radioDmaMax;

namespace {
struct Range {
    unsigned low = UINT32_MAX;
    unsigned high = 0;
};
Range rings[2];

// Generate labels in the same order as the lwIP pool enumeration.
const char *poolLabel(unsigned index) {
    switch (index) {
#define LWIP_MEMPOOL(name, num, size, desc) case MEMP_##name: return PSTR(#name);
#include <lwip/priv/memp_std.h>
    default: return PSTR("unknown");
    }
}
}

// Print::printf_P allocates on the heap for lines over 63 bytes. All
// diagnostics run cooperatively, so one fixed line buffer is sufficient.
void radioReport(const char *format, ...) {
    static char line[192];
    va_list args;
    va_start(args, format);
    const int n = vsnprintf_P(line, sizeof(line), format, args);
    va_end(args);
    if (n > 0 && size_t(n) < sizeof(line)) Serial.write(line, n);
}

void recordRing(size_t bytes, size_t capacity) {
    if (!capacity) return;
    Range &r = rings[capacity == 3072];
    if (bytes < r.low) r.low = bytes;
    if (bytes > r.high) r.high = bytes;
}

void monitorMemory() {
    // At most one short line per pass. Never wait for UART space.
    static uint32_t last;
    static unsigned page;
    static uint32_t minBlock = UINT32_MAX, minStack = UINT32_MAX;
    const uint32_t now = millis();
    if (now - last < 500 || Serial.availableForWrite() < 112) return;
    last = now;
    if (page % 2 == 0) {
        uint32_t heap, block;
        uint8_t frag;
        ESP.getHeapStats(&heap, &block, &frag);
        minBlock = std::min(minBlock, block);
        minStack = std::min(minStack, ESP.getFreeContStack());
        radioReport(PSTR("mem heap=%u min=%u block=%u blockMin=%u stackMin=%u oom=%u lwFail=%u\n"),
                        heap, unsigned(umm_free_heap_size_min()), block, minBlock, minStack,
                        unsigned(umm_get_oom_count()), unsigned(lwip_stats.mem.err));
    } else {
        const unsigned slot = page / 2;
        if (slot == 1 && rings[1].low == UINT32_MAX) {
            unsigned peaks[2], misses[2];
            radio_pool_stats(peaks, misses);
            radioReport(PSTR("mem wifiRX=%u/16 wifiTX=%u/10 rxMiss=%u txMiss=%u\n"),
                        peaks[0], peaks[1], misses[0], misses[1]);
        } else if (slot < 2) {
            const Range &r = rings[slot];
            if (r.low != UINT32_MAX) {
                radioReport(PSTR("mem ring=%u min=%u max=%u\n"),
                                slot ? 3072U : unsigned(StreamBufferBytes), r.low, r.high);
            }
        } else if (slot == 2) {
            const unsigned low = radioDmaMin;
            if (low != 255) {
                radioReport(PSTR("mem dmaSlots=15 min=%u max=%u\n"), low, unsigned(radioDmaMax));
            }
        } else {
            const unsigned index = slot - 3;
            const auto *pool = lwip_stats.memp[index];
            if (pool) {
                char label[24] = {};
                strncpy_P(label, poolLabel(index), sizeof(label) - 1);
                radioReport(PSTR("mem pool=%s used=%u max=%u capacity=%u misses=%u\n"),
                                label, unsigned(pool->used), unsigned(pool->max),
                                unsigned(pool->avail), unsigned(pool->err));
            }
        }
    }
    page = (page + 1) % (2 * (MEMP_MAX + 3));
}

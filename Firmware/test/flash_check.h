// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <coredecls.h>
#include <esp8266_peri.h>

extern "C" uint32_t __crc_len, __crc_val;

namespace {
constexpr uintptr_t MappedFlash = 0x40200000;
uint32_t imageBytes, imageCrc;

void flashTestBegin() {
    imageBytes = __crc_len;
    imageCrc = __crc_val;
    if (imageBytes < 0x1018 || imageBytes > 0x100000) {
        radioReport(PSTR("flash invalid size=%u\n"), imageBytes);
        imageBytes = 0;
        return;
    }
    const uint32_t start = micros();
    const bool good = ESP.checkFlashCRC();
    const uint32_t elapsed = micros() - start;
    radioReport(PSTR("flash boot=%u bytes=%u crc=%08x us=%u MHz=%u cpu=%u clk=%08x mux=%08x\n"),
                unsigned(good), imageBytes, imageCrc, elapsed, ESP.getFlashChipSpeed() / 1000000,
                ESP.getCpuFreqMHz(), SPI0CLK, GPMUX);
}

// Sweep the mapped image repeatedly, yielding to playback between chunks.
// elf2bin substitutes zero for the two embedded CRC metadata words.
void flashTestStep() {
    static uint32_t offset, last, passes, errors, crc = ~0U;
    if (!imageBytes || millis() - last < 4) return;
    last = millis();
    const uint32_t field = uintptr_t(&__crc_len) - MappedFlash;
    if (offset == field) {
        const uint32_t zero[2] = {};
        crc = crc32(zero, sizeof(zero), crc);
        offset += sizeof(zero);
    }
    const uint32_t end = offset < field ? field : imageBytes;
    const uint32_t n = std::min(uint32_t(256), end - offset);
    crc = crc32(reinterpret_cast<const void *>(MappedFlash + offset), n, crc);
    offset += n;
    if (offset == imageBytes) {
        ++passes;
        if (crc != imageCrc || imageCrc != __crc_val || imageBytes != __crc_len) ++errors;
        radioReport(PSTR("flash passes=%u errors=%u crc=%08x clk=%08x mux=%08x\n"),
                    passes, errors, crc, SPI0CLK, GPMUX);
        offset = 0;
        crc = ~0U;
    }
}
} // namespace

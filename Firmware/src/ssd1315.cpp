// SPDX-License-Identifier: GPL-3.0-only
#include <Arduino.h>
#include "ssd1315.h"
#include "oled_font.h"
#include "clock_font.h"

namespace ssd1315 {
namespace {
constexpr uint32_t Clock = 1U << D1, Data = 1U << D2;
uint8_t address;

// Dedicated SSD1315 bus. Enable the low output to pull down, release to pull up.
// Leave interrupts enabled. The panel does not require clock stretching.
bool sendByte(uint8_t value) {
    for (unsigned mask = 0x80; mask; mask >>= 1) {
        if (value & mask) GPEC = Data;
        else GPES = Data;
        delayMicroseconds(2);
        GPEC = Clock;
        delayMicroseconds(2);
        GPES = Clock;
    }
    GPEC = Data;
    delayMicroseconds(2);
    GPEC = Clock;
    delayMicroseconds(2);
    const bool ack = (GPI & (Clock | Data)) == Clock;
    GPES = Clock;
    return ack;
}

bool transfer(uint8_t control, const uint8_t *bytes, unsigned count) {
    if ((GPI & (Clock | Data)) != (Clock | Data)) return false;
    GPES = Data; // START
    delayMicroseconds(2);
    GPES = Clock;
    bool ok = sendByte(address << 1) && sendByte(control);
    for (unsigned i = 0; ok && i < count; ++i) ok = sendByte(bytes[i]);
    GPES = Data;
    delayMicroseconds(2);
    GPEC = Clock;
    delayMicroseconds(2);
    GPEC = Data; // STOP, including after a NACK
    delayMicroseconds(2);
    return ok;
}

bool position(uint8_t page, uint8_t x) {
    const uint8_t commands[] = {uint8_t(0xb0 | page), uint8_t(x & 15), uint8_t(0x10 | (x >> 4))};
    return transfer(0, commands, sizeof(commands));
}

bool initialize() {
    const uint8_t init[] = {
        0xae, 0xd5, 0x90, 0xa8, 63, 0xd3, 0, 0x40, // off, clock, 64 rows, origin
        0xa1, 0xc8, 0xda, 0x12, 0x81, 0x7f,         // orientation, COM pins, contrast
        0xd9, 0x22, 0xdb, 0x30, 0xa4, 0xa6,         // precharge, VCOM, normal RAM display
        0xad, 0x10, 0x8d, 0x14, 0x20, 2             // internal Iref, charge pump, page mode
    };
    if (!transfer(0, init, sizeof(init))) return false;
    const uint8_t blank[16] = {};
    for (unsigned page = 0; page < 8; ++page) {
        if (!position(page, 0)) return false;
        for (unsigned x = 0; x < 128; x += sizeof(blank))
            if (!transfer(0x40, blank, sizeof(blank))) return false;
        yield();
    }
    const uint8_t on = 0xaf;
    return transfer(0, &on, 1);
}
} // namespace

uint8_t begin() {
    pinMode(D1, INPUT_PULLUP);
    pinMode(D2, INPUT_PULLUP);
    GPOC = Clock | Data;
    delay(10);
    for (address = 0x3c; address <= 0x3d; ++address)
        if (initialize()) return address;
    address = 0;
    return 0;
}

bool write(uint8_t page, uint8_t group, const uint8_t *characters) {
    uint8_t pixels[18] = {};
    if (characters[0] == ClockGlyph) {
        clockPixels(pixels, characters[1], page);
    } else for (unsigned i = 0; i < 3; ++i) {
        for (unsigned col = 0; col < 5; ++col) {
            uint8_t bits = pgm_read_byte(&font[characters[i] - ' '][col]);
            // Double the height of each pixel, expanding four bits into eight.
            bits = (page & 1) ? (bits >> 4) : (bits & 15);
            bits = (bits | (bits << 2)) & 0x33;
            bits = (bits | (bits << 1)) & 0x55;
            pixels[6 * i + col] = bits | (bits << 1);
        }
    }
    return position(page, 1 + group * sizeof(pixels)) && transfer(0x40, pixels, sizeof(pixels));
}
} // namespace ssd1315

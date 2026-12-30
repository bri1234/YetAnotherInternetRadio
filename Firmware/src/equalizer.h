// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

struct Equalizer {
    static constexpr int Limit = 6;
    bool enabled;
    int8_t db[3];

    // Signed five-bit levels. Legacy records have all EQ bits clear.
    uint16_t pack() const {
        uint16_t bits = enabled;
        for (unsigned i = 0; i < 3; ++i)
            bits |= (db[i] & 31) << (1 + 5 * i);
        return bits;
    }

    bool unpack(uint32_t bits) {
        if (bits > 65535) return false;
        enabled = bits & 1;
        bits >>= 1;
        for (auto &value : db) {
            value = int((bits & 31) ^ 16) - 16;
            // Preserve valid records from the original ±12 dB controls.
            if (value < -12 || value > 12) return false;
            if (value < -Limit) value = -Limit;
            if (value > Limit) value = Limit;
            bits >>= 5;
        }
        return true;
    }
};

extern Equalizer equalizer;
void setEqualizer(Equalizer value);

struct SubbandFilter {
    uint16_t gain[3];
    bool active;

    void configure(const Equalizer &settings);

    void apply(int32_t *samples) const {
        unsigned start = 0;
        for (unsigned band = 0; band < 3; ++band) {
            const unsigned end = band == 0 ? 1 : band == 1 ? 6 : 32;
            const int32_t factor = gain[band];
            if (factor != 32768) {
                // Split x into signed high bits and a positive Q15 remainder.
                // Both products fit in int32_t, including INT32_MIN at unity.
                for (unsigned i = start; i < end; ++i) {
                    const int32_t x = samples[i];
                    samples[i] = (x >> 15) * factor + (((x & 32767) * factor + 16384) >> 15);
                }
            }
            start = end;
        }
    }
};
extern SubbandFilter subbandFilter;

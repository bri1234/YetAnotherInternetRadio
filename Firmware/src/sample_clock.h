// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

// The ESP8266 I2S divider produces 48076.9 Hz for a 48000 Hz source.
// Advance in Q15 input-sample units for every accepted stereo output pair.
// Keep the phase across MP3 blocks, including when DMA temporarily fills up.
class SampleClock {
    static constexpr int One = 32768;
    int step = One, phase = One;
    int16_t previous[2] = {};

public:
    void begin(unsigned source, float actual) {
        step = actual > 0 ? int(source * float(One) / actual + 0.5f) : One;
        if (step <= 0) step = One;
        phase = One;
        previous[0] = previous[1] = 0;
    }

    static int scale(int16_t value, int gain) {
        return (value * gain + 16384) >> 15;
    }

    // Match AudioOutputI2S at unity gain, including its negative clipping limit.
    static uint16_t channel(int value) {
        return uint16_t(value < -32767 ? -32767 : value);
    }

    // Resume even halfway through an interpolated input sample. The low
    // half-word is left, just like AudioOutputI2S::ConsumeSample on ESP8266.
    unsigned render(uint32_t *dest, unsigned room, const int16_t *left,
                    const int16_t *right, unsigned length, unsigned &sample, int gain) {
        unsigned written = 0;
        while (sample < length) {
            const int l = scale(left[sample], gain);
            const int r = scale(right[sample], gain);
            while (phase <= One) {
                if (written == room) return written;
                const int a = One - phase;
                const int outL = (previous[0] * a + l * phase) >> 15;
                const int outR = (previous[1] * a + r * phase) >> 15;
                dest[written++] = channel(outL) | (uint32_t(channel(outR)) << 16);
                phase += step;
            }
            phase -= One;
            previous[0] = l;
            previous[1] = r;
            ++sample;
        }
        return written;
    }
};

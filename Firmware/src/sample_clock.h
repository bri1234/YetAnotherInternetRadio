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

    template<class Output>
    bool write(Output &output, int16_t left, int16_t right, uint32_t &pairs) {
        while (phase <= One) {
            const int a = One - phase;
            int16_t pair[2] = {
                int16_t((previous[0] * a + left * phase) >> 15),
                int16_t((previous[1] * a + right * phase) >> 15)
            };
            if (!output.ConsumeSample(pair)) return false;
            phase += step;
            ++pairs;
        }
        phase -= One;
        previous[0] = left;
        previous[1] = right;
        return true;
    }
};

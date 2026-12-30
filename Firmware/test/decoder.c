// SPDX-License-Identifier: GPL-3.0-only
// Run the actual fixed-point decoder separately from the scheduler mocks.
#include <pgmspace.h>
#include "config.h"
#include "decoder.h"
#include "test_mp3.h"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

int main(void) {
    mad_granule bands[2][2];
    mad_fixed_t overlap[2][32][18], right[576];
    mad_filter filters[2];
    struct mad_frame frame = {.sbsample = bands, .overlap = overlap, .xr_raw = right};
    struct mad_synth synth = {.left = &filters[0], .right = &filters[1]};
    struct mad_stream stream;
    mad_stream_init(&stream);
    mad_frame_init(&frame);
    mad_synth_init(&synth);

    uint8_t input[sizeof(testMp3) + MAD_BUFFER_GUARD];
    memcpy(input, testMp3, sizeof(testMp3));
    memcpy(input + sizeof(testMp3), testMp3, MAD_BUFFER_GUARD);
    uint32_t hash = 2166136261U;
    for (unsigned n = 0; n < 4; ++n) {
        mad_stream_buffer(&stream, input, sizeof(input));
        assert(mad_frame_decode(&frame, &stream) == 0);
        assert(MAD_NSBSAMPLES(&frame.header) == 36);
        for (unsigned block = 0; block < 36; ++block) {
            mad_synth_frame_onens(&synth, &frame, block);
            assert(synth.pcm.channels == 2 && synth.pcm.length == 32);
            for (unsigned ch = 0; ch < 2; ++ch)
                for (unsigned i = 0; i < 32; ++i)
                    hash = (hash ^ (uint16_t)synth.pcm.samples[ch][i]) * 16777619U;
        }
    }
    // Reference PCM from the original decoder, including overlap and phase.
    assert(hash == 0x828573d9U);

    stream.md_len = MAD_RESERVOIR + 1;
    mad_stream_buffer(&stream, input, sizeof(input));
    assert(mad_frame_decode(&frame, &stream) == -1);
    assert(stream.error == MAD_ERROR_BADFRAMELEN && stream.md_len == 0);

    // Make the first channel claim more bits than the frame contains.
    input[6] |= 0x0f;
    input[7] = 0xff;
    mad_stream_buffer(&stream, input, sizeof(input));
    assert(mad_frame_decode(&frame, &stream) == -1);
    assert(stream.error == MAD_ERROR_BADFRAMELEN);
    puts("MP3 synthesis and reservoir tests passed.");
}

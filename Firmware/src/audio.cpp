// Yet Another Internet Radio
// Copyright (C) 2026 Torsten Brischalle
// Date: 2026-12-18
// SPDX-License-Identifier: GPL-3.0-only
//
// This program is free software. You can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3,
// as published by the Free Software Foundation.
//
// This program is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY, including the implied warranties of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE for the full text.

#include <ESP8266WiFi.h>
#include <lwip/dns.h>
#include "stream_tcp.h"
#include <AudioOutputI2S.h>
#include <core_esp8266_i2s.h>
#include <mmu_iram.h>
#ifdef ARDUINO
#include "libmad/config.h"
extern "C" {
#include "libmad/frame.h"
}
#include "libmad/mad.h"
#endif
#include "audio.h"
#include "memory_monitor.h"
#include "stations.h"
#include "network.h"
#include "stream.h"
#include "recovery.h"
#include "test_mp3.h"

#include "radio_dma.h"
#include "sample_clock.h"

Playback playback = Playback::Idle;
bool muted;
char title[161];
uint32_t underruns;
AudioStats audioStats{};
AudioMeasurements measurements{};
#if RADIO_SCHEDULER_TEST
size_t lowWater = StreamBufferBytes;
#endif

namespace {
// Q15 amplitude, rounded from 32768 * 10^((level - 60) / 20).
// The library's built-in gain has only six fractional bits.
const uint16_t gains[MaxVolume + 1] PROGMEM = {
    0, 37, 41, 46, 52, 58, 65, 73, 82, 92,
    104, 116, 130, 146, 164, 184, 207, 232, 260, 292,
    328, 368, 413, 463, 519, 583, 654, 734, 823, 924,
    1036, 1163, 1305, 1464, 1642, 1843, 2068, 2320, 2603, 2920,
    3277, 3677, 4125, 4629, 5193, 5827, 6538, 7336, 8231, 9235,
    10362, 11627, 13045, 14637, 16423, 18427, 20675, 23198, 26029, 29205,
    32768,
};
int volume = 30;
int gain = pgm_read_word(&gains[volume]);

} // namespace

SubbandFilter subbandFilter{};

void SubbandFilter::configure(const Equalizer &settings) {
    // Normalize positive boosts before synthesis. Reuse the volume Q15 table.
    int peak = 0;
    for (int db : settings.db) if (db > peak) peak = db;
    active = false;
    for (unsigned i = 0; i < 3; ++i) {
        gain[i] = pgm_read_word(&gains[MaxVolume + settings.db[i] - peak]);
        if (settings.enabled && gain[i] != 32768) active = true;
    }
}

int volumeLevel() {
    return volume;
}

void adjustVolume(int delta) {
    volume += delta;
    if (volume < 0) volume = 0;
    if (volume > MaxVolume) volume = MaxVolume;
    gain = pgm_read_word(&gains[volume]);
}

namespace {
uint8_t ringStorage[StreamBufferBytes];
Mp3Ring ring;
StreamBody body;
AudioOutputI2S output;
StreamTcp transport;
enum class Stage { Resolve, Resolving, DnsFailed, Open, Handshake, Response };
Stage stage = Stage::Resolve;
uint32_t activity, retryAt, selectedAt;
StreamProgress progress;
RetryDelay backoff;
size_t headerBytes;
bool outputOn;
ip_addr_t address;
uintptr_t dnsRequest;
constexpr uint32_t DnsTimeoutMs = 2500;
uint8_t redirects;
uint32_t localStart, localFrames, localErrors, localEmpty;
uint32_t testFrames, testErrors, testEmpty, testBytes;

// Wall time spent in the decoder and output pump over the last full second.
struct PumpTiming {
    uint32_t start, busy, decoding, calls, average, pumpPct, decodePct;

    void record(uint32_t begin) {
        const uint32_t now = micros();
        busy += now - begin;
        const uint32_t elapsed = now - start;
        if (elapsed >= 1000000) {
            average = calls ? decoding / calls : 0;
            pumpPct = uint64_t(busy) * 100 / elapsed;
            decodePct = uint64_t(decoding) * 100 / elapsed;
            start = now;
            busy = decoding = calls = 0;
        }
    }
} timing{};

// One fixed-size result per test. Stop at the first stream error so reconnects
// cannot silently reset the counters or extend the measurement.
enum class Outcome : uint8_t { Unused, Connecting, Running, Complete, Cancelled, Failed };
struct Result {
    Outcome state;
    int8_t weakest;
    uint32_t stationId, elapsed, bytes, steadyRate, wait, heap, largest, dma;
    uint32_t frames, errors, refills, empty, checked, broken, loopUs, pumpUs, yieldUs;
};
Result results[4];
struct Trial {
    StreamTest mode;
    uint32_t start, warmTime, warmBytes, sampled, errors, frames, refills, empty;
    // Valid only while a test is selected, including its connection phase.
    Result &result() { return results[unsigned(mode) - 1]; }
    bool running() { return mode != StreamTest::Off && result().state == Outcome::Running; }
} trial;

bool beginOutput() {
    if (outputOn) return true;
    // The small-DMA comparison uses 64 words per block.
    // Normal playback uses all preallocated descriptors.
    radioDmaWords = trial.mode == StreamTest::Small ? 64 : RadioDmaMaxWords;
    if (!output.begin()) return false;
    outputOn = true;
    timing = {};
    timing.start = micros();
    return true;
}

// Reset on each HTTP 200 response. Socket bytes include ICY and chunk framing.
struct StreamCounters {
    uint32_t interval, received, audio, consumed, discarded, badBoundaries, lastBadOffset;
    uint32_t windowStart, previousReceived, previousAudio, socketRate, audioRate;
    uint32_t waitingSince, maxWait, minimum;
    bool waiting;
    uint32_t checked, broken, lastBroken, ringChanges;
    uint8_t expected[4];
    bool compareNext;

    static unsigned frameBytes(const uint8_t *p) {
        if (p[0] != 0xff || (p[1] & 0xfe) != 0xfa) return 0;
        static const uint16_t kbps[] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
        static const uint16_t hz[] = {44100,48000,32000,0};
        unsigned rate = hz[(p[2] >> 2) & 3], br = kbps[p[2] >> 4];
        if (!rate || !br) return 0;
        return 144000U * br / rate + ((p[2] >> 1) & 1);
    }

    // Check MPEG-1 Layer III framing before libmad can resynchronize.
    // Compare the same four bytes across consecutive reads of the ring.
    unsigned inspect(const uint8_t *p, size_t size) {
        if (compareNext && memcmp(expected, p, sizeof(expected))) ++ringChanges;
        compareNext = false;
        const unsigned next = frameBytes(p);
        if (!next) return 0;
        if (next + 4 > size) return next;
        ++checked;
        if (p[next] != 0xff || (p[next+1] & 0xfe) != 0xfa ||
            (p[next+2] & 12) != (p[2] & 12)) {
            ++broken;
            lastBroken = consumed + discarded + next;
        }
        return next;
    }

    void update(uint32_t now, size_t bytes, size_t payload) {
        if (waiting) {
            maxWait = std::max(maxWait, now - waitingSince);
        }
        if (!bytes && !waiting) {
            waitingSince = now;
        }
        waiting = !bytes;
        received += bytes;
        audio += payload;
        const uint32_t elapsed = now - windowStart;
        if (elapsed >= 5000) {
            socketRate = uint64_t(received - previousReceived) * 1000 / elapsed;
            audioRate = uint64_t(audio - previousAudio) * 1000 / elapsed;
            windowStart = now;
            previousReceived = received;
            previousAudio = audio;
        }
    }
} counters{};

void sampleTrial() {
    Result &r = trial.result();
    const uint32_t now = millis();
    r.elapsed = now - trial.start;
    r.bytes = counters.audio;
    if (!trial.warmTime && r.elapsed >= 5000) {
        trial.warmTime = r.elapsed;
        trial.warmBytes = r.bytes;
    }
    if (trial.warmTime && r.elapsed > trial.warmTime) {
        r.steadyRate = uint64_t(r.bytes - trial.warmBytes) * 1000 / (r.elapsed - trial.warmTime);
    }
    r.wait = counters.maxWait;
    const int dbm = WiFi.RSSI();
    if (dbm >= -127 && dbm < r.weakest) r.weakest = dbm;
    r.heap = std::min(r.heap, uint32_t(ESP.getFreeHeap()));
    r.largest = std::min(r.largest, uint32_t(ESP.getMaxFreeBlockSize()));
    r.dma = outputOn ? radioDmaWords * 64 : 0;
    r.frames = measurements.frames - trial.frames;
    r.errors = audioStats.decodeErrors - trial.errors;
    r.refills = underruns - trial.refills;
    r.empty = radioDmaEmpty - trial.empty;
    r.checked = counters.checked;
    r.broken = counters.broken;
    trial.sampled = now;
}

void finishTrial(Outcome outcome) {
    if (trial.mode == StreamTest::Off) return;
    if (trial.running()) sampleTrial();
    trial.result().state = outcome;
    trial.mode = StreamTest::Off;
}

/// Incremental parser for the response status and the headers needed for playback.
struct Headers {
    char target[MaxUrl + 1];
    int code;
    uint32_t interval;
    bool chunked;
    char location[MaxUrl + 1];
    size_t pos;
    char line[MaxUrl + 96]; // Also holds the complete outgoing GET.

    /// Reset the parser for a new response.
    void clear() {
        pos = code = interval = 0;
        chunked = false;
        location[0] = 0;
    }

    /// Read the buffered status or header line and reset the write position.
    void parse() {
        line[pos] = 0;
        pos = 0;
        if (!code) {
            const char *space = strchr(line, ' ');
            code = space ? atoi(space + 1) : -1;
        } else if (!strncasecmp(line, "icy-metaint:", 12)) {
            interval = strtoul(line + 12, nullptr, 10);
        } else if (!strncasecmp(line, "transfer-encoding:", 18)) {
            chunked = strcasestr(line + 18, "chunked") != nullptr;
        } else if (!strncasecmp(line, "location:", 9)) {
            const char *value = line + 9;
            while (*value == ' ' || *value == '\t') {
                ++value;
            }
            size_t length = strlen(value);
            while (length && (value[length - 1] == ' ' || value[length - 1] == '\t')) {
                --length;
            }
            if (length <= MaxUrl) {
                memcpy(location, value, length);
                location[length] = 0;
            }
        }
    }
};

// The HTTP parser finishes before any frame is inspected. Activate the
// input array on HTTP 200 or local playback, and the parser again on stop.
union Scratch {
    Headers headers;
    uint8_t input[MAD_BUFFER_INPUT];
} scratch{};
static_assert(sizeof(Headers) <= sizeof(scratch.input), "HTTP scratch grew");

/// Aligned libmad scratch arrays placed in the extra IRAM.
struct Workspace {
    mad_granule subbands[2][2];
    mad_fixed_t overlap[2][32][18];
    mad_fixed_t spectral[576];
    mad_filter left;
    mad_filter right;
};
static_assert(sizeof(Workspace) == 20224, "Unexpected decoder word size");

/// MP3 frame and synthesis state retained across audio passes.
/// Direct libmad calls let the decoder wait for buffered data when the stream stalls.
struct Decoder {
    mad_frame frame;
    mad_synth synth;
    mad_stream stream;
    unsigned block, blocks, sample;
    SampleClock clock;
    unsigned sourceRate;
    uint32_t lastBlockUs;
    bool dmaWasLow;

    // Compare adjacent left samples from each synthesis block without altering playback.
    // The rolling report covers 1024 blocks (about 680 ms at 48 kHz).
    void compareByteOrder(int16_t first, int16_t second) {
        static uint32_t count, delta, swapped;
        delta += std::abs(int(second) - int(first));
        const int16_t a = int16_t(__builtin_bswap16(uint16_t(first)));
        const int16_t b = int16_t(__builtin_bswap16(uint16_t(second)));
        swapped += std::abs(int(b) - int(a));
        if (++count == 1024) {
            measurements.delta = delta / count;
            measurements.swappedDelta = swapped / count;
            count = delta = swapped = 0;
        }
    }

    // Sample the queue in the main loop, never from an interrupt. Count one
    // low-water event per transition and exclude startup and MP3 refills.
    void checkOutput(bool afterDecode = false) {
        const bool low = i2s_is_empty();
        if (lastBlockUs && low && !dmaWasLow) {
            ++measurements.dmaLow;
            if (afterDecode) {
                ++measurements.dmaAfterDecode;
            }
        }
        dmaWasLow = low;
    }

    /// Reinitialize libmad and attach the workspace before opening a stream.
    void reset() {
        // The extra IRAM is accessed only through aligned 32-bit words.
        auto *work = new (MMU_SEC_HEAP) Workspace;
        frame.sbsample = work->subbands;
        frame.overlap = work->overlap;
        frame.xr_raw = work->spectral;
        synth.left = &work->left;
        synth.right = &work->right;
#ifdef ARDUINO
        // Export the configured workspace size to the ELF post-link check.
        asm volatile(".global radio_iram_bytes\n.set radio_iram_bytes, %0" :: "i"(sizeof(Workspace)));
#endif
        mad_stream_init(&stream);
        mad_frame_init(&frame);
        mad_synth_init(&synth);
        sourceRate = 0;
        block = blocks = sample = 0;
        lastBlockUs = 0;
        dmaWasLow = false;
    }

    bool frameDone() const {
        return block == blocks && sample >= synth.pcm.length;
    }

    /// Decode at most one new frame and feed I²S until the DMA queue is full.
    void pump() {
        checkOutput();
        if (frameDone()) {
            auto &input = scratch.input;
            // Keep the normal lookahead for synchronization and unknown
            // formats. During a stall one complete MPEG-1 frame plus
            // libmad's next-header guard is enough (392 bytes at 48 kHz).
            const size_t count = std::min(ring.size(), sizeof(input));
            ring.peek(input, count);
            const unsigned length = count >= 4 ? StreamCounters::frameBytes(input) : 0;
            if (count < sizeof(input) && (!length || count < length + MAD_BUFFER_GUARD)) {
                ++underruns;
                lastBlockUs = 0;
                playback = Playback::Buffering;
                return;
            }
            counters.inspect(input, count);
            size_t skip = 0;
            while (skip + 1 < count &&
                   (input[skip] != 0xff || (input[skip + 1] & 0xe0) != 0xe0)) {
                ++skip;
            }
            if (skip) {
                ++measurements.syncSkips;
                ++audioStats.decodeErrors;
                counters.discarded += skip;
                ring.drop(skip);
                return;
            }
            mad_stream_buffer(&stream, input, count);
            const uint32_t decodeStart = micros();
            bool ok = mad_frame_decode(&frame, &stream) == 0;
            const uint32_t duration = micros() - decodeStart;
            timing.decoding += duration;
            ++timing.calls;
            checkOutput(true);
            measurements.maxDecodeUs = std::max(measurements.maxDecodeUs, duration);
            size_t consumed = stream.next_frame ? stream.next_frame - input : 0;
            if (!consumed || consumed > count) {
                consumed = 1;
            }
            if (consumed + sizeof(counters.expected) <= count) {
                memcpy(counters.expected, input + consumed, sizeof(counters.expected));
                counters.compareNext = true;
            }
            ring.drop(consumed);
            if (!ok) {
                counters.discarded += consumed;
                measurements.lastMadError = stream.error;
                ++audioStats.decodeErrors;
                return;
            }
            counters.consumed += consumed;
            // Check the next sync word at libmad's predicted boundary before resync.
            if (consumed + 1 < count &&
                (input[consumed] != 0xff || (input[consumed + 1] & 0xe0) != 0xe0)) {
                ++counters.badBoundaries;
                counters.lastBadOffset = counters.consumed + counters.discarded;
            }
            progress.frame(millis());
            backoff.reset();
            ++measurements.frames;
            measurements.rate = frame.header.samplerate;
            if (sourceRate != measurements.rate) {
                sourceRate = measurements.rate;
                output.SetRate(sourceRate);
                clock.begin(sourceRate, i2s_get_real_rate());
            }
            blocks = MAD_NSBSAMPLES(&frame.header);
            block = 0;
        }
        for (;;) {
            if (sample >= synth.pcm.length) {
                if (block == blocks) {
                    return;
                }
                if (subbandFilter.active) {
                    for (int ch = 0; ch < MAD_NCHANNELS(&frame.header); ++ch)
                        subbandFilter.apply(frame.sbsample[ch][block / 18].sb[block % 18]);
                }
                mad_synth_frame_onens(&synth, &frame, block++);
                sample = 0;
            }
            uint32_t *dest;
            const unsigned room = radioDmaWriteSpan(&dest);
            if (!room) return;
            const auto &pcm = synth.pcm;
            if (sample == 0) {
                const uint32_t nowUs = micros();
                if (lastBlockUs) {
                    measurements.maxBlockGapUs = std::max(measurements.maxBlockGapUs,
                                                          nowUs - lastBlockUs);
                }
                lastBlockUs = nowUs;
                compareByteOrder(pcm.samples[0][0], pcm.samples[0][1]);
            }
            const int level = muted && playback != Playback::TestMp3 ? 0 : gain;
            const unsigned written = clock.render(dest, room, pcm.samples[0],
                pcm.samples[pcm.channels == 1 ? 0 : 1], pcm.length, sample, level);
            radioDmaCommit(written);
            measurements.pairs += written;
        }
    }
};
Decoder decoder;

void releaseSocket() {
    transport.stop();
    stage = Stage::Resolve;
}

/// Stop I²S and clear the connection, metadata and buffered stream data.
void stopAudio() {
    if (playback == Playback::TestMp3) {
        testFrames = measurements.frames - localFrames;
        testErrors = audioStats.decodeErrors - localErrors;
        testEmpty = radioDmaEmpty - localEmpty;
        testBytes = radioDmaWords * 64;
    }
    if (outputOn) {
        output.stop();
    }
    outputOn = false;
    releaseSocket();
    title[0] = 0;
    ring.clear();
    new (&scratch.headers) Headers{};
    redirects = 0;
}

/// Stop playback and back off before reconnecting.
void retry(Playback reason = Playback::Retry, const __FlashStringHelper *error = nullptr) {
    finishTrial(Outcome::Failed);
    ++audioStats.retries;
    audioStats.lastError = error ? error : reason == Playback::Memory ? F("memory") : F("stream");
    stopAudio();
    playback = reason;
    retryAt = millis() + backoff.next();
}

/// Prepare the decoder and reset the ring over its static storage.
bool prepareDecoder(bool smallRing) {
    if (MMU_SEC_HEAP_SIZE < sizeof(Workspace)) {
        return false;
    }
    // The local test uses only the first 3 KiB.
    ring.begin(ringStorage, smallRing ? 3072 : sizeof(ringStorage));
    if (trial.mode != StreamTest::Network) decoder.reset();
    return true;
}

void tcpFailure(err_t status) {
    if (status == ERR_MEM) return retry(Playback::Memory, F("tcp_mem"));
    return retry(Playback::Retry, F("tcp"));
}

// TODO(HTTPS): add a bounded TLS transport with hostname and certificate
// verification before accepting HTTPS stations or redirects. Never downgrade.
void httpsUnavailable() {
    finishTrial(Outcome::Failed);
    stopAudio();
    playback = Playback::SecureError;
    audioStats.lastError = F("https_todo");
#ifdef ARDUINO
    Serial.println(F("HTTPS disabled (TODO)"));
#endif
}

// lwIP may finish an old lookup after a station change or timeout. The
// callback argument is an opaque request number, never a pointer to storage.
void dnsFound(const char *, const ip_addr_t *result, void *request) {
    if (stage != Stage::Resolving || reinterpret_cast<uintptr_t>(request) != dnsRequest) return;
    audioStats.dnsMs = millis() - activity;
    if (!result || audioStats.dnsMs >= DnsTimeoutMs) {
        stage = Stage::DnsFailed;
        return;
    }
    address = *result;
    stage = Stage::Open;
}

void connectSource() {
    if (stage == Stage::Resolving) {
        const uint32_t elapsed = millis() - activity;
        if (elapsed < DnsTimeoutMs) return;
        audioStats.dnsMs = elapsed;
        stage = Stage::DnsFailed;
    }
    if (stage == Stage::DnsFailed) return retry(Playback::Retry, F("dns"));
    auto &headers = scratch.headers;
    auto &target = headers.target;
    if (!target[0]) strcpy(target, station.url);
    if (!strncasecmp(target, "https://", 8)) return httpsUnavailable();
    if (strncasecmp(target, "http://", 7)) return retry();
    const char *server = target + 7;
    const char *path = strchr(server, '/');
    const size_t length = path ? size_t(path - server) : strlen(server);
    // The redirect buffer is unused until the response arrives.
    char *host = headers.location;
    memcpy(host, server, length);
    host[length] = 0;
    long port = 80;
    if (char *colon = strchr(host, ':')) {
        *colon = 0;
        char *end;
        port = strtol(colon + 1, &end, 10);
        if (*end) {
            return retry();
        }
    }
    if (!*host || port < 1 || port > 65535 || strchr(host, '@')) {
        return retry();
    }
    if (stage == Stage::Resolve) {
        activity = millis();
        stage = Stage::Resolving;
        const err_t status = dns_gethostbyname(host, &address, dnsFound,
                                              reinterpret_cast<void *>(++dnsRequest));
        if (status == ERR_INPROGRESS) return;
        audioStats.dnsMs = millis() - activity;
        if (status != ERR_OK) return retry(Playback::Retry, F("dns"));
        // Literal IPv4 addresses and cached replies complete immediately.
        stage = Stage::Open;
        return;
    }
    if (stage == Stage::Open) {
        if (!prepareDecoder(false)) return retry(Playback::Memory);
        stage = Stage::Handshake;
        const err_t status = transport.open(&address, uint16_t(port));
        if (status != ERR_OK) return tcpFailure(status);
    }
    audioStats.connectMs = transport.connectMs();
    if (transport.error() != ERR_OK) return tcpFailure(transport.error());
    if (!transport.ready()) {
#ifdef RADIO_TEST_REVERSE
        if (audioStats.connectMs >= 60000) return retry(Playback::Retry, F("test_timeout"));
#else
        if (audioStats.connectMs >= 2500) return retry(Playback::Retry, F("tcp_timeout"));
#endif
        return;
    }
    memcpy(host, server, length); // Restore the optional port for the Host header.
    const int n = snprintf_P(headers.line, sizeof(headers.line),
        PSTR("GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: InternetRadio/1\r\n%sConnection: close\r\n\r\n"),
        path ? path : "/", host, showTitles ? "Icy-MetaData: 1\r\n" : "");
    if (n <= 0 || size_t(n) >= sizeof(headers.line)) return retry(Playback::Retry, F("request"));
    const err_t status = transport.sendRequest(headers.line, uint16_t(n));
    if (status != ERR_OK) return tcpFailure(status);
    stage = Stage::Response;
    headers.clear();
    headerBytes = 0;
    activity = millis();
    progress.begin(activity);
}

/// Follow a supported redirect or move a successful response into buffering.
void finishHeaders() {
    auto &headers = scratch.headers;
    auto &target = headers.target;
    if (headers.code >= 300 && headers.code < 400 && headers.location[0] && redirects++ < 4) {
        const char *next = headers.location;
        if (*next == '/') {
            char *path = strchr(strstr(target, "://") + 3, '/');
            size_t prefix = path ? size_t(path - target) : strlen(target);
            if (prefix + strlen(next) > MaxUrl) {
                return retry();
            }
            strcpy(target + prefix, next);
        } else {
            strcpy(target, next);
        }
        releaseSocket();
        return;
    }
    if (headers.code != 200) {
        return retry();
    }
    counters = {};
    counters.interval = headers.interval;
    counters.minimum = ring.capacity();
    counters.windowStart = millis();
    if (trial.mode != StreamTest::Off) {
        trial.start = millis();
        trial.frames = measurements.frames;
        trial.errors = audioStats.decodeErrors;
        trial.empty = radioDmaEmpty;
        trial.refills = underruns;
        trial.result().state = Outcome::Running;
        trial.result().heap = trial.result().largest = UINT32_MAX;
        sampleTrial();
    }
    scratch.input[0] = 0;
    progress.begin(millis());
    playback = Playback::Buffering;
}

/// Read a bounded batch of bytes and route them to the header or body parser.
void receiveStream() {
    if ((trial.mode != StreamTest::Network || playback == Playback::Connecting) &&
        progress.expired(millis(), playback == Playback::Connecting)) {
        return retry(Playback::Retry,
                     playback == Playback::Connecting ? F("headers") : F("frames"));
    }
    size_t space = ring.capacity() - ring.size();
    if (!space) {
        return;
    }
    const uint32_t start = micros();
    int available = transport.available();
    if (available <= 0) {
        measurements.tcpMaxUs = std::max(measurements.tcpMaxUs, uint32_t(micros() - start));
        if (playback != Playback::Connecting) {
            const uint32_t now = millis();
            counters.update(now, 0, 0);
            transport.refreshWindow(now - activity);
        }
        if (transport.finished() || millis() - activity > 9000) {
            retry(Playback::Retry, F("offline"));
        }
        return;
    }
    auto &headers = scratch.headers;
    uint8_t data[384];
    const bool headersPending = playback == Playback::Connecting;
    const size_t limit = std::min(space, size_t(available));
    const size_t direct = headersPending ? 0 : body.directBytes(std::min(limit, size_t(1460)));
    size_t count = direct ? direct : std::min(limit, sizeof(data));
    if (!direct && !headersPending) count = body.parserBytes(count);
    uint8_t *dest = direct ? ring.writeSpan(count) : data;
    int n = transport.read(dest, uint16_t(count));
    measurements.tcpMaxUs = std::max(measurements.tcpMaxUs, uint32_t(micros() - start));
    if (n <= 0) {
        return;
    }
    activity = millis();
    if (direct) {
        ring.commit(n);
        body.commitAudio(n);
        counters.update(activity, n, n);
        return;
    }
    size_t bodyStart = playback == Playback::Connecting ? size_t(n) : 0;
    const size_t before = ring.size();
    for (int i = 0; i < n; ++i) {
        uint8_t b = data[i];
        if (playback == Playback::Connecting) {
            if (++headerBytes > 16384) {
                return retry(Playback::Retry, F("headers"));
            }
            if (b == '\n') {
                if (headers.pos) {
                    headers.parse();
                } else {
                    body.begin(headers.chunked, headers.interval);
                    finishHeaders();
                    if (stage != Stage::Response) {
                        return;
                    }
                    bodyStart = i + 1;
                }
            } else if (b != '\r' && headers.pos < sizeof(headers.line) - 1) {
                headers.line[headers.pos++] = b;
            }
        } else if (!body.feed(b, ring, title)) {
            return retry();
        }
    }
    if (playback != Playback::Connecting) {
        counters.update(activity, n - bodyStart, ring.size() - before);
    }
}
// A 96-sample period at 48 kHz gives 500 Hz. Store the positive half at -20 dBFS.
int16_t sineSample(unsigned phase) {
    static const int16_t halfWave[48] PROGMEM = {
        0,    214,  428,  639,  848,  1053, 1254, 1449, 1638, 1820, 1995, 2160,
        2317, 2464, 2600, 2724, 2838, 2939, 3027, 3103, 3165, 3214, 3249, 3270,
        3277, 3270, 3249, 3214, 3165, 3103, 3027, 2939, 2838, 2724, 2600, 2464,
        2317, 2160, 1995, 1820, 1638, 1449, 1254, 1053, 848,  639,  428,  214
    };
    const int16_t value = pgm_read_word(&halfWave[phase % 48]);
    return phase < 48 ? value : -value;
}

uint32_t channelSample;

/// Count accepted stereo pairs so a full DMA queue cannot skip part of a tone.
void playChannelTest() {
    constexpr unsigned slot = 38400;     // 800 ms including silence
    constexpr unsigned lead = 9600;      // 200 ms to show the channel before playback
    constexpr unsigned duration = 28800; // 600 ms, ending at a zero crossing
    const unsigned channel = playback == Playback::TestLeft ? 0 : 1;
    for (unsigned i = 0; i < 128; ++i) {
        int16_t pair[2] = {};
        if (channelSample >= lead) {
            const unsigned position = channelSample - lead;
            const unsigned tone = position / slot;
            const unsigned sample = position % slot;
            if (sample < duration) {
                // Advance by 1, 2 or 4 table entries for 500, 1000 and 2000 Hz.
                pair[channel] = SampleClock::scale(sineSample((sample << tone) % 96), gain);
            }
        }
        if (!output.ConsumeSample(pair)) {
            return;
        }
        if (++channelSample == lead + 3 * slot) {
            return audioSelect();
        }
    }
}
} // namespace

#ifdef ARDUINO
void reportPlayback() {
    static uint32_t last;
    if (millis() - last >= 2500 && Serial.availableForWrite() >= 112) {
        last = millis();
        static bool network;
        network = !network;
        if (network) {
            radioReport(PSTR("ms=%u bytes=%u wait_ms=%u bad=%u changed=%u ring=%u fifo=%u rssi=%d dec_us=%u pump=%u\n"),
                            last, counters.audio, counters.maxWait, counters.broken,
                            counters.ringChanges, unsigned(ring.size()), unsigned(transport.available()), int(WiFi.RSSI()),
                            timing.average, timing.pumpPct);
            return;
        }
        radioReport(PSTR("ms=%u hz=%u f=%u pcm=%u err=%u mad=%x skip=%u retry=%u refill=%u dma=%u wifi=%u\n"),
                        last, measurements.rate, measurements.frames, measurements.pairs,
                        audioStats.decodeErrors, measurements.lastMadError, measurements.syncSkips,
                        audioStats.retries, underruns, unsigned(radioDmaEmpty), wifiDrops);
    }
}
#endif

int describeStream(char *dest, size_t capacity, unsigned part) {
    const auto &s = counters;
    char last[12] = {};
    strncpy_P(last, reinterpret_cast<PGM_P>(audioStats.lastError ? audioStats.lastError : F("none")),
              sizeof(last) - 1);
    if (!part) return snprintf_P(dest, capacity,
        PSTR("sleep_off=%u rssi_dbm=%d socket_Bps=%u mp3_Bps=%u max_wait_ms=%u\n"
             "socket_bytes=%u mp3_bytes=%u icy_interval=%u icy_blocks=%u icy_bytes=%u\n"
             "ring=%u capacity=%u min_ring=%u decoded_bytes=%u discarded_bytes=%u\n"
             "bad_boundaries=%u last_bad_offset=%u\n"
             "pre_checked=%u pre_bad=%u pre_last=%u ring_changes=%u\n"),
        unsigned(WiFi.getSleepMode() == WIFI_NONE_SLEEP), int(WiFi.RSSI()),
        s.socketRate, s.audioRate, s.maxWait, s.received, s.audio, s.interval,
        body.metadataBlocks, body.metadataBytes, unsigned(ring.size()), unsigned(ring.capacity()),
        s.minimum, s.consumed, s.discarded, s.badBoundaries, s.lastBadOffset,
        s.checked, s.broken, s.lastBroken, s.ringChanges);
    return snprintf_P(dest, capacity,
        PSTR("wifi_max_us=%u tcp_max_us=%u display_max_us=%u web_max_us=%u wifi_drops=%u last_error=%s\n"
             "dma_bytes=%u dma_empty=%u heap=%u avg_decode_us=%u decode_pct=%u pump_pct=%u loop_pct=%u\n"
             "local_mp3=%u test_frames=%u test_errors=%u test_empty=%u test_dma_bytes=%u\n"),
        measurements.wifiMaxUs, measurements.tcpMaxUs, measurements.displayMaxUs,
        measurements.webMaxUs, wifiDrops, last,
        outputOn ? radioDmaWords * 64 : 0, unsigned(radioDmaEmpty), unsigned(ESP.getFreeHeap()),
        timing.average, timing.decodePct, timing.pumpPct, measurements.loopPct,
        unsigned(playback == Playback::TestMp3),
        testFrames, testErrors, testEmpty, testBytes);
}

StreamTest activeStreamTest() { return trial.mode; }

void recordLoopTime(uint32_t duration) {
    if (trial.running()) trial.result().loopUs += duration;
}

bool startStreamTest(StreamTest mode) {
    if (mode == StreamTest::Off || mode > StreamTest::Yield || !stationNumber ||
        !networkReady() || channelTestActive() || trial.mode != StreamTest::Off) return false;
    audioSelect();
    trial = {};
    trial.mode = mode;
    trial.start = millis();
    Result &r = trial.result();
    r = {};
    r.stationId = stationNumber;
    r.state = Outcome::Connecting;
    return true;
}

int describeTest(char *dest, size_t capacity, unsigned index) {
    if (index >= 4) return -1;
    const Result &r = results[index];
    if (r.state == Outcome::Unused) return 0;
    const uint32_t scale = r.elapsed ? r.elapsed * 10 : 1;
    const unsigned loop = r.loopUs > r.yieldUs ? (r.loopUs - r.yieldUs) / scale : 0;
    return snprintf_P(dest, capacity,
        PSTR("mode=%u state=%u station=%u ms=%u bytes=%u steady_Bps=%u wait_ms=%u "
             "heap_min=%u block_min=%u dma=%u frames=%u errors=%u refills=%u empty=%u "
             "checked=%u bad=%u loop_pct=%u pump_pct=%u yield_ms=%u rssi_min=%d\n"),
        index + 1, unsigned(r.state), r.stationId, r.elapsed, r.bytes, r.steadyRate, r.wait,
        r.heap, r.largest, r.dma, r.frames, r.errors, r.refills, r.empty, r.checked, r.broken,
        std::min(100U, loop), std::min(100U, unsigned(r.pumpUs / scale)), r.yieldUs / 1000, int(r.weakest));
}

void audioSelect() {
    finishTrial(Outcome::Cancelled);
    stopAudio();
    playback = Playback::Idle;
    selectedAt = millis();
    backoff.reset();
}

static bool beginTestOutput() {
    beginOutput();
    if (outputOn) {
        output.SetRate(48000);
    }
    return outputOn;
}

bool startChannelTest(Playback channel) {
    if (channel == Playback::TestMp3) {
        audioSelect();
        scratch.input[0] = 0;
        // Eight independent frames fit in the smaller compressed buffer.
        if (!prepareDecoder(true) || !beginTestOutput()) {
            return false;
        }
        counters = {};
        body.begin(false, 0);
        counters.minimum = ring.capacity();
        localStart = millis();
        localFrames = measurements.frames;
        localErrors = audioStats.decodeErrors;
        localEmpty = radioDmaEmpty;
        playback = channel;
        return true;
    }
    if (channel != Playback::TestLeft && channel != Playback::TestRight) {
        return false;
    }
    audioSelect();
    if (!beginTestOutput()) {
        return false;
    }
    channelSample = 0;
    playback = channel;
    return true;
}

static void pumpAudio() {
    // Capture both ends of each drain, excluding initial fill and explicit clears.
    recordRing(ring.size(), ring.capacity());
    const uint32_t start = micros();
    const bool pending = !decoder.frameDone();
    decoder.pump();
    // If the previous PCM tail fitted, decode the next frame before yielding.
    // Bound each pass to one decode so Wi-Fi and controls stay responsive.
    if (pending && decoder.frameDone() && ring.size() >= sizeof(scratch.input)) {
        decoder.pump();
    }
    timing.record(start);
    recordRing(ring.size(), ring.capacity());
    if (trial.running()) {
        trial.result().pumpUs += micros() - start;
        if (trial.mode == StreamTest::Yield) {
            const uint32_t before = micros();
            yield();
            trial.result().yieldUs += micros() - before;
        }
    }
    counters.minimum = std::min(counters.minimum, uint32_t(ring.size()));
#if RADIO_SCHEDULER_TEST
    lowWater = std::min(lowWater, ring.size());
#endif
}

void audioLoop() {
    if (playback == Playback::TestMp3) {
        if (millis() - localStart >= 8000) {
            return audioSelect();
        }
        while (ring.capacity() - ring.size() >= sizeof(testMp3)) {
            uint8_t bytes[sizeof(testMp3)];
            memcpy_P(bytes, testMp3, sizeof(bytes));
            for (auto byte : bytes) {
                ring.put(byte);
            }
            counters.audio += sizeof(bytes);
        }
        return pumpAudio();
    }
    if (channelTestActive()) {
        return playChannelTest();
    }
    if (trial.mode != StreamTest::Off) {
        const uint32_t elapsed = millis() - trial.start;
        if (!stationNumber || !networkReady()) {
            finishTrial(Outcome::Failed);
            return audioSelect();
        }
        if (elapsed >= 30000) {
            finishTrial(trial.running() ? Outcome::Complete : Outcome::Failed);
            return audioSelect();
        }
        if (trial.running() && millis() - trial.sampled >= 250) sampleTrial();
    }
    if (!stationNumber || !networkReady()) {
        if (playback != Playback::Idle) {
            audioSelect();
        }
        return;
    }
    if (playback == Playback::Idle) {
        if (millis() - selectedAt < 300) {
            return;
        }
        playback = Playback::Connecting;
    }
    if (playback == Playback::SecureError) return;
    if (stage != Stage::Response) {
        if (playback != Playback::Connecting && int32_t(millis() - retryAt) < 0) {
            return;
        }
        playback = Playback::Connecting;
        connectSource();
        return;
    }
    if (transport.error() != ERR_OK) return tcpFailure(transport.error());
    if (playback == Playback::Playing && ring.size() >= sizeof(scratch.input)) {
        pumpAudio();
        return receiveStream();
    }
    receiveStream();
    if (trial.mode == StreamTest::Network && trial.running()) {
        // Use the idle decoder's input array only as scratch. Check MPEG-1
        // Layer III headers, then drain the payload without decoding or DMA.
        if (ring.size() >= sizeof(scratch.input)) {
            auto &data = scratch.input;
            ring.peek(data, sizeof(data));
            size_t pos = 0;
            while (pos + 4 <= sizeof(data)) {
                unsigned length = counters.inspect(data + pos, sizeof(data) - pos);
                if (pos + length + 4 > sizeof(data)) break;
                pos += length ? length : 1;
            }
            ring.drop(pos);
        }
        return;
    }
    // Include two additional full segments in the prefill. The FIFO
    // remains drainable as soon as the decoder consumes its first frame.
    if (playback == Playback::Buffering && ring.size() == ring.capacity() &&
        (transport.available() >= TCP_WND - TCP_MSS || transport.finished() ||
         millis() - activity >= 500)) {
        if (!outputOn && !beginOutput()) {
            return retry(Playback::Memory);
        }
        playback = Playback::Playing;
    }
    if (playback == Playback::Playing) {
        pumpAudio();
    }
}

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
#include <WiFiClientSecureBearSSL.h>
#include <AudioOutputI2S.h>
#include <mmu_iram.h>
extern "C" {
#include "radio_frame.h"
}
#include <libmad/config.h>
#include <libmad/mad.h>
#include <time.h>
#include "audio.h"
#include "stations.h"
#include "network.h"
#include "stream.h"
#include "root.h"

Playback playback = Playback::Idle;
bool muted;
char title[161];
uint32_t underruns;
size_t lowWater = 8192;

namespace {
Mp3Ring ring;
StreamBody body;
AudioOutputI2S output;
std::unique_ptr<WiFiClient> socketClient;
std::unique_ptr<BearSSL::X509List> roots;
uint32_t activity, retryAt, lastFrame;
bool outputOn;
String target;
uint8_t redirects;

/// Aligned libmad scratch arrays placed in the extra IRAM.
struct Workspace {
    mad_fixed_t subbands[2][36][32];
    mad_fixed_t overlap[2][32][18];
    mad_fixed_t spectral[576 * 2];
};
static_assert(sizeof(Workspace) == 18432, "Unexpected decoder word size");

/// MP3 frame and synthesis state retained across audio passes.
/// Direct libmad calls let the decoder wait for buffered data when the stream stalls.
struct Decoder {
    mad_frame frame;
    mad_synth synth;
    mad_stream stream;
    uint8_t input[1536];
    unsigned block, blocks, sample;

    /// Reinitialize libmad and attach the workspace before opening a stream.
    void reset() {
        // The extra IRAM is accessed only through aligned 32-bit words.
        auto *work = new (MMU_SEC_HEAP) Workspace;
        frame.sbsample = work->subbands;
        frame.overlap = work->overlap;
        frame.xr_raw = work->spectral;
        mad_stream_init(&stream);
        mad_frame_init(&frame);
        mad_synth_init(&synth);
        block = blocks = sample = 0;
    }

    /// Decode at most one new frame and feed I²S until the DMA queue is full.
    void pump() {
        if (block == blocks && sample >= synth.pcm.length) {
            if (ring.size() < sizeof(input)) {
                ++underruns;
                playback = Playback::Buffering;
                return;
            }
            ring.peek(input, sizeof(input));
            size_t skip = 0;
            while (skip + 1 < sizeof(input) &&
                   (input[skip] != 0xff || (input[skip + 1] & 0xe0) != 0xe0)) {
                ++skip;
            }
            if (skip) {
                ring.drop(skip);
                return;
            }
            mad_stream_buffer(&stream, input, sizeof(input));
            bool ok = mad_frame_decode(&frame, &stream) == 0;
            size_t consumed = stream.next_frame ? stream.next_frame - input : 0;
            ring.drop(consumed && consumed <= sizeof(input) ? consumed : 1);
            if (!ok) {
                return;
            }
            lastFrame = millis();
            output.SetRate(frame.header.samplerate);
            blocks = MAD_NSBSAMPLES(&frame.header);
            block = 0;
        }
        for (;;) {
            if (sample >= synth.pcm.length) {
                if (block == blocks) {
                    return;
                }
                mad_synth_frame_onens(&synth, &frame, block++);
                sample = 0;
            }
            auto &pcm = synth.pcm;
            int16_t pair[2] = {0, 0};
            if (!muted) {
                pair[0] = pcm.samples[0][sample];
                pair[1] = pcm.samples[pcm.channels == 1 ? 0 : 1][sample];
            }
            if (!output.ConsumeSample(pair)) {
                return;
            }
            ++sample;
        }
    }
};
Decoder *decoder;
uint8_t *buffer;

/// Release the connection before destroying its TLS trust anchors.
void releaseSocket() {
    socketClient.reset();
    roots.reset();
}

/// Stop I²S and clear the connection, metadata and buffered stream data.
void stopAudio() {
    if (outputOn) {
        output.stop();
    }
    outputOn = false;
    releaseSocket();
    title[0] = 0;
    ring.clear();
    target.clear();
    redirects = 0;
}

/// Tear down the failed stream and wait five seconds before reconnecting.
void retry(Playback reason = Playback::Retry) {
    stopAudio();
    playback = reason;
    retryAt = millis() + 5000;
}

/// Prepare the decoder and reuse or resize the ring buffer for HTTP or HTTPS.
bool allocate(bool secure) {
    if (MMU_SEC_HEAP_SIZE < sizeof(Workspace)) {
        return false;
    }
    if (!decoder) {
        decoder = new (std::nothrow) Decoder;
    }
    const size_t capacity = secure ? 3072 : 8192;
    if (buffer && ring.capacity() != capacity) {
        free(buffer);
        buffer = nullptr;
    }
    if (!buffer) {
        buffer = static_cast<uint8_t *>(malloc(capacity));
    }
    if (!buffer || !decoder) {
        return false;
    }
    ring.begin(buffer, capacity);
    decoder->reset();
    return true;
}

/// Incremental parser for the response status and the headers needed for playback.
struct Headers {
    int code;
    uint32_t interval;
    bool chunked;
    String location;
    size_t pos;
    char line[MaxUrl + 24];

    /// Reset the parser for a new response.
    void clear() {
        pos = code = interval = 0;
        chunked = false;
        location.clear();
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
            location = line + 9;
            location.trim();
        }
    }
} headers;

/// Open the stream or redirect target and send a GET request for audio and ICY metadata.
void connectSource() {
    if (!target.length()) {
        target = station.url;
    }
    bool secure = target.startsWith(F("https://"));
    if (!secure && !target.startsWith(F("http://"))) {
        return retry();
    }
    int start = secure ? 8 : 7;
    int slash = target.indexOf('/', start);
    String server = target.substring(start, slash < 0 ? target.length() : slash);
    int colon = server.indexOf(':');
    int port = colon < 0 ? (secure ? 443 : 80) : server.substring(colon + 1).toInt();
    String host = colon < 0 ? server : server.substring(0, colon);
    if (!host.length() || port < 1 || port > 65535 || host.indexOf('@') >= 0) {
        return retry();
    }
    if (!allocate(secure)) {
        return retry(Playback::Memory);
    }
    if (secure) {
        if (time(nullptr) < 1700000000) {
            return retry(Playback::SecureError);
        }
        if (ESP.getFreeHeap() < 17500 || ESP.getMaxFreeBlockSize() < 7500) {
            return retry(Playback::Memory);
        }
        roots.reset(new (std::nothrow) BearSSL::X509List(rootX1));
        if (!roots || !roots->getCount()) {
            return retry(Playback::SecureError);
        }
        auto tls = new (std::nothrow) BearSSL::WiFiClientSecure;
        if (!tls) {
            return retry(Playback::Memory);
        }
        socketClient.reset(tls);
        tls->setTrustAnchors(roots.get());
        tls->setBufferSizes(2048, 512);
    } else {
        socketClient.reset(new (std::nothrow) WiFiClient);
    }
    if (!socketClient) {
        return retry(Playback::Memory);
    }
    socketClient->setTimeout(2500);
    if (!socketClient->connect(host.c_str(), port)) {
        return retry(secure ? Playback::SecureError : Playback::Retry);
    }
    socketClient->print(F("GET "));
    socketClient->print(slash < 0 ? "/" : target.c_str() + slash);
    socketClient->print(F(" HTTP/1.0\r\nHost: "));
    socketClient->print(server);
    socketClient->print(
        F("\r\nUser-Agent: InternetRadio/1\r\nIcy-MetaData: 1\r\nConnection: close\r\n\r\n"));
    headers.clear();
    activity = millis();
}

/// Follow a supported redirect or move a successful response into buffering.
void finishHeaders() {
    if (headers.code >= 300 && headers.code < 400 && headers.location.length() && redirects++ < 4) {
        String &next = headers.location;
        if (next.startsWith("/")) {
            int path = target.indexOf('/', target.indexOf("://") + 3);
            if (path >= 0) {
                target.remove(path);
            }
            next = target + next;
        }
        if (next.length() > MaxUrl ||
            (target.startsWith(F("https://")) && !next.startsWith(F("https://")))) {
            return retry();
        }
        target = next;
        releaseSocket();
        return;
    }
    if (headers.code != 200) {
        return retry();
    }
    headers.clear(); // The body parser is configured before the headers are released.
    target.clear();
    playback = Playback::Buffering;
}

/// Read a bounded batch of bytes and route them to the header or body parser.
void receiveStream() {
    size_t space = ring.capacity() - ring.size();
    if (!space) {
        return;
    }
    int available = socketClient->available();
    if (available <= 0) {
        if (!socketClient->connected() || millis() - activity > 9000) {
            retry();
        }
        return;
    }
    uint8_t data[384];
    int n = socketClient->read(data, std::min(space, std::min(sizeof(data), size_t(available))));
    if (n <= 0) {
        return;
    }
    activity = millis();
    for (int i = 0; i < n; ++i) {
        uint8_t b = data[i];
        if (playback == Playback::Connecting) {
            if (b == '\n') {
                if (headers.pos) {
                    headers.parse();
                } else {
                    body.begin(headers.chunked, headers.interval);
                    finishHeaders();
                    if (!socketClient) {
                        return;
                    }
                }
            } else if (b != '\r' && headers.pos < sizeof(headers.line) - 1) {
                headers.line[headers.pos++] = b;
            }
        } else if (!body.feed(b, ring, title)) {
            return retry();
        }
    }
}
} // namespace

void audioSelect() {
    stopAudio();
    playback = Playback::Idle;
}

void audioLoop() {
    if (!stationNumber || !networkReady()) {
        if (playback != Playback::Idle) {
            audioSelect();
        }
        return;
    }
    if (playback == Playback::Idle) {
        playback = Playback::Connecting;
    }
    if (!socketClient) {
        if (playback != Playback::Connecting && int32_t(millis() - retryAt) < 0) {
            return;
        }
        playback = Playback::Connecting;
        connectSource();
        return;
    }
    receiveStream();
    if (playback == Playback::Buffering && ring.size() == ring.capacity()) {
        if (!outputOn) {
            if (ESP.getFreeHeap() < 4700 || !output.begin()) {
                return retry(Playback::Memory);
            }
            outputOn = true;
        }
        playback = Playback::Playing;
        lastFrame = millis();
    }
    if (playback == Playback::Playing) {
        if (millis() - lastFrame > 5000) {
            return retry();
        }
        decoder->pump();
        lowWater = std::min(lowWater, ring.size());
    }
}

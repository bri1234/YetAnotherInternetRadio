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
#include "audio.h"
#include "stations.h"
#include "webserver.h"
#include "page.h"

namespace {
// One short read or write per pass, including for slow clients.
WiFiServer server(80);
WiFiClient client;
/// Request and response stages for the single active client.
enum class Stage {
    Request,
    Headers,
    Body,
    Verify,
    Reply,
    Sending
};
/// Supported web interface endpoints.
enum class Route {
    None,
    Page,
    Diagnostics,
    Results,
    RunTest,
    Stations,
    Save,
    TestLeft,
    TestRight,
    TestMp3,
    TestStatus,
    German,
    English
};
Route route;
StreamTest requestedTest;
Stage stage;
File file;
uint32_t activity, started;
size_t headerBytes, uploadSize;
uint32_t expectedHash, actualHash;

void hashBytes(uint32_t &hash, const uint8_t *bytes, size_t count) {
    while (count--) {
        hash = (hash ^ *bytes++) * 16777619U;
    }
}
char line[1408]; // Also holds a diagnostic snapshot between partial writes.
size_t used, remaining = SIZE_MAX, offset;
ListIndex incoming;
int response;
bool authorized, active;

/// Close the client and any open file and reset the request parser.
void reset() {
    file.close();
    client.stop(1);
    client = WiFiClient();
    stage = Stage::Request;
    route = Route::None;
    authorized = false;
    used = offset = incoming.count = 0;
    remaining = SIZE_MAX;
}

/// Set the HTTP status and schedule the response headers.
void reply(int code) {
    response = code;
    stage = Stage::Reply;
}

/// Parse a request or header line and dispatch the request after the blank line.
void parseLine() {
    if (stage == Stage::Request) {
        if (!strncmp(line, "GET / HTTP/", 11)) {
            route = Route::Page;
        } else if (!strncmp(line, "GET /diagnose HTTP/", 19)) {
            route = Route::Diagnostics;
        } else if (!strncmp(line, "GET /stream-tests HTTP/", 23)) {
            route = Route::Results;
        } else if (!strncmp(line, "POST /stream-test/", 18) && line[18] >= '1' &&
                   line[18] <= '4' && !strncmp(line + 19, " HTTP/", 6)) {
            requestedTest = StreamTest(line[18] - '0');
            route = Route::RunTest;
        } else if (!strncmp(line, "GET /stations HTTP/", 19)) {
            route = Route::Stations;
        } else if (!strncmp(line, "POST /stations HTTP/", 20)) {
            route = Route::Save;
        } else if (!strncmp(line, "POST /audio-test/left HTTP/", 27)) {
            route = Route::TestLeft;
        } else if (!strncmp(line, "POST /audio-test/right HTTP/", 28)) {
            route = Route::TestRight;
        } else if (!strncmp(line, "POST /audio-test/mp3 HTTP/", 26)) {
            route = Route::TestMp3;
        } else if (!strncmp(line, "GET /audio-test HTTP/", 21)) {
            route = Route::TestStatus;
        } else if (!strncmp(line, "POST /de HTTP/", 14)) {
            route = Route::German;
        } else if (!strncmp(line, "POST /en HTTP/", 14)) {
            route = Route::English;
        } else {
            return reply(404);
        }
        stage = Stage::Headers;
    } else if (*line) {
        if (!strncasecmp(line, "Content-Length:", 15)) {
            char *end;
            remaining = strtoul(line + 15, &end, 10);
            if (end == line + 15 || *end || remaining > MaxStations * MaxLine) {
                reply(400);
            }
        }
        // A custom header prevents cross-origin form submissions.
        if (!strcasecmp(line, "X-Radio: 1")) {
            authorized = true;
        }
    } else if (route == Route::Page) {
        reply(200);
    } else if (route == Route::Diagnostics) {
        // The request line buffer is available until the response is sent.
        const auto &m = measurements;
        int length = snprintf_P(line, sizeof(line),
            PSTR("uptime_ms=%u rate_hz=%u frames=%u pcm_pairs=%u\n"
                 "mp3_refills=%u retries=%u sync_skips=%u mad_errors=%u last_mad=0x%x\n"
                 "dma_low=%u after_decode=%u max_decode_us=%u max_pcm_gap_us=%u\n"
                 "delta=%u swapped_delta=%u\n"),
            millis(), m.rate, m.frames, m.pairs, underruns, audioStats.retries,
            m.syncSkips, audioStats.decodeErrors - m.syncSkips, m.lastMadError,
            m.dmaLow, m.dmaAfterDecode, m.maxDecodeUs, m.maxBlockGapUs,
            m.delta, m.swappedDelta);
        if (length <= 0 || size_t(length) >= sizeof(line)) {
            return reply(500);
        }
        const size_t room = sizeof(line) - length;
        const int streamLength = describeStream(line + length, room);
        if (streamLength <= 0 || size_t(streamLength) >= room) {
            return reply(500);
        }
        remaining = length + streamLength;
        reply(200);
    } else if (route == Route::Results) {
        const int length = describeTests(line, sizeof(line));
        if (length < 0) return reply(500);
        remaining = length;
        reply(200);
    } else if (route == Route::TestStatus) {
        reply(204);
    } else if (route != Route::Stations && !authorized) {
        reply(403);
    } else if (route == Route::RunTest) {
        reply(startStreamTest(requestedTest) ? 204 : 409);
    } else if (route == Route::TestMp3 || route == Route::TestLeft || route == Route::TestRight) {
        if (channelTestActive() || activeStreamTest() != StreamTest::Off) {
            return reply(409);
        }
        const auto channel = route == Route::TestMp3 ? Playback::TestMp3
                           : route == Route::TestLeft ? Playback::TestLeft : Playback::TestRight;
        reply(startChannelTest(channel) ? 204 : 500);
    } else if (!storageOK) {
        reply(500);
    } else if (route == Route::Stations) {
        if (listState == ListState::Damaged) {
            return reply(204);
        }
        file = LittleFS.open(activeListPath(), "r");
        if (!file && (stationCount || LittleFS.exists(activeListPath()))) {
            return reply(500);
        }
        reply(200);
    } else if (route == Route::Save) {
        if (remaining == SIZE_MAX) {
            return reply(400);
        }
        file = LittleFS.open(UploadPath, "w");
        if (!file) {
            return reply(500);
        }
        uploadSize = remaining;
        expectedHash = actualHash = 2166136261U;
        stage = Stage::Body;
    } else {
        reply(setLanguage(route == Route::English) ? 204 : 500);
    }
}

/// Read a bounded batch of input and validate TSV rows before installing an upload.
void receive() {
    uint8_t bytes[192];
    int available = client.available();
    if (available <= 0) {
        return;
    }
    int count = client.read(bytes, std::min(sizeof(bytes), size_t(available)));
    if (count > 0) {
        activity = millis();
    }
    for (int i = 0; i < count && stage != Stage::Reply; ++i) {
        char c = bytes[i];
        if (stage != Stage::Body && ++headerBytes > 4096) {
            return reply(431);
        }
        if (!c) {
            return reply(400);
        }
        if (stage == Stage::Body) {
            if (!remaining) {
                return reply(400);
            }
            --remaining;
            if (used >= MaxLine) {
                return reply(400);
            }
            if (c == '\n') {
                line[used] = 0;
                if (!incoming.add(file.position(), line)) {
                    return reply(400);
                }
                line[used++] = '\n';
                hashBytes(expectedHash, reinterpret_cast<uint8_t *>(line), used);
                if (file.write(reinterpret_cast<uint8_t *>(line), used) != used) {
                    return reply(500);
                }
                used = 0;
            } else {
                line[used++] = c;
            }
        } else if (c == '\n') {
            line[used] = 0;
            parseLine();
            used = 0;
        } else if (c != '\r') {
            // Long browser headers (e.g. User-Agent) can be skipped.
            if (used < MaxLine) {
                line[used++] = c;
            } else if (stage == Stage::Request) {
                return reply(400);
            }
        }
    }
    if (stage == Stage::Body && !remaining) {
        file.close();
        if (used) {
            return reply(400);
        }
        file = LittleFS.open(UploadPath, "r");
        if (!file || file.size() != uploadSize) {
            return reply(500);
        }
        stage = Stage::Verify;
    }
}

/// Read back one block per scheduler pass before replacing the current list.
void verifyUpload() {
    auto *bytes = reinterpret_cast<uint8_t *>(line);
    size_t n = std::min(uploadSize, MaxLine + 1);
    if (n && file.read(bytes, n) != int(n)) {
        return reply(500);
    }
    hashBytes(actualHash, bytes, n);
    uploadSize -= n;
    if (!uploadSize) {
        file.close();
        reply(actualHash == expectedHash && installStations(incoming) ? 204 : 500);
    }
}

/// Send the response headers or one body segment when the socket has room.
void sendStep() {
    const bool html = route == Route::Page;
    size_t size = 0;
    if (response == 200) {
        if (route == Route::Diagnostics || route == Route::Results) {
            size = remaining;
        } else if (html) {
            size = sizeof(page);
        } else if (file) {
            size = file.size();
        }
    }
    int space = client.availableForWrite();
    if (space <= 0) {
        return;
    }
    if (stage == Stage::Reply) {
        if (space < 256) {
            return;
        }
        const char *extra = "";
        if (route == Route::Stations && listState == ListState::Backup) {
            extra = "X-Radio-Backup: 1\r\n";
        } else if ((route == Route::TestMp3 || route == Route::TestLeft || route == Route::TestRight ||
                    route == Route::TestStatus) && channelTestActive()) {
            extra = playback == Playback::TestMp3 ? "X-Radio-Channel: mp3\r\n"
                  : playback == Playback::TestLeft ? "X-Radio-Channel: left\r\n"
                                                   : "X-Radio-Channel: right\r\n";
        }
        char header[256];
        int n = snprintf_P(header, sizeof(header),
                           PSTR("HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\n"
                                "X-Content-Type-Options: nosniff\r\nContent-Language: %s\r\n"
                                "%sContent-Type: %s\r\nContent-Length: %u\r\n\r\n"),
                           response, response < 300 ? "OK" : "Error", english ? "en" : "de",
                           extra,
                           html ? "text/html; charset=utf-8\r\nContent-Encoding: gzip"
                                : "text/plain; charset=utf-8",
                           unsigned(size));
        if (n <= 0 || size_t(n) >= sizeof(header) || client.write(header, n) != size_t(n)) {
            return reset();
        }
        stage = Stage::Sending;
    } else {
        size_t n = std::min(size - offset, std::min(size_t(space), size_t(384)));
        const char *data = line;
        if (route == Route::Diagnostics || route == Route::Results) {
            data = line + offset;
        } else if (html) {
            memcpy_P(line, page + offset, n);
        } else if (file.read(reinterpret_cast<uint8_t *>(line), n) != int(n)) {
            return reset();
        }
        if (client.write(data, n) != n) {
            return reset();
        }
        offset += n;
    }
    activity = millis();
    if (offset >= size) {
        reset();
    }
}
} // namespace

void webBegin() {
    webEnd();
    server.begin(80, 2);
    active = true;
}

void webEnd() {
    if (!active) {
        return;
    }
    reset();
    server.stop();
    active = false;
}

void webserverLoop() {
    if (!active) {
        return;
    }
    if (!client.connected() && !client.available()) {
        if (stage != Stage::Request || used) {
            reset();
        }
        client = server.accept();
        if (client) {
            started = activity = millis();
            headerBytes = 0;
            client.setTimeout(2);
        }
        return;
    }
    const bool headers = stage == Stage::Request || stage == Stage::Headers;
    if (millis() - started >= (headers ? 3000U : 15000U) ||
        millis() - activity > (stage == Stage::Request ? 800U : 5000U)) {
        return reset();
    }
    if (stage == Stage::Verify) {
        verifyUpload();
    } else if (stage == Stage::Reply || stage == Stage::Sending) {
        sendStep();
    } else {
        receive();
    }
}

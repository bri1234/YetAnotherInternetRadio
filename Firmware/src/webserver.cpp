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

#include <Arduino.h>
#include <new>
#include "network.h"
#include "http_tcp.h"
#include "audio.h"
#include "stations.h"
#include "webserver.h"
#include "page.h"

namespace {
// One short read or write per pass, including for slow clients.
HttpTcp client;
/// Request and response stages for the single active client.
enum class Stage {
    Request,
    Headers,
    Body,
    Verify,
    Reply,
    Sending,
    Closing
};
/// Supported web interface endpoints.
enum class Route {
    None,
    Networks,
    Credentials,
    Status,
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
    TitlesOn,
    TitlesOff,
    Eq,
    Buttons,
    German,
    English
};
Route route;
StreamTest requestedTest;
uint8_t requestedButtons;
Equalizer requestedEq;
Stage stage;
uint32_t activity, started;
size_t headerBytes;
// A request line, one TSV row, a response header or one response block.
alignas(4) char line[MaxLine + 1];
static_assert(sizeof(line) >= 384);

size_t used, remaining = SIZE_MAX, offset;
union WebWork {
    StationUpload incoming;
    WifiSetup setup;
} work;
static_assert(sizeof(WifiSetup) <= sizeof(StationUpload));
bool portal;
int response;
bool authorized;

void startRequest() {
    stage = Stage::Request;
    route = Route::None;
    authorized = false;
    used = offset = headerBytes = 0;
    remaining = SIZE_MAX;
    started = activity = millis();
}

/// Set the HTTP status and schedule the response headers.
void reply(int code) {
    response = code;
    used = offset = 0;
    stage = Stage::Reply;
}

/// Parse a request or header line and dispatch the request after the blank line.
void parseLine() {
    if (stage == Stage::Request) {
        if (portal) {
            if (!strncmp_P(line, PSTR("GET /networks HTTP/"), 19)) route = Route::Networks;
            else if (!strncmp_P(line, PSTR("GET /status HTTP/"), 17)) route = Route::Status;
            else if (!strncmp_P(line, PSTR("POST /wifi HTTP/"), 16)) route = Route::Credentials;
            else if (!strncmp_P(line, PSTR("GET /"), 5)) route = Route::Page;
            else return reply(404);
        } else if (!strncmp_P(line, PSTR("GET / HTTP/"), 11)) {
            route = Route::Page;
        } else if (!strncmp_P(line, PSTR("GET /diagnose HTTP/"), 19)) {
            route = Route::Diagnostics;
        } else if (!strncmp_P(line, PSTR("GET /stream-tests HTTP/"), 23)) {
            route = Route::Results;
        } else if (!strncmp_P(line, PSTR("POST /stream-test/"), 18) && line[18] >= '1' &&
                   line[18] <= '4' && !strncmp_P(line + 19, PSTR(" HTTP/"), 6)) {
            requestedTest = StreamTest(line[18] - '0');
            route = Route::RunTest;
        } else if (!strncmp_P(line, PSTR("GET /stations HTTP/"), 19)) {
            route = Route::Stations;
        } else if (!strncmp_P(line, PSTR("POST /stations HTTP/"), 20)) {
            route = Route::Save;
        } else if (!strncmp_P(line, PSTR("POST /audio-test/left HTTP/"), 27)) {
            route = Route::TestLeft;
        } else if (!strncmp_P(line, PSTR("POST /audio-test/right HTTP/"), 28)) {
            route = Route::TestRight;
        } else if (!strncmp_P(line, PSTR("POST /audio-test/mp3 HTTP/"), 26)) {
            route = Route::TestMp3;
        } else if (!strncmp_P(line, PSTR("GET /audio-test HTTP/"), 21)) {
            route = Route::TestStatus;
        } else if (!strncmp_P(line, PSTR("POST /titles/"), 13)) {
            if ((line[13] != '0' && line[13] != '1') ||
                strncmp_P(line + 14, PSTR(" HTTP/"), 6)) return reply(400);
            route = line[13] == '1' ? Route::TitlesOn : Route::TitlesOff;
        } else if (!strncmp_P(line, PSTR("POST /eq/"), 9)) {
            // /eq/1/06/12/18 = enabled, -6/0/+6 dB.
            if (line[9] != '0' && line[9] != '1') return reply(400);
            requestedEq.enabled = line[9] == '1';
            const char *p = line + 10;
            for (auto &db : requestedEq.db) {
                if (*p != '/' || p[1] < '0' || p[1] > '2' || p[2] < '0' || p[2] > '9')
                    return reply(400);
                db = 10 * (p[1] - '0') + (p[2] - '0') - 12;
                if (db < -Equalizer::Limit || db > Equalizer::Limit) return reply(400);
                p += 3;
            }
            if (strncmp_P(p, PSTR(" HTTP/"), 6)) return reply(400);
            route = Route::Eq;
        } else if (!strncmp_P(line, PSTR("POST /buttons/"), 14)) {
            requestedButtons = 0;
            for (unsigned i = 0; i < 4; ++i) {
                char digit = line[14 + i];
                if (digit < '0' || digit > '3') return reply(400);
                requestedButtons |= (digit - '0') << (2 * i);
            }
            if (strncmp_P(line + 18, PSTR(" HTTP/"), 6) || !validButtonMap(requestedButtons))
                return reply(400);
            route = Route::Buttons;
        } else if (!strncmp_P(line, PSTR("POST /de HTTP/"), 14)) {
            route = Route::German;
        } else if (!strncmp_P(line, PSTR("POST /en HTTP/"), 14)) {
            route = Route::English;
        } else {
            return reply(404);
        }
        stage = Stage::Headers;
    } else if (*line) {
        if (!strncasecmp_P(line, PSTR("Content-Length:"), 15)) {
            if (remaining != SIZE_MAX) return reply(400);
            char *end;
            remaining = strtoul(line + 15, &end, 10);
            if (end == line + 15 || *end || remaining > MaxStations * MaxLine) {
                reply(400);
            }
        }
        if (!strncasecmp_P(line, PSTR("Transfer-Encoding:"), 18)) return reply(400);
        // A custom header prevents cross-origin form submissions.
        if (!strcasecmp_P(line, PSTR("X-Radio: 1"))) {
            authorized = true;
        }
    } else if (route == Route::Page) {
        reply(200);
    } else if (portal) {
        auto &ap = work.setup;
        if (route == Route::Networks) {
            if (ap.state == WifiSetup::Idle || ap.state == WifiSetup::Failed)
                ap.state = WifiSetup::Scan;
            return reply(ap.state == WifiSetup::Ready ? 200 : 202);
        }
        if (route == Route::Status)
            return reply(ap.state == WifiSetup::Saved ? 204 :
                         ap.state == WifiSetup::Connecting || ap.state == WifiSetup::Pending ? 202 : 409);
        if (!authorized) return reply(403);
        if (remaining < 2 || remaining > 97) return reply(400);
        if (ap.state != WifiSetup::Ready && ap.state != WifiSetup::Failed &&
            ap.state != WifiSetup::Idle) return reply(409);
        stage = Stage::Body;
    } else if (route == Route::Diagnostics || route == Route::Results) {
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
    } else if (route == Route::TitlesOn || route == Route::TitlesOff) {
        reply(setShowTitles(route == Route::TitlesOn) ? 204 : 500);
    } else if (route == Route::Eq) {
        setEqualizer(requestedEq);
        reply(204);
    } else if (route == Route::Buttons) {
        reply(setButtonMap(requestedButtons) ? 204 : 500);
    } else if (route == Route::Stations) {
        if (listState == ListState::Damaged) {
            return reply(204);
        }
        reply(200);
    } else if (route == Route::Save) {
        if (remaining == SIZE_MAX) {
            return reply(400);
        }
        if (!work.incoming.begin(remaining)) return reply(500);
        if (!remaining) return reply(work.incoming.commit() ? 204 : 500);
        stage = Stage::Body;
    } else {
        reply(setLanguage(route == Route::English) ? 204 : 500);
    }
}

void credentials() {
    line[used] = 0;
    char *split = strchr(line, '\n');
    auto &ap = work.setup;
    if (!split || split == line || split - line > 32 || strchr(split + 1, '\n') || strchr(line, '\r'))
        return reply(400);
    *split++ = 0;
    size_t n = strlen(split);
    if ((n && n < 8) || n > 64 || (n == 64 && strspn(split, "0123456789abcdefABCDEF") != n))
        return reply(400);
    strcpy(ap.ssid, line);
    strcpy(ap.password, split);
    memset(line, 0, sizeof(line));
    ap.state = WifiSetup::Pending;
    reply(202);
}

void receive() {
    uint8_t bytes[192];
    int count = client.read(bytes, sizeof(bytes));
    if (!count) {
        if (client.ended()) client.close();
        return;
    }
    activity = millis();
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
            if (route == Route::Credentials) {
                line[used++] = c;
                if (!remaining) return credentials();
                continue;
            }
            if (used >= MaxLine) {
                return reply(400);
            }
            if (c == '\n') {
                line[used] = 0;
                if (!work.incoming.index.add(work.incoming.written, line)) {
                    return reply(400);
                }
                line[used++] = '\n';
                if (!work.incoming.append(line, used)) return reply(500);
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
        if (used) return reply(400);
        stage = Stage::Verify;
    }
}

void verifyUpload() {
    if (!work.incoming.verifyStep(line, 384)) return reply(500);
    if (work.incoming.checked == work.incoming.size) reply(work.incoming.commit() ? 204 : 500);
}

// A close-delimited response lets us format diagnostics one block at a time.
int nextReport() {
    if (route == Route::Results) {
        while (offset < 4) {
            int n = describeTest(line, sizeof(line), offset++);
            if (n) return n;
        }
        return 0;
    }
    if (!offset) {
        ++offset;
        const auto &m = measurements;
        const unsigned unixSeconds = unsigned(radioTime());
        return snprintf_P(line, sizeof(line),
            PSTR("uptime_ms=%u unix_s=%u rate_hz=%u frames=%u pcm_pairs=%u\n"
                 "mp3_refills=%u retries=%u sync_skips=%u mad_errors=%u last_mad=0x%x\n"
                 "dma_low=%u after_decode=%u max_decode_us=%u max_pcm_gap_us=%u\n"
                 "delta=%u swapped_delta=%u\n"),
            millis(), unixSeconds, m.rate, m.frames, m.pairs, underruns, audioStats.retries,
            m.syncSkips, audioStats.decodeErrors - m.syncSkips, m.lastMadError,
            m.dmaLow, m.dmaAfterDecode, m.maxDecodeUs, m.maxBlockGapUs,
            m.delta, m.swappedDelta);
    }
    if (offset > 2) return 0;
    return describeStream(line, sizeof(line), offset++ - 1);
}

void sendStep() {
    if (client.busy()) return;
    if (stage == Stage::Closing) return client.close();
    const bool html = route == Route::Page && response == 200;
    const bool report = response == 200 && (route == Route::Diagnostics || route == Route::Results);
    if (stage == Stage::Reply) {
        remaining = 0;
        if (html) remaining = portal ? sizeof(setupPage) : sizeof(page);
        else if (response == 200 && route == Route::Stations) remaining = stationListSize();
        else if (response == 200 && route == Route::Networks) {
            for (unsigned i = 0; i < work.setup.count; ++i)
                remaining += strlen(work.setup.networks[i]) + 1;
        }
        const char *extra = "";
        if (route == Route::Stations && listState == ListState::Backup) extra = "X-Radio-Backup: 1\r\n";
        if ((route == Route::TestMp3 || route == Route::TestLeft || route == Route::TestRight ||
             route == Route::TestStatus) && channelTestActive()) {
            extra = playback == Playback::TestMp3 ? "X-Radio-Channel: mp3\r\n"
                  : playback == Playback::TestLeft ? "X-Radio-Channel: left\r\n"
                                                   : "X-Radio-Channel: right\r\n";
        }
        char buttons[] = "X-Radio-Buttons: 0000\r\n";
        if (route == Route::Stations) {
            for (unsigned i = 0; i < 4; ++i)
                buttons[sizeof("X-Radio-Buttons: ") - 1 + i] += (buttonMap >> (2 * i)) & 3;
        }
        char settings[56] = {};
        if (route == Route::Stations)
            snprintf_P(settings, sizeof(settings), PSTR("X-Radio-Titles: %d\r\nX-Radio-EQ: %d,%d,%d,%d\r\n"),
                       showTitles,
                       equalizer.enabled, equalizer.db[0], equalizer.db[1], equalizer.db[2]);
        char length[32] = {};
        if (!report && response != 204)
            snprintf_P(length, sizeof(length), PSTR("Content-Length: %u\r\n"), unsigned(remaining));
        int n = snprintf_P(line, sizeof(line),
            PSTR("HTTP/1.1 %d %s\r\nConnection: close\r\nCache-Control: no-store\r\n"
                 "X-Content-Type-Options: nosniff\r\nContent-Language: %s\r\n"
                 "%s%s%sContent-Type: %s\r\n%s\r\n"),
            response, response < 300 ? "OK" : "Error", english ? "en" : "de", extra,
            route == Route::Stations ? buttons : "", settings,
            html ? "text/html; charset=utf-8\r\nContent-Encoding: gzip" : "text/plain; charset=utf-8",
            length);
        if (n <= 0 || size_t(n) >= sizeof(line)) return client.close(true);
        if (!client.write(line, n)) return;
        stage = remaining || report ? Stage::Sending : Stage::Closing;
    } else if (report) {
        if (!used) {
            int n = nextReport();
            if (!n) return client.close();
            if (n < 0 || size_t(n) >= sizeof(line)) return client.close(true);
            used = n;
        }
        if (!client.write(line, used)) return;
        used = 0;
    } else {
        const size_t n = std::min(remaining, size_t(384));
        if (html) {
            const uint8_t *source = portal ? setupPage : page;
            memcpy_P(line, source + offset, n);
        } else if (route == Route::Networks) {
            size_t pos = 0;
            for (unsigned i = 0; i < work.setup.count; ++i) {
                const char *ssid = work.setup.networks[i];
                size_t len = strlen(ssid);
                memcpy(line + pos, ssid, len);
                pos += len;
                line[pos++] = '\n';
            }
        } else if (!readStations(offset, line, n)) return client.close(true);
        if (!client.write(line, n)) return;
        offset += n;
        remaining -= n;
        if (!remaining) stage = Stage::Closing;
    }
    activity = millis();
}
} // namespace

bool webBegin(uint32_t address) {
    webEnd();
    new (&work.incoming) StationUpload{};
    return client.listen(address);
}

WifiSetup *webBeginSetup(uint32_t address) {
    webEnd();
    if (!address || !client.listen(address)) return nullptr;
    portal = true;
    return new (&work.setup) WifiSetup{};
}

void webEnd() {
    client.stop();
    if (portal) {
        memset(&work.setup, 0, sizeof(work.setup));
        memset(line, 0, sizeof(line));
        portal = false;
    }
}

void webserverLoop() {
    if (!client.connected()) return;
    if (client.opened()) startRequest();
    const bool headers = stage == Stage::Request || stage == Stage::Headers;
    if (millis() - started >= (headers ? 3000U : 15000U) ||
        millis() - activity > (stage == Stage::Request ? 800U : 5000U))
        return client.close(true);
    if (stage == Stage::Verify) verifyUpload();
    else if (stage >= Stage::Reply) sendStep();
    else receive();
}

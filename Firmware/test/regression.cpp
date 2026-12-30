// SPDX-License-Identifier: GPL-3.0-only
#include "audio.h"
#include "display.h"
#include "ssd1315.h"
#include "clock_font.h"
#include "oled_font.h"
#include "stream.h"
#include "stream_tcp.h"
#include "sample_clock.h"
#include "network.h"
#include "recovery.h"
#include <lwip/tcp.h>
#include <lwip/dns.h>
#include "stations.h"
#include "webserver.h"
#include <cmath>

uint32_t wifiDrops;
static time_t simulatedTime;
time_t radioTime() { return simulatedTime; }
bool networkReady() {
    deliverStream();
    return true;
}

using std::string;

void stepHttp() {
    auto &p = httpPeer;
    if (p.ack && p.queued && !webBlocked) {
        uint16_t n = p.queued;
        p.queued = 0;
        assert(p.ack(p.arg, &p, n) == ERR_OK);
    }
    if (p.recv && !web.input.empty()) {
        size_t n = std::min(web.input.size(), size_t(TCP_MSS));
        if (p.outstanding + n <= TCP_WND) {
            auto *packet = new pbuf{web.input.substr(0, n), n};
            web.input.erase(0, n);
            p.outstanding += n;
            assert(p.recv(p.arg, &p, packet, ERR_OK) == ERR_OK);
        }
    }
    webserverLoop();
}

void acceptRequest(const string &request) {
    web = {request, "", true};
    assert(httpListener.accept && httpListener.accept(httpListener.arg, &httpPeer, ERR_OK) == ERR_OK);
    stepHttp();
}

void request(const string &data, int code) {
    acceptRequest(data);
    for (int i = 0; web.live && i < 300; ++i)
        stepHttp();
    assert(!web.live);
    assert(web.output.find("HTTP/1.1 " + std::to_string(code) + " ") == 0);
}

string post(const string &rows) {
    return "POST /stations HTTP/1.1\r\nX-Radio: 1\r\nContent-Length: " +
           std::to_string(rows.size()) + "\r\n\r\n" + rows;
}

// Exercise the actual debouncer using the mocked active-low D5/D6/D7/D3 pins.
void pollKeys(unsigned mask, unsigned ticks = 4) {
    pressed = mask;
    while (ticks--) {
        now += 10;
        buttonsLoop();
    }
}

void playbackButtonTests() {
    assert(stationCount == 2 && stationNumber == 1 && !muted);
    pollKeys(1 << D7); // held during startup
    assert(stationNumber == 1);
    pollKeys(0);
    pollKeys(1 << D3, 2); // bounce
    pollKeys(0);
    assert(stationNumber == 1);
    pollKeys(1 << D3, 12); // previous wraps once, even when held
    assert(stationNumber == 2);
    pollKeys(0);
    pollKeys(1 << D7);
    assert(stationNumber == 1);
    pollKeys(0);
    assert(volumeLevel() == 30);
    pollKeys(1 << D6, 12);
    pollKeys(0);
    assert(volumeLevel() == 31);
    pollKeys(1 << D5, 73);
    assert(volumeLevel() == 28);
    pollKeys(0);
    pollKeys(1 << D6, 1000);
    assert(volumeLevel() == MaxVolume);
    pollKeys(0);
    pollKeys(1 << D5, 1000);
    assert(volumeLevel() == 0);
    pollKeys(0);
    adjustVolume(30);
    pollKeys(1 << D5);
    pollKeys((1 << D5) | (1 << D6));
    assert(muted && volumeLevel() == 30);
    pollKeys(0);
    pollKeys((1 << D5) | (1 << D6));
    assert(!muted);
    pollKeys(0);
    pollKeys((1 << D3) | (1 << D7));
    assert(stationNumber == 1 && !muted);
    pollKeys(0);
    pollKeys(1 << D7);
    pollKeys(0);
    assert(stationNumber == 2);
}

void portalTests() {
    auto *ap = webBeginSetup(1);
    assert(ap);
    request("GET / HTTP/1.1\r\n\r\n", 200);
    assert(web.output.back() == 43 && web.output.find("Content-Encoding: gzip") != string::npos);
    request("GET /networks HTTP/1.1\r\n\r\n", 202);
    assert(ap->state == WifiSetup::Scan);
    ap->state = WifiSetup::Ready;
    strcpy(ap->networks[0], "Kitchen");
    ap->count = 1;
    request("GET /networks HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("Kitchen\n") != string::npos);
    request(post(""), 404);
    request("POST /wifi HTTP/1.1\r\n\r\n", 403);
    const string wifi = "POST /wifi HTTP/1.1\r\nX-Radio: 1\r\nContent-Length: ";
    request(wifi + "4\r\n\r\na\nbc", 400);
    request(wifi + "98\r\n\r\n", 400);
    acceptRequest(wifi + "16\r\n\r\nKitchen\n123");
    assert(ap->state == WifiSetup::Ready && web.output.empty());
    web.input = "45678";
    for (int i = 0; web.live && i < 10; ++i) stepHttp();
    assert(!web.live && web.output.find("HTTP/1.1 202 ") == 0);
    assert(!strcmp(ap->ssid, "Kitchen") && !strcmp(ap->password, "12345678"));
    assert(ap->state == WifiSetup::Pending && web.output.find("12345678") == string::npos);
    request("GET /status HTTP/1.1\r\n\r\n", 202);
    ap->state = WifiSetup::Failed;
    request("GET /status HTTP/1.1\r\n\r\n", 409);
    ap->state = WifiSetup::Saved;
    request("GET /status HTTP/1.1\r\n\r\n", 204);
    webEnd();
}

void storageTests() {
    ESP.failRead = true;
    stationsBegin();
    assert(!storageOK);
    ESP.failRead = false;
    stationsBegin();
    assert(storageOK && stationCount == 0 && listState == ListState::Normal);
    portalTests();
    assert(webBegin());
    request("POST /wifi HTTP/1.1\r\nX-Radio: 1\r\n\r\n", 404);
    webMemFailures = 2;
    request("GET / HTTP/1.1\r\n\r\n", 200);
    assert(web.output.back() == 42);
    // Keep the response body queued until the headers have been acknowledged.
    acceptRequest("GET / HTTP/1.1\r\n\r\n");
    stepHttp();
    assert(httpPeer.queued && web.output.back() == '\n');
    webBlocked = true;
    stepHttp();
    assert(web.live && web.output.back() == '\n');
    now += 5001;
    stepHttp();
    assert(!web.live);
    webBlocked = false;
    // A reset with unread bytes must release them and permit a fresh request.
    acceptRequest("GET / HTTP/1.1\r\nX-Pad: " + string(500, 'x'));
    assert(httpPeer.outstanding && httpPeer.error);
    auto reset = httpPeer.error;
    void *arg = httpPeer.arg;
    httpPeer = {};
    reset(arg, ERR_VAL);
    request("GET / HTTP/1.1\r\n\r\n", 200);
    assert(web.output.back() == 42);
    request("POST /stations HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 0\r\n\r\n", 400);
    request("POST /stations HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 400);
    const string a = "A\thttp://a:8000/radio\n", b = "B\thttp://b\n";
    const string get = "GET /stations HTTP/1.1\r\n\r\n";
    request(post(a), 204);
    stationsBegin();
    assert(stationCount == 1 && string(station.name) == "A");
    request(post("bad\n"), 400);
    request(post("X\thttp://missing-newline"), 400);
    request(post(string("A\thttp://a") + char(0) + "b\n"), 400);
    ESP.failErase = true;
    request(post(b), 500);
    ESP.failErase = false;
    ESP.corrupt = true;
    request(post(b), 500);
    ESP.corrupt = false;
    ESP.failHeader = true;
    request(post(b), 500);
    ESP.failHeader = false;
    stationsBegin();
    assert(stationCount == 1 && string(station.name) == "A");
    request(post(b), 204);
    ESP.flash[ESP.slot + 16] ^= 1;
    stationsBegin();
    assert(listState == ListState::Backup && stationCount == 1);
    request(get, 200);
    assert(web.output.find("X-Radio-Backup: 1") != string::npos &&
           web.output.find(a) != string::npos);
    request(post(b), 204);
    ESP.flash[ESP.slot + 12] ^= 1;
    stationsBegin();
    assert(listState == ListState::Backup && string(station.name) == "A");
    ESP.flash[16] ^= 1;
    stationsBegin();
    assert(storageOK && listState == ListState::Damaged && stationCount == 0);
    request(get, 204);
    string rows;
    for (int i = 0; i < 50; ++i)
        rows += string(64, 'n') + "\thttp://" + string(377, 'x') + "\n";
    request(post(rows), 204);
    stationsBegin();
    assert(stationCount == 50);
    changeStation(-1);
    assert(stationNumber == 50 && strlen(station.url) == MaxUrl);
    request(get, 200);
    assert(web.output.substr(web.output.find("\r\n\r\n") + 4) == rows);
    request(post(rows + a), 400);
    request(post(""), 204);
    stationsBegin();
    assert(stationCount == 0 && listState == ListState::Normal);
    request(post(a), 204);
    request(get, 200);
    assert(web.output.find(a) != string::npos);
    request("GET / HTTP/1.1\r\n" + string(4100, 'X') + "\r\n\r\n", 431);
    acceptRequest("GET / HTTP/1.1\r\n");
    for (int i = 0; i < 4; i++) {
        web.input += "x";
        stepHttp();
        now += 1000;
    }
    assert(!web.live);
    acceptRequest(post(a).substr(0, post(a).size() - a.size()));
    for (int i = 0; i < 5; i++) {
        web.input += "x";
        stepHttp();
        now += 4000;
    }
    assert(!web.live);
    stationsBegin();
    assert(string(station.name) == "A");
    request(post(a + b), 204);
    playbackButtonTests();
    const string buttons = "POST /buttons/";
    const string headers = " HTTP/1.1\r\nX-Radio: 1\r\n\r\n";
    request(buttons + "0231 HTTP/1.1\r\n\r\n", 403);
    request(buttons + "0233" + headers, 400);
    request(buttons + "0241" + headers, 400);
    request(buttons + "023" + headers, 400);
    assert(buttonMap == DefaultButtons);
    request(get, 200);
    assert(web.output.find("X-Radio-Buttons: 0321\r\n") != string::npos);
    assert(web.output.find("X-Radio-EQ: 0,0,0,0\r\n") != string::npos);
    const string eq = "POST /eq/";
    request(eq + "1/18/12/06 HTTP/1.1\r\n\r\n", 403);
    request(eq + "1/19/12/06" + headers, 400);
    request(eq + "1/18/12/05" + headers, 400);
    request(eq + "1/06/12" + headers, 400);
    request(eq + "1/18/12/06" + headers, 204);
    assert(subbandFilter.active);
    int32_t samples[32];
    for (auto &x : samples) x = -32768;
    subbandFilter.apply(samples);
    for (int i = 0; i < 32; ++i)
        assert(samples[i] == (i == 0 ? -32768 : i < 6 ? -16423 : -8231));
    now += 3001;
    stationsLoop();
    stationsBegin();
    request(get, 200);
    assert(web.output.find("X-Radio-EQ: 1,6,0,-6\r\n") != string::npos);
    request(eq + "0/18/12/06" + headers, 204);
    assert(!subbandFilter.active);
    request(eq + "1/12/12/12" + headers, 204);
    assert(!subbandFilter.active);
    request(eq + "0/12/12/12" + headers, 204);
    request(buttons + "0231" + headers, 204);
    pollKeys(1);
    pollKeys(0);
    assert(volumeLevel() == 31);
    pollKeys(2);
    pollKeys(0);
    assert(volumeLevel() == 30);
    pollKeys(3);
    assert(muted);
    assert(buttonsBegin() == StartMode::Portal);
    pollKeys(0);
    pollKeys(3);
    pollKeys(0);
    assert(!muted);
    pollKeys(8);
    pollKeys(0);
    assert(stationNumber == 1);
    pollKeys(4);
    pollKeys(0);
    assert(stationNumber == 2);
    now += 3001;
    stationsLoop();
    assert(setLanguage(true));
    stationsBegin();
    assert(english && stationNumber == 2);
    request(get, 200);
    assert(web.output.find("X-Radio-Buttons: 0231\r\n") != string::npos);
    request(buttons + "0321" + headers, 204);
    stationsBegin();
    assert(buttonMap == DefaultButtons && english && stationNumber == 2);
    request(post(b + a), 204);
    assert(stationNumber == 1 && string(station.name) == "B");
    for (int i = 0; i < 520; ++i) assert(setLanguage(!english));
    ESP.corrupt = true;
    assert(!setLanguage(false));
    ESP.corrupt = false;
    stationsBegin();
    assert(english && stationNumber == 1 && string(station.name) == "B");
    assert(setLanguage(false));
    request(post(a), 204);
    stationsBegin();
    assert(!english && string(station.name) == "A");
}

void connectRadio() {
    streamSocket = {};
    audioSelect();
    now += 299;
    audioLoop();
    assert(streamSocket.output.empty());
    ++now;
    audioLoop();
    audioLoop();
    assert(streamSocket.output.find("Icy-MetaData") == string::npos);
    assert(streamSocket.output.find("GET /radio HTTP/1.0\r\nHost: a:8000\r\n") == 0);
}

void titleTests() {
    const string path = "POST /titles/";
    const string auth = " HTTP/1.1\r\nX-Radio: 1\r\n\r\n";
    assert(!showTitles);
    request(path + "1 HTTP/1.1\r\n\r\n", 403);
    request(path + "2" + auth, 400);
    request(path + "1" + auth, 204);
    stationsBegin();
    assert(showTitles);
    request("GET /stations HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("X-Radio-Titles: 1\r\n") != string::npos);
    streamSocket = {};
    audioSelect();
    now += 300;
    audioLoop();
    audioLoop();
    assert(streamSocket.output.find("Icy-MetaData: 1\r\n") != string::npos);
    streamSocket.input = "HTTP/1.1 200 OK\r\nicy-metaint: 512\r\n\r\n";
    audioLoop();
    string block = "StreamTitle='Band - Song';";
    block.resize(32, 0);
    streamSocket.input = string(512, 'a') + char(0) + string(512, 'b') + char(2) + block;
    for (int i = 0; i < 10; ++i) audioLoop();
    assert(string(title) == "Band - Song");

    // Chunk boundaries can split metadata, even when titles are unsolicited.
    StreamBody chunked;
    Mp3Ring audio;
    uint8_t bytes[8], out[8];
    char parsed[161] = {};
    audio.begin(bytes, sizeof(bytes));
    chunked.begin(true, 4);
    const string chunks = "7\r\nabcd" + string(1, char(2)) + block.substr(0, 2) +
                          "\r\n22\r\n" + block.substr(2) + "efgh\r\n";
    for (uint8_t b : chunks) {
        assert(chunked.directBytes(1460) == 0);
        assert(chunked.feed(b, audio, parsed));
    }
    assert(audio.size() == 8 && string(parsed) == "Band - Song");
    audio.peek(out, 8);
    assert(!memcmp(out, "abcdefgh", 8));
    request("GET /diagnose HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("icy_interval=512 icy_blocks=2 icy_bytes=34") != string::npos);
    assert(web.output.find("ring=1024 ") != string::npos);
    request(path + "1" + auth, 204);
    assert(title[0]);
    request(path + "0" + auth, 204);
    assert(!title[0] && playback == Playback::Idle);
    stationsBegin();
    assert(!showTitles);
}

void dnsTests() {
    deferDns = true;
    streamSocket = {};
    audioSelect();
    now += 300;
    audioLoop();
    const auto oldRequest = dnsArg;
    now += 2499;
    audioLoop();
    assert(playback == Playback::Connecting && dnsArg == oldRequest);
    ++now;
    audioLoop();
    assert(playback == Playback::Retry && audioStats.dnsMs == 2500);

    audioSelect();
    now += 300;
    audioLoop();
    ip_addr_t ip{};
    dnsCallback("a", &ip, oldRequest);
    audioLoop();
    assert(streamSocket.output.empty() && playback == Playback::Connecting);
    now += 12;
    dnsCallback("a", &ip, dnsArg);
    audioLoop();
    assert(!streamSocket.output.empty() && audioStats.dnsMs == 12);
    audioSelect();
    deferDns = false;
}

void audioTests() {
    RetryDelay delay;
    for (unsigned expected : {5000, 10000, 20000, 40000, 60000, 60000})
        assert(delay.next() == expected);
    delay.reset();
    assert(delay.next() == 5000);
    now = UINT32_MAX - 2000;
    connectRadio();
    for (int i = 0; i < 6; i++) {
        streamSocket.input = "x";
        audioLoop();
        now += 2000;
    }
    assert(playback == Playback::Retry && string(audioStats.lastError) == "headers");
    connectRadio();
    now += 9001;
    audioLoop();
    assert(playback == Playback::Retry && string(audioStats.lastError) == "offline");
    connectRadio();
    streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n";
    for (int i = 0; i <= 15000; ++i) {
        streamSocket.input.append(16, 'A');
        audioLoop();
        ++now;
    }
    assert(underruns > 0 && playback == Playback::Retry &&
           string(audioStats.lastError) == "frames");
    connectRadio();
    streamSocket.input = "HTTP/1.1 302 Found\r\nLocation: /other\r\n\r\n";
    audioLoop();
    audioLoop();
    audioLoop();
    assert(streamSocket.output.find("GET /other ") != string::npos);
    streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n";
    for (int i = 0; i < 52; i++)
        streamSocket.input += "\xff\xfb\x94" + string(381, 'A');
    for (int i = 0; i < 30; i++)
        audioLoop();
    assert(playback == Playback::Playing);
    dmaLow = false;
    audioLoop();
    request("GET /diagnose HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("unix_s=") != string::npos);
    assert(web.output.find("rate_hz=44100") != string::npos);
    assert(web.output.find("dma_low=1 after_decode=1 max_decode_us=11000") != string::npos);
    assert(web.output.find("capacity=16384 ") != string::npos);
    assert(web.output.find("pre_checked=0 ") == string::npos);
    assert(web.output.find("pre_bad=0 ") != string::npos);
    assert(web.output.find("ring_changes=0") != string::npos);
    assert(web.output.find("wifi_max_us=") != string::npos);
    assert(web.output.find("dma_bytes=6144 ") != string::npos);
    for (int i = 0; i < 65; i++)
        audioLoop();
    assert(playback == Playback::Buffering);
    for (int i = 0; i < 10; i++) {
        now += 1000;
        streamSocket.input = "x";
        audioLoop();
    }
    assert(playback == Playback::Retry && string(audioStats.lastError) == "frames");
    connectRadio();
    streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n";
    for (int i = 0; i < 54; ++i)
        streamSocket.input += (i == 1 ? "BAD" : "\xff\xfb\x94") + string(381, 'A');
    for (int i = 0; i < 20; ++i) audioLoop();
    request("GET /diagnose HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("pre_bad=1 pre_last=384") != string::npos);
    audioSelect();
}

void fifoTests() {
    StreamTcp tcp;
    ip_addr_t address{};
    assert(tcp.open(&address, 80) == ERR_OK);
    streamSocket.input = "short";
    deliverStream();
    assert(mockPcb.flags & TF_ACK_NOW);
    uint8_t bytes[509];
    assert(tcp.read(bytes, sizeof(bytes)) == 5);
    string expected;
    for (unsigned i = 0; i < 10 * TCP_WND; ++i) expected += char(i % 251);
    streamSocket.input = expected;
    string received;
    while (received.size() < expected.size()) {
        deliverStream();
        assert(tcp.available() == mockPcb.outstanding && tcp.available() <= TCP_WND);
        if (tcp.available() == TCP_WND) {
            // Refusal must leave the entire packet with lwIP and the FIFO unchanged.
            pbuf packet{"abc", 3};
            assert(mockPcb.recv(mockPcb.arg, &mockPcb, &packet, ERR_OK) == ERR_MEM);
            assert(tcp.available() == TCP_WND);
        }
        auto n = tcp.read(bytes, sizeof(bytes));
        assert(n && mockPcb.outstanding == tcp.available());
        received.append(reinterpret_cast<char *>(bytes), n);
    }
    assert(received == expected && !mockPcb.outstanding);
    mockPcb.flags = 0;
    tcp.refreshWindow(249);
    assert(!mockPcb.flags);
    tcp.refreshWindow(250);
    assert(mockPcb.flags & TF_ACK_NOW);
    mockPcb.flags = 0;
    tcp.refreshWindow(1000);
    assert(!mockPcb.flags && !mockPcb.outstanding);
    tcp.stop();
}

void gainTests() {
    Equalizer legacy{true, {12, 3, -9}}, loaded{};
    assert(loaded.unpack(legacy.pack()));
    assert(loaded.enabled && loaded.db[0] == 6 && loaded.db[1] == 3 && loaded.db[2] == -6);
    for (int level = -6; level <= 6; ++level) {
        SubbandFilter eq;
        eq.configure({true, {int8_t(level), 0, -6}});
        int32_t x[32], original[32];
        for (int i = 0; i < 32; ++i) {
            const int32_t edge[] = {INT32_MIN, INT32_MAX, -32769, -1, 0, 32767, 32768};
            x[i] = original[i] = edge[i % 7];
        }
        eq.apply(x);
        for (int i = 0; i < 32; ++i) {
            const int factor = eq.gain[i == 0 ? 0 : i < 6 ? 1 : 2];
            assert(x[i] == (int64_t(original[i]) * factor + 16384) >> 15);
        }
    }
}

void clockTests() {
    // Compare DMA words with the exact source position of each output pair.
    // Include both directions of divider error, a full queue and split blocks.
    for (unsigned rate : {44100U, 48000U}) {
        const float actual = 5000000.f / (rate == 44100 ? 114 : 104);
        const int step = int(rate * 32768.f / actual + 0.5f);
        SampleClock clock;
        clock.begin(rate, actual);
        unsigned pairs = 0, turn = 0;
        auto value = [](int i) { return i % 2 ? 32767 : -32768; };
        for (unsigned base = 0; base < rate; base += 32) {
            int16_t l[32], r[32];
            for (int i = 0; i < 32; ++i) {
                l[i] = value(i);
                r[i] = value(i + 1);
            }
            unsigned sample = 0, length = std::min(32U, rate - base);
            while (sample < length) {
                uint32_t words[32];
                const unsigned spaces[] = {0, 1, 7, 32};
                const unsigned room = spaces[turn++ % 4];
                unsigned count = clock.render(words, room, l, r, length, sample, 32768);
                assert(count <= room);
                for (unsigned i = 0; i < count; ++i, ++pairs) {
                    const unsigned pos = pairs * step;
                    const int index = pos >> 15, f = pos & 32767;
                    for (int ch = 0; ch < 2; ++ch) {
                        int expected = (value(index + ch) * (32768 - f) +
                                        value(index + ch + 1) * f) >> 15;
                        assert(int16_t(words[i] >> (16 * ch)) == std::max(-32767, expected));
                    }
                }
            }
        }
        assert(std::abs(double(pairs) - actual) < 2);
    }
}

void rawStreamTests() {
    // At 48 kHz, the last frame needs 384 bytes and the next eight bytes.
    const string frame = "\xff\xfb\x94" + string(381, 'A');
    for (unsigned guard : {7U, 8U}) {
        connectRadio();
        const auto initial = measurements.frames;
        streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n";
        for (int i = 0; i < 54; ++i) streamSocket.input += frame;
        streamSocket.input += frame.substr(0, guard);
        for (int i = 0; i < 100; ++i) audioLoop();
        assert(playback == Playback::Buffering);
        assert(measurements.frames - initial == (guard == 8 ? 54U : 53U));
    }

    connectRadio();
    streamSocket.input = "HTTP/1.1 302 Found\r\nLocation: https://b/live\r\n\r\n";
    audioLoop();
    streamSocket.output.clear();
    audioLoop();
    assert(playback == Playback::SecureError && streamSocket.output.empty());
    strcpy(station.url, "https://a/");
    audioSelect();
    now += 300;
    audioLoop();
    now += 60000;
    audioLoop();
    assert(playback == Playback::SecureError && streamSocket.output.empty());
    assert(string(audioStats.lastError) == "https_todo");

    strcpy(station.url, "http://a:8000/radio");
    audioSelect();
    deferHandshake = true;
    now += 300;
    audioLoop();
    audioLoop();
    now += 2500;
    audioLoop();
    assert(playback == Playback::Retry && string(audioStats.lastError) == "tcp_timeout");
    assert(!mockPcb.recv);
    deferHandshake = false;

    connectRadio();
    streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n" + string(9000, 'x');
    audioLoop();
    assert(mockPcb.outstanding == TCP_WND - 384);
    audioLoop();
    assert(mockPcb.outstanding == TCP_WND - 1460);
    auto failed = mockPcb.error;
    void *arg = mockPcb.arg;
    mockPcb = {};
    failed(arg, -2);
    audioLoop();
    assert(playback == Playback::Retry && string(audioStats.lastError) == "tcp");
    audioSelect();
}

void channelTests() {
    request("POST /audio-test/left HTTP/1.1\r\n\r\n", 403);
    assert(!channelTestActive());
    const string status = "GET /audio-test HTTP/1.1\r\n\r\n";
    const string headers = " HTTP/1.1\r\nX-Radio: 1\r\nContent-Length: 0\r\n\r\n";
    static unsigned accepted, channel, space;
    AudioOutputI2S::acceptSample = [](int16_t *pair) {
        if (!space) {
            return false;
        }
        --space;
        assert(pair[1 - channel] == 0);
        const double seconds = accepted / 48000.0;
        double expected = 0;
        for (int i = 0; i < 3; ++i) {
            const double time = seconds - (0.2 + 0.8 * i);
            if (time >= 0 && time < 0.6) {
                expected = 3276.7 * 1036 / 32768 * std::sin(2 * M_PI * (500 << i) * time);
            }
        }
        assert(std::abs(pair[channel] - expected) < 1);
        ++accepted;
        return true;
    };
    muted = true;
    for (channel = 0; channel < 2; ++channel) {
        const string side = channel ? "right" : "left";
        const string start = "POST /audio-test/" + side + headers;
        request(start, 204);
        request(start, 409);
        request(status, 204);
        assert(web.output.find("X-Radio-Channel: " + side + "\r\n") != string::npos);
        assert(AudioOutputI2S::rate == 48000);
        accepted = 0;
        for (int i = 0; channelTestActive() && i < 3000; ++i) {
            space = 53;
            audioLoop();
        }
        assert(accepted == 124800 && muted && playback == Playback::Idle);
        request(status, 204);
        assert(web.output.find("X-Radio-Channel") == string::npos);
        streamSocket = {};
        now += 300;
        audioLoop();
        audioLoop();
        assert(streamSocket.output.find("Icy-MetaData") == string::npos);
    assert(streamSocket.output.find("GET /radio ") == 0);
    }
    muted = false;
    AudioOutputI2S::acceptSample = nullptr;
}

void localTest() {
    const string start = "POST /audio-test/mp3 HTTP/1.1\r\nX-Radio: 1\r\nContent-Length: 0\r\n\r\n";
    ESP.heap = 12000;
    muted = true;
    request(start, 204);
    assert(playback == Playback::TestMp3);
    request(start, 409);
    request("GET /audio-test HTTP/1.1\r\n\r\n", 204);
    assert(web.output.find("X-Radio-Channel: mp3") != string::npos);
    const auto frames = measurements.frames, pairs = measurements.pairs;
    mockDmaRoom = 0;
    audioLoop();
    audioLoop();
    assert(measurements.frames == frames + 1 && measurements.pairs == pairs);
    mockDmaRoom = 7;
    for (int i = 1; i < 100; ++i)
        audioLoop();
    mockDmaRoom = 32;
    assert(measurements.pairs == pairs + 100 * 32);
    request("GET /diagnose HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("avg_decode_us=11000") != string::npos);
    assert(web.output.find("local_mp3=1") != string::npos);
    now += 8000;
    audioLoop();
    assert(playback == Playback::Idle && muted);
    request("GET /diagnose HTTP/1.1\r\n\r\n", 200);
    assert(web.output.find("test_frames=100 test_errors=0 test_empty=0 test_dma_bytes=6144") != string::npos);
}

void receptionTests() {
    assert(wifiLevel(false, -45) == 0 && wifiLevel(true, -95) == 0);
    assert(wifiLevel(true, -72) == 4 && wifiLevel(true, -50) == 9);
    assert(wifiLevel(true, -30) == 9 && wifiLevel(true, 0) == 0);
    uint8_t bytes[7], result[7];
    Mp3Ring ring;
    ring.begin(bytes, sizeof(bytes));
    for (int i = 0; i < 5; ++i) ring.put(i);
    ring.drop(3);
    size_t count = 1460;
    auto *dest = ring.writeSpan(count);
    assert(count == 2);
    memcpy(dest, "ab", count);
    ring.commit(count);
    count = 1460;
    dest = ring.writeSpan(count);
    assert(count == 3);
    memcpy(dest, "cde", count);
    ring.commit(count);
    ring.peek(result, sizeof(result));
    assert(result[0] == 3 && result[1] == 4 && !memcmp(result + 2, "abcde", 5));
}

void streamTests() {
    const string get = "GET /stream-tests HTTP/1.1\r\n\r\n";
    const string post = "POST /stream-test/";
    const string auth = " HTTP/1.1\r\nX-Radio: 1\r\nContent-Length: 0\r\n\r\n";
    const string frame = "\xff\xfb\x94" + string(381, 'A');
    request(post + "1 HTTP/1.1\r\n\r\n", 403);
    request(post + "5" + auth, 404);
    request(get, 200);
    ESP.heap = 30000;
    strcpy(station.url, "http://a:8000/radio");
    const auto initial = measurements.frames;
    for (unsigned mode = 1; mode <= 4; ++mode) {
        streamSocket = {};
        request(post + std::to_string(mode) + auth, 204);
        request(post + "1" + auth, 409);
        request("POST /audio-test/mp3" + auth, 409);
        now += 300;
        audioLoop();
        audioLoop();
        streamSocket.input = "HTTP/1.1 200 OK\r\n\r\n";
        audioLoop();
        const auto start = now;
        for (unsigned i = 0; i < 1250; ++i) {
            now = start + i * 24;
            streamSocket.input += frame;
            audioLoop();
        }
        now = start + 30000;
        audioLoop();
        assert(playback == Playback::Idle && activeStreamTest() == StreamTest::Off);
        request(get, 200);
        const auto pos = web.output.find("mode=" + std::to_string(mode) + " state=3 ");
        assert(pos != string::npos);
        const string line = web.output.substr(pos, web.output.find('\n', pos) - pos);
        assert(line.find("ms=30000") != string::npos);
        if (mode == 1) {
            assert(initial == measurements.frames);
            assert(line.find("bytes=480000") != string::npos);
            assert(line.find("dma=0 frames=0 errors=0") != string::npos);
            assert(line.find("checked=0 ") == string::npos && line.find("bad=0 ") != string::npos);
        } else {
            assert(line.find(mode == 3 ? "dma=4096 " : "dma=6144 ") != string::npos);
            assert(line.find("frames=0 ") == string::npos);
        }
    }
    request(post + "1" + auth, 204);
    audioSelect();
    request(get, 200);
    assert(web.output.find("mode=1 state=4") != string::npos);
    request(post + "2" + auth, 204);
    now += 300;
    streamSocket = {};
    audioLoop();
    audioLoop();
    streamSocket.input = "HTTP/1.1 404 Error\r\n\r\n";
    audioLoop();
    assert(activeStreamTest() == StreamTest::Off && playback == Playback::Retry);
    request(get, 200);
    assert(web.output.find("mode=2 state=5") != string::npos);
    audioSelect();
}

namespace ssd1315 {
unsigned writes;
uint8_t screen[8][21];
uint8_t begin() {
    memset(screen, ' ', sizeof(screen));
    return 0x3c;
}
bool write(uint8_t page, uint8_t group, const uint8_t *cells) {
    assert(page < 8 && group < (cells[0] == ClockGlyph ? 7 : 6));
    memcpy(screen[page] + group * 3, cells, 3);
    ++writes;
    return true;
}
}

void displayTests() {
    using namespace ssd1315;
    displayBegin();
    displaySetup("A2B3C4D5E6F7");
    assert(!memcmp(screen[4], "A2B3C4D5E6F7", 12));
    assert(!memcmp(screen[6], "http://192.168.4.1", 18));
    displaySetup(nullptr);
    for (auto &row : screen) for (auto c : row) assert(c == ' ');
    auto refresh = [] {
        now += 150;
        for (unsigned i = 0; i < 57; ++i) {
            unsigned before = writes;
            displayLoop();
            assert(writes - before <= 1);
        }
        for (unsigned i = 0; i < 8; i += 2) assert(!memcmp(screen[i], screen[i + 1], 21));
    };
    displayAddress();
    refresh();
    assert(!memcmp(screen[2], "radio.local", 11));
    assert(!memcmp(screen[4], "192.168.1.2", 11));
    now += 4500;
    setenv("TZ", "Europe/Berlin", 1);
    tzset();
    playback = Playback::Playing;
    muted = english = false;
    adjustVolume(30 - volumeLevel());
    stationCount = stationNumber = 1;
    strcpy(station.name, "Rádio äöüß");
    strcpy(title, "Band - Song");
    refresh();
    auto checkClock = [](const char *text) {
        for (int page = 4; page < 8; ++page) {
            assert(screen[page][0] == ClockGlyph && screen[page][1] == ' ');
            assert(screen[page][18] == ClockGlyph && screen[page][19] == ' ');
            for (int i = 0; i < 5; ++i) {
                assert(screen[page][3 + i * 3] == ClockGlyph);
                assert(screen[page][4 + i * 3] == text[i]);
            }
        }
    };
    // Text occupies the middle 14 scanlines of each 16-pixel cell.
    static_assert(sizeof(font) == 102 * 12);
    for (const auto &glyph : font) {
        for (unsigned x = 0; x < 6; ++x) {
            assert(!(glyph[0][x] & 1));
            assert(!(glyph[1][x] & 0x80));
        }
    }
    // Check the page order and the full set of large clock glyphs.
    static_assert(sizeof(clockFont) == 864);
    const char glyphs[] = "0123456789:-";
    for (unsigned i = 0; i < 12; ++i) {
        uint8_t pixels[4][18];
        for (unsigned page = 0; page < 4; ++page)
            clockPixels(pixels[page], glyphs[i], page + 4);
        assert(!memcmp(pixels, clockFont[i], sizeof(pixels)));
        for (unsigned prev = 0; prev < i; ++prev)
            assert(memcmp(pixels, clockFont[prev], sizeof(pixels)));
    }
    checkClock("--:--");
    assert(!memcmp(screen[2], "-30 dB          W8", 18));
    simulatedTime = 1774745999;
    refresh();
    checkClock("01:59");
    ++simulatedTime;
    refresh();
    checkClock("03:00");
    showTitles = true;
    simulatedTime = 1792889999;
    refresh();
    assert(!memcmp(screen[2] + 8, "02:59", 5));
    ++simulatedTime;
    muted = true;
    playback = Playback::Buffering;
    refresh();
    assert(!memcmp(screen[2], "Stumm   02:00   W8", 18));
    assert(!memcmp(screen[4], "Laden", 5));
    muted = false;
    playback = Playback::Playing;
    showTitles = true;
    refresh();
    assert(!memcmp(screen[0], "R?dio ", 6) && screen[0][6] == 130 && screen[0][9] == 133);
    assert(!memcmp(screen[4], "Band ", 5) && !memcmp(screen[6], "Song ", 5));
    const auto previous = writes;
    refresh();
    assert(writes == previous);
    strcpy(title, "Band - Son");
    refresh();
    assert(screen[6][3] == ' ' && writes == previous + 2);
    showTitles = false;
    refresh();
    checkClock("02:00");
    const unsigned beforeMinute = writes;
    simulatedTime += 60;
    refresh();
    checkClock("02:01");
    assert(writes == beforeMinute + 4);
    showTitles = true;
    strcpy(title, "1234567890123456789 - abcdefghijklmnopqrs");
    refresh();
    assert(!memcmp(screen[4], "123456789012345678", 18));
    assert(!memcmp(screen[6], "abcdefghijklmnopqr", 18));
}

void startupTests() {
    for (pressed = 0; pressed < 16; ++pressed) {
        const StartMode expected = pressed == 3 ? StartMode::Portal : StartMode::Normal;
        assert(buttonsBegin() == expected);
    }
    pressed = 0;
    now = 0;
}

int main(int argc, char **argv) {
    if (argc == 2) {
        auto image = fopen(argv[1], "rb");
        assert(image && fread(ESP.flash.data(), 1, ESP.flash.size(), image) == ESP.flash.size());
        assert(fgetc(image) == EOF);
        fclose(image);
        stationsBegin();
        assert(storageOK && listState != ListState::Damaged);
        printf("Migrated image: stations=%u selected=%u backup=%d english=%d\n",
               stationCount, stationNumber, listState == ListState::Backup, english);
        ESP.flash.fill(255);
        stationsBegin();
    }
    gainTests();
    clockTests();
    fifoTests();
    startupTests();
    receptionTests();
    storageTests();
    titleTests();
    dnsTests();
    channelTests();
    audioTests();
    rawStreamTests();
    localTest();
    streamTests();
    displayTests();
    puts("Storage, HTTP and playback recovery tests passed.");
}

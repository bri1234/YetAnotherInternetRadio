// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#define F(s) s
#define PROGMEM
#define PSTR(s) s
#define snprintf_P snprintf
#define memcpy_P memcpy
#define strncpy_P strncpy
using PGM_P = const char *;
#define pgm_read_word(p) (*(p))
using __FlashStringHelper = char;
inline constexpr int D5 = 0, D6 = 1, D7 = 2, INPUT_PULLUP = 0;
inline unsigned pressed;
inline void pinMode(int, int) {}
inline int digitalRead(int pin) { return !(pressed & (1U << pin)); }
inline uint32_t now;
inline uint32_t micros() { return now * 1000; }
inline bool dmaLow;
inline bool i2s_is_empty() { return dmaLow; }
inline uint32_t millis() {
    return now;
}
inline void delay(uint32_t ms) { now += ms; }
inline void yield() {}
inline const uint8_t page[] = {42};

struct File {
    std::string *data = nullptr;
    size_t pos = 0;
    operator bool() const {
        return data;
    }
    void close() {
        data = nullptr;
    }
    size_t position() const {
        return pos;
    }
    bool seek(size_t p) {
        pos = p;
        return p <= size();
    }
    size_t size() const {
        return data->size();
    }
    int read() {
        return pos == size() ? -1 : uint8_t((*data)[pos++]);
    }
    int read(uint8_t *dst, size_t n) {
        n = std::min(n, size() - pos);
        memcpy(dst, data->data() + pos, n);
        pos += n;
        return n;
    }
    size_t write(const uint8_t *src, size_t n) {
        data->append(reinterpret_cast<const char *>(src), n);
        pos += n;
        return n;
    }
};
using LittleFSConfig = bool;
struct FakeFS {
    std::map<std::string, std::string> files;
    bool mount = false, failInstall = false, corrupt = false;
    int formats = 0, attempts = 0, failures = 0;
    bool formatOK = true;
    bool setConfig(bool automatic) {
        assert(!automatic);
        return true;
    }
    bool begin() {
        ++attempts;
        if (failures > 0) {
            --failures;
            return false;
        }
        return mount;
    }
    bool format() {
        ++formats;
        if (!formatOK) {
            return false;
        }
        files.clear();
        return mount = true;
    }
    bool exists(const char *p) {
        return files.count(p);
    }
    File open(const char *p, const char *mode) {
        if (*mode == 'w')
            files[p].clear();
        else if (!exists(p))
            return {};
        else if (corrupt && !strcmp(p, "/incoming.tmp"))
            files[p][0] ^= 1;
        return {&files[p]};
    }
    bool rename(const char *a, const char *b) {
        if (!exists(a) || (failInstall && !strcmp(a, "/incoming.tmp")))
            return false;
        files[b] = files[a];
        files.erase(a);
        return true;
    }
};
inline FakeFS LittleFS;

struct MockAddress {};
struct IPAddress {
    MockAddress addr;
    operator const MockAddress *() const { return &addr; }
};
constexpr int WIFI_NONE_SLEEP = 0;
struct FakeWifi {
    int getSleepMode() { return WIFI_NONE_SLEEP; }
    int RSSI() { return -55; }
    bool hostByName(const char *, IPAddress &, int) {
        return true;
    }
};
inline FakeWifi WiFi;
struct FakeESP {
    unsigned heap = 30000;
    unsigned getFreeHeap() {
        return heap;
    }
    unsigned getMaxFreeBlockSize() {
        return heap;
    }
};
inline FakeESP ESP;

struct Connection {
    std::string input, output;
    bool live = true;
};
inline Connection web, streamSocket;
inline bool pending;
struct WiFiClient {
    Connection *socket = nullptr;
    virtual ~WiFiClient() = default;
    operator bool() const {
        return connected();
    }
    void setTimeout(int) {}
    bool connect(IPAddress, int) {
        socket = &streamSocket;
        return true;
    }
    bool connect(const char *, int) {
        return connect(IPAddress{}, 0);
    }
    bool connected() const {
        return socket && socket->live;
    }
    int available() {
        return socket ? socket->input.size() : 0;
    }
    int availableForWrite() {
        return 1024;
    }
    int read(uint8_t *dst, size_t n) {
        auto &s = socket->input;
        n = std::min(n, s.size());
        memcpy(dst, s.data(), n);
        s.erase(0, n);
        return n;
    }
    template <class T> size_t write(const T *s, size_t n) {
        socket->output.append(reinterpret_cast<const char *>(s), n);
        return n;
    }
    size_t write_P(const char *s, size_t n) {
        return write(s, n);
    }
    size_t print(const char *s) {
        return write(s, strlen(s));
    }
    void stop(int) {
        if (socket)
            socket->live = false;
    }
};
struct WiFiServer {
    explicit WiFiServer(int) {}
    void begin(int, int) {}
    void stop() {}
    WiFiClient accept() {
        WiFiClient c;
        if (pending)
            c.socket = &web;
        pending = false;
        return c;
    }
};
// The decoder and DMA are stand-ins. Only a synthetic sync word succeeds.
using mad_fixed_t = int32_t;
struct mad_frame {
    mad_fixed_t (*sbsample)[36][32], (*overlap)[32][18], *xr_raw;
    struct {
        int samplerate;
    } header;
};
struct mad_synth {
    struct {
        unsigned length, channels;
        int16_t samples[2][32];
    } pcm;
};
struct mad_stream {
    const uint8_t *next_frame;
    int error;
};
inline void mad_stream_init(mad_stream *) {}
inline void mad_synth_init(mad_synth *s) {
    *s = {};
}
inline void mad_frame_init(mad_frame *) {}
inline void mad_stream_buffer(mad_stream *s, const uint8_t *p, size_t) {
    s->next_frame = p;
}
inline int mad_frame_decode(mad_frame *f, mad_stream *s) {
    dmaLow = true;
    now += 11;
    f->header.samplerate = 44100;
    s->next_frame += 384;
    return 0;
}
#define MAD_NSBSAMPLES(h) 1
inline void mad_synth_frame_onens(mad_synth *s, mad_frame *, unsigned) {
    s->pcm.length = 1;
}
alignas(8) inline uint8_t MMU_SEC_HEAP[18432];
#define MMU_SEC_HEAP_SIZE sizeof(MMU_SEC_HEAP)
inline uint32_t radioDmaWords;
inline volatile uint32_t radioDmaEmpty;
struct AudioOutputI2S {
    static inline int rate;
    static inline bool (*acceptSample)(int16_t *);
    void stop() {}
    bool begin() {
        return true;
    }
    void SetRate(int hz) {
        rate = hz;
    }
    bool ConsumeSample(int16_t *pair) {
        return !acceptSample || acceptSample(pair);
    }
};

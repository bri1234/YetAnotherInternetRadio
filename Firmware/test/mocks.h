// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <array>
#include <memory>
#include <string>

#define F(s) s
#define PROGMEM
#define PSTR(s) s
#define snprintf_P snprintf
#define memcpy_P memcpy
#define strncpy_P strncpy
#define strcpy_P strcpy
inline void radioReport(const char *, ...) {}
#define strncmp_P strncmp
#define strcasecmp_P strcasecmp
#define strncasecmp_P strncasecmp
using PGM_P = const char *;
#define pgm_read_word(p) (*(p))
using __FlashStringHelper = char;
inline constexpr int D5 = 0, D6 = 1, D7 = 2, D3 = 3, INPUT_PULLUP = 0;
inline unsigned pressed;
inline void pinMode(int, int) {}
inline int digitalRead(int pin) { return !(pressed & (1U << pin)); }
inline uint32_t now;
inline uint32_t micros() { return now * 1000; }
inline bool dmaLow;
inline float i2s_get_real_rate() { return 44100; }
inline bool i2s_is_empty() { return dmaLow; }
inline uint32_t millis() {
    return now;
}
inline void delay(uint32_t ms) { now += ms; }
inline void yield() {}
inline const uint8_t page[] = {42}, setupPage[] = {43};

struct MockAddress {};
constexpr int WIFI_NONE_SLEEP = 0;
constexpr int WL_CONNECTED = 3;
struct FakeWifi {
    int status() { return WL_CONNECTED; }
    std::array<uint8_t, 4> localIP() { return {192, 168, 1, 2}; }
    int getSleepMode() { return WIFI_NONE_SLEEP; }
    int RSSI() { return -55; }
};
inline FakeWifi WiFi;
struct FakeESP {
    static constexpr unsigned base = 0x210000, slot = 6 * 4096;
    std::array<uint8_t, 14 * 4096> flash;
    bool failRead = false, corrupt = false, failHeader = false, failErase = false;
    FakeESP() { flash.fill(255); }
    unsigned getFlashChipRealSize() { return 0x400000; }
    bool flashEraseSector(uint32_t sector) {
        size_t pos = sector * 4096 - base;
        assert(pos <= flash.size() - 4096);
        if (failErase) return false;
        memset(&flash[pos], 255, 4096);
        return true;
    }
    bool flashRead(uint32_t addr, void *dst, size_t n) {
        assert(!(addr % 4) && addr >= base && addr - base <= flash.size() - n);
        if (failRead) return false;
        memcpy(dst, &flash[addr - base], n);
        return true;
    }
    bool flashWrite(uint32_t addr, const void *data, size_t n) {
        assert(!(addr % 4) && !(n % 4) && !(uintptr_t(data) % 4));
        assert(addr >= base && addr - base <= flash.size() - n);
        if (failHeader && (addr == base || addr == base + slot)) return false;
        for (size_t i = 0; i < n; ++i) {
            uint8_t &v = flash[addr - base + i];
            assert(v == 255);
            v = static_cast<const uint8_t *>(data)[i];
        }
        if (corrupt) flash[addr - base] ^= 1;
        return true;
    }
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
// The decoder and DMA are stand-ins. Only a synthetic sync word succeeds.
constexpr size_t MAD_BUFFER_GUARD = 8, MAD_BUFFER_INPUT = 1536;
using mad_fixed_t = int32_t;
struct mad_granule {
    mad_fixed_t sb[18][32];
};
struct mad_frame {
    mad_granule (*sbsample)[2];
    mad_fixed_t (*overlap)[32][18], *xr_raw;
    struct {
        int samplerate;
    } header;
};
using mad_filter = mad_fixed_t[2][2][16][8];
struct mad_synth {
    mad_filter *left, *right;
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
#define MAD_NCHANNELS(h) 2
#define MAD_NSBSAMPLES(h) 1
inline void mad_synth_frame_onens(mad_synth *s, mad_frame *, unsigned) {
    s->pcm.channels = 2;
    s->pcm.length = 32;
}
alignas(8) inline uint8_t MMU_SEC_HEAP[20480];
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
inline unsigned mockDmaRoom = 32;
extern "C" inline unsigned radioDmaWriteSpan(uint32_t **dest) {
    static uint32_t words[32];
    *dest = words;
    return mockDmaRoom;
}
extern "C" inline void radioDmaCommit(unsigned count) {
    assert(count <= mockDmaRoom);
}

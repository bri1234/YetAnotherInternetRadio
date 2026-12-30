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

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/// FIFO for compressed MP3 bytes backed by caller-owned memory.
class Mp3Ring {
    uint8_t *data = nullptr;
    size_t head = 0, used = 0, limit = 0;

public:
    /// Attach a buffer of the given capacity and discard the current contents.
    void begin(uint8_t *buf, size_t capacity) {
        data = buf;
        limit = capacity;
        clear();
    }

    /// Discard all buffered bytes while keeping the attached memory.
    void clear() {
        head = used = 0;
    }

    /// Return the number of bytes waiting for the decoder.
    size_t size() const {
        return used;
    }

    /// Return the total capacity of the attached buffer.
    size_t capacity() const {
        return limit;
    }

    /// Reserve the contiguous free tail for a direct socket read.
    uint8_t *writeSpan(size_t &count) {
        size_t tail = head + used;
        if (tail >= limit) tail -= limit;
        if (count > limit - used) count = limit - used;
        if (count > limit - tail) count = limit - tail;
        return data + tail;
    }

    void commit(size_t count) {
        used += count;
    }

    /// Append one byte. The caller must ensure there is free space.
    void put(uint8_t b) {
        size_t pos = head + used++;
        data[pos < limit ? pos : pos - limit] = b;
    }

    /// Copy queued bytes without consuming them. The count must be at most size().
    void peek(uint8_t *dest, size_t count) const {
        size_t first = count < limit - head ? count : limit - head;
        memcpy(dest, data + head, first);
        if (count > first) {
            memcpy(dest + first, data, count - first);
        }
    }

    /// Consume queued bytes. The count must be at most size().
    void drop(size_t count) {
        head += count;
        if (head >= limit) {
            head -= limit;
        }
        used -= count;
    }
};

/// Strip HTTP chunk framing and ICY metadata from the MP3 payload.
class StreamBody {
    /// States for reading HTTP chunk sizes, payload and delimiters.
    enum class Chunk {
        Plain,
        Size,
        Extension,
        Data,
        CR,
        LF
    };
    Chunk state = Chunk::Plain;
    uint32_t left = 0, interval = 0, audio = 0;
    uint16_t meta = 0, used = 0;
    char text[224];

public:
    uint32_t metadataBlocks = 0, metadataBytes = 0;

    /// Select the transfer framing and reset the counters for a new response.
    void begin(bool chunked, uint32_t metaint) {
        state = chunked ? Chunk::Size : Chunk::Plain;
        left = used = meta = 0;
        audio = interval = metaint;
        metadataBlocks = metadataBytes = 0;
    }

    // Direct TCP-to-ring reads must stop before each ICY length byte.
    size_t directBytes(size_t limit) const {
        if (state != Chunk::Plain) return 0;
        return interval && audio < limit ? audio : limit;
    }

    void commitAudio(size_t count) {
        if (interval) audio -= count;
    }

    size_t parserBytes(size_t limit) const {
        if (state != Chunk::Plain) return limit;
        const size_t remaining = meta ? meta : 1;
        return remaining < limit ? remaining : limit;
    }

    /// Parse one byte. The ring must have space for any audio byte.
    /// Return false on invalid framing or a final chunk.
    bool feed(uint8_t b, Mp3Ring &ring, char (&title)[161]) {
        switch (state) {
        case Chunk::Size:
            if (b == ';' || b == '\r') {
                state = Chunk::Extension;
                return true;
            }
            if (b >= '0' && b <= '9') {
                b -= '0';
            } else if ((b | 32) >= 'a' && (b | 32) <= 'f') {
                b = (b | 32) - 'a' + 10;
            } else {
                return false;
            }
            if (left > 0x0fffffff) {
                return false;
            }
            left = left * 16 + b;
            return true;
        case Chunk::Extension:
            if (b == '\n') {
                state = Chunk::Data;
                return left > 0;
            }
            return true;
        case Chunk::Data:
            if (!--left) {
                state = Chunk::CR;
            }
            break;
        case Chunk::CR:
            state = Chunk::LF;
            return b == '\r';
        case Chunk::LF:
            state = Chunk::Size;
            return b == '\n';
        case Chunk::Plain:
            break;
        }
        if (!interval || audio) {
            ring.put(b);
            commitAudio(1);
        } else if (!meta) {
            ++metadataBlocks;
            ++metadataBytes;
            meta = uint16_t(b) * 16;
            used = 0;
            if (!meta) {
                audio = interval;
            }
        } else {
            ++metadataBytes;
            if (used < sizeof(text) - 1) {
                text[used++] = b;
            }
            if (!--meta) {
                text[used] = 0;
                char *start = strstr(text, "StreamTitle='");
                if (start) {
                    start += 13;
                    char *end = strstr(start, "';");
                    if (end) {
                        *end = 0;
                    }
                    size_t n = strnlen(start, sizeof(title) - 1);
                    while (n && (uint8_t(start[n]) & 0xc0) == 0x80) {
                        --n;
                    }
                    memcpy(title, start, n);
                    title[n] = 0;
                }
                audio = interval;
            }
        }
        return true;
    }
};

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
#include <stdint.h>

/// Progress is measured independently of socket activity and ring refills.
struct StreamProgress {
    uint32_t started = 0;
    bool decoded = false;

    void begin(uint32_t now) {
        started = now;
        decoded = false;
    }

    void frame(uint32_t now) {
        started = now;
        decoded = true;
    }

    bool expired(uint32_t now, bool headers) const {
        return now - started >= (headers || decoded ? 10000U : 15000U);
    }
};

struct RetryDelay {
    uint32_t delayMs = 5000;

    uint32_t next() {
        uint32_t current = delayMs;
        delayMs = current >= 30000 ? 60000 : current * 2;
        return current;
    }

    void reset() {
        delayMs = 5000;
    }
};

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

#include <Arduino.h>
#include "stations.h"

/// Select the German or English flash-resident label.
#define TR(de, en) (english ? F(en) : F(de))
/// Probe both OLED addresses and initialize the display at 200 kHz.
void displayBegin();

/// Show up to four lines immediately during startup and Wi-Fi setup.
void displayMessage(const String &a, const String &b = "", const String &c = "",
                    const String &d = "");
/// Show the hostname and IP address for 4.5 seconds.
void displayAddress();

/// Refresh the screen in small transfers so audio can run between them.
void displayLoop();

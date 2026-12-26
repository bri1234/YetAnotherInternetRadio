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

/// Probe both SSD1315 addresses and clear the panel before playback.
void displayBegin();

/// Show the temporary AP key during setup. Pass nullptr to erase it.
void displaySetup(const char *code);

/// Show the hostname and IP address for 4.5 seconds.
void displayAddress();

/// Send at most one small OLED update per audio loop.
void displayLoop();

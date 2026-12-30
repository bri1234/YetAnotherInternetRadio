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
#include <lwip/apps/mdns.h>
#include "memory_monitor.h"
#include <TZ.h>
#include "network.h"
#include "display.h"
#include "webserver.h"
#include "setup_portal.h"

uint32_t wifiDrops;

time_t radioTime() {
    const time_t now = time(nullptr);
    return now >= 1577836800 ? now : 0;
}

namespace {
IPAddress current;
struct netif *mdnsInterface;
bool serving;

void startResponder() {
    for (auto *iface = netif_list; iface; iface = iface->next) {
        if (!netif_is_up(iface) || netif_ip4_addr(iface)->addr != uint32_t(current)) continue;
        if (mdns_resp_add_netif(iface, "radio", 120) == ERR_OK) {
            mdnsInterface = iface;
            mdns_resp_add_service(iface, "Radio", "_http", DNSSD_PROTO_TCP, 80, 120, nullptr, nullptr);
        }
        break;
    }
}

/// Check for both Wi-Fi association and an assigned local IP address.
bool online() {
    return WiFi.status() == WL_CONNECTED && WiFi.localIP().isSet();
}

} // namespace

void networkBegin(StartMode mode) {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.hostname("radio");
    station_config saved{};
    if (!wifi_station_get_config_default(&saved)) {
        radioReport(PSTR("Cannot read Wi-Fi settings\n"));
        return;
    }
    if (mode == StartMode::Portal || !saved.ssid[0]) {
        const bool changed = setupPortal(saved.ssid[0] != 0);
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
        if (!changed && saved.ssid[0]) wifi_station_set_config_current(&saved);
        if (!changed && !saved.ssid[0]) {
            ESP.restart();
            return;
        }
    }
    mdns_resp_init();
    if (!online()) WiFi.begin();
    WiFi.setAutoReconnect(true);
}

bool networkReady() {
    return current.isSet() && WiFi.status() == WL_CONNECTED;
}

void wifiLoop() {
    static uint32_t checked, retried;
    static uint8_t attempts;
    if (millis() - checked < 1000) {
        return;
    }
    checked = millis();
    IPAddress next = online() ? WiFi.localIP() : IPAddress();
    if (current != next) {
        if (mdnsInterface) {
            mdns_resp_remove_netif(mdnsInterface);
            mdnsInterface = nullptr;
        }
        webEnd();
        serving = false;
        if (current.isSet() && !next.isSet()) {
            ++wifiDrops;
        }
        attempts = 0;
        current = next;
        if (current.isSet()) {
            WiFi.setSleepMode(WIFI_NONE_SLEEP);
            radioReport(PSTR("wifi ip=%u.%u.%u.%u\n"), current[0], current[1], current[2], current[3]);
            displayAddress();
            // Keep UTC timestamps and use Berlin rules for localtime_r.
            configTime(TZ_Europe_Berlin, "pool.ntp.org", "time.cloudflare.com");
        }
    }
    if (!current.isSet()) {
        if (millis() - retried >= 15000) {
            retried = millis();
            if (++attempts >= 8) {
                attempts = 0;
                WiFi.begin(); // Reinitialize station mode with saved credentials.
            } else {
                WiFi.reconnect();
            }
        }
    } else {
        if (!serving) serving = webBegin(uint32_t(current));
        if (serving && !mdnsInterface) startResponder();
    }
}

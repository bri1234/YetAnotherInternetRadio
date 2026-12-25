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

#include "playback_mode.h"
#include <ESP8266WiFi.h>
#if RADIO_AUDIO_ONLY
#include <lwip/apps/mdns.h>
#include "memory_monitor.h"
#else
#include <ESP8266mDNS.h>
#include <WiFiManager.h>
#include <time.h>
#endif
#include "network.h"
#include "display.h"
#include "webserver.h"

uint32_t wifiDrops;

namespace {
IPAddress current;
#if RADIO_AUDIO_ONLY
// The lwIP responder runs from UDP callbacks and timers. It uses the fixed
// packet pools and has no HTTP service to advertise in this profile.
struct netif *mdnsInterface;

void startResponder() {
    for (auto *iface = netif_list; iface; iface = iface->next) {
        if (!netif_is_up(iface) || netif_ip4_addr(iface)->addr != uint32_t(current)) continue;
        if (mdns_resp_add_netif(iface, "radio", 120) == ERR_OK) mdnsInterface = iface;
        break;
    }
}
#else
bool mdns;
#endif

/// Check for both Wi-Fi association and an assigned local IP address.
bool online() {
    return WiFi.status() == WL_CONNECTED && WiFi.localIP().isSet();
}

/// Start the password-protected setup portal and wait for Wi-Fi configuration.
#if !RADIO_AUDIO_ONLY
bool setupPortal() {
    WiFiManager manager;
    manager.setDebugOutput(false);
    manager.setTitle("Internet Radio");
    String localization;
    if (!english) {
        localization = F(R"html(<script>
// Translate the portal controls and status messages while preserving network names.
addEventListener("DOMContentLoaded", () => {
  const text = {
    "Configure WiFi": "WLAN einrichten",
    "Password": "Passwort",
    "Show Password": "Passwort anzeigen",
    "Save": "Speichern",
    "Refresh": "Aktualisieren",
    "Back": "Zurück",
    "No AP set": "Kein WLAN gespeichert",
    "Not connected": "Keine Verbindung",
    "Authentication failure": "Anmeldung fehlgeschlagen",
    "AP not found": "WLAN nicht gefunden",
    "Saving Credentials": "WLAN wird gespeichert",
    "Trying to connect ESP to network.": "Verbinde das Radio.",
    "If it fails reconnect to AP to try again": "Bei Fehler erneut mit Radio-Setup verbinden."
  };
  for (const element of document.querySelectorAll("button,label,.msg,.msg strong")) {
    for (const node of element.childNodes) {
      if (node.nodeType === 3 && text[node.data.trim()]) {
        node.data = text[node.data.trim()];
      }
    }
  }
});
</script>)html");
        manager.setCustomHeadElement(localization.c_str());
    }
    manager.setRestorePersistent(false);
    manager.setShowPassword(false);
    manager.setShowInfoUpdate(false);
    manager.setShowStaticFields(false);
    manager.setShowDnsFields(false);
    manager.setHostname("radio");
    const char *menu[] = {"wifi"};
    manager.setMenu(menu, 1);
    // Block the OTA and erase routes that WiFiManager registers behind the hidden menu.
    manager.setWebServerCallback([&manager]() {
        manager.server->addHook([](const String &, const String &url, WiFiClient *, auto) {
            if (url == F("/u") || url == F("/update") || url == F("/erase")) {
                return ESP8266WebServer::CLIENT_MUST_STOP;
            }
            return ESP8266WebServer::CLIENT_REQUEST_CAN_CONTINUE;
        });
    });
    char password[13] = {};
    for (int i = 0; i < 12; i++) {
        password[i] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[ESP.random() & 31];
    }
    displayMessage(TR("WLAN einrichten", "Wi-Fi setup"), F("Radio-Setup"), password,
                   F("http://192.168.4.1"));
    return manager.startConfigPortal("Radio-Setup", password) && online();
}
#endif
} // namespace

void networkBegin(StartMode mode) {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.hostname("radio");
#if !RADIO_AUDIO_ONLY
    station_config saved{};
    wifi_station_get_config_default(&saved);
    bool configured = false;
    if (mode == StartMode::Portal || !saved.ssid[0]) {
        configured = setupPortal();
        WiFi.softAPdisconnect(true);
        WiFi.mode(WIFI_STA);
    }
    WiFi.persistent(false);
    if (!configured && saved.ssid[0]) {
        if (mode != StartMode::Normal) {
            wifi_station_set_config(&saved);
        }
        WiFi.begin();
    } else if (!configured) {
        ESP.restart();
    }
#else
    mdns_resp_init();
    WiFi.begin();
#endif
    WiFi.setAutoReconnect(true);
}

bool networkReady() {
    return current.isSet() && WiFi.status() == WL_CONNECTED;
}

void wifiLoop() {
    static uint32_t checked, retried;
    static uint8_t attempts;
#if !RADIO_AUDIO_ONLY
    if (mdns) {
        MDNS.update();
    }
#endif
    if (millis() - checked < 1000) {
        return;
    }
    checked = millis();
    IPAddress next = online() ? WiFi.localIP() : IPAddress();
    if (current != next) {
#if RADIO_AUDIO_ONLY
        if (mdnsInterface) {
            mdns_resp_remove_netif(mdnsInterface);
            mdnsInterface = nullptr;
        }
#else
        if (mdns) {
            MDNS.close();
        }
        mdns = false;
        webEnd();
#endif
        if (current.isSet() && !next.isSet()) {
            ++wifiDrops;
        }
        attempts = 0;
        current = next;
        if (current.isSet()) {
            WiFi.setSleepMode(WIFI_NONE_SLEEP);
#if RADIO_AUDIO_ONLY
            radioReport(PSTR("wifi ip=%u.%u.%u.%u\n"), current[0], current[1], current[2], current[3]);
#else
            webBegin();
            displayAddress();
            configTime(0, 0, "pool.ntp.org", "time.cloudflare.com");
#endif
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
#if RADIO_AUDIO_ONLY
    } else if (!mdnsInterface) {
        startResponder();
#else
    } else if (!mdns && MDNS.begin("radio")) {
        MDNS.addService("http", "tcp", 80);
        mdns = true;
#endif
    }
}

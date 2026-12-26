// SPDX-License-Identifier: GPL-3.0-only
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <lwip/udp.h>
#include "playback_mode.h"
#include "setup_portal.h"
#include "webserver.h"
#include "memory_monitor.h"
#if RADIO_AUDIO_ONLY
#include <U8x8lib.h>
#else
#include "display.h"
#endif

namespace {
WifiSetup *portal;

// Keep only displayable SSIDs. SDK scan results expire when the callback returns.
void scanned(void *result, STATUS status) {
    if (!portal || portal->state != WifiSetup::Scanning) return;
    auto *item = status == OK ? static_cast<bss_info *>(result) : nullptr;
    for (; item && portal->count < 7; item = STAILQ_NEXT(item, next)) {
        size_t n = item->ssid_len;
        if (!n || n > 32 || memchr(item->ssid, 0, n) ||
            memchr(item->ssid, '\n', n) || memchr(item->ssid, '\r', n)) continue;
        char *name = portal->networks[portal->count];
        memcpy(name, item->ssid, n);
        name[n] = 0;
        bool known = false;
        for (unsigned i = 0; i < portal->count; ++i)
            if (!strcmp(name, portal->networks[i])) known = true;
        if (!known) ++portal->count;
    }
    portal->state = WifiSetup::Ready;
}

// Local captive DNS, restricted to the setup AP. One ordinary IN/A question.
void dns(void *, udp_pcb *pcb, pbuf *p, const ip_addr_t *from, uint16_t port) {
    uint8_t bytes[288];
    ip_addr_t source = *from;
    const unsigned size = p->tot_len;
    bool valid = size >= 17 && size <= sizeof(bytes) - 16 &&
                 pbuf_copy_partial(p, bytes, size, 0) == size;
    pbuf_free(p);
    if (!valid || (bytes[2] & 0xf8) || bytes[4] || bytes[5] != 1) return;
    unsigned n = 12;
    while (n < size && bytes[n]) {
        if (bytes[n] > 63) return;
        n += 1 + bytes[n];
    }
    if (n + 5 > size || bytes[n + 3] || bytes[n + 4] != 1) return;
    const bool answer = !bytes[n + 1] && bytes[n + 2] == 1;
    n += 5;
    bytes[2] = 0x84;
    bytes[3] = 0;
    memset(bytes + 6, 0, 6);
    if (answer) {
        bytes[7] = 1;
        const uint8_t record[] = {0xc0,12, 0,1, 0,1, 0,0,0,0, 0,4};
        memcpy(bytes + n, record, sizeof(record));
        n += sizeof(record);
        memcpy(bytes + n, &pcb->local_ip, 4);
        n += 4;
    }
    pbuf *out = pbuf_alloc(PBUF_TRANSPORT, n, PBUF_RAM);
    if (out) {
        if (pbuf_take(out, bytes, n) == ERR_OK) udp_sendto(pcb, out, &source, port);
        pbuf_free(out);
    }
}

// The display password is for the temporary AP only. Never log the home key.
void showSetup(const char *code) {
#if RADIO_AUDIO_ONLY
    U8X8_SSD1315_128X64_NONAME_SW_I2C panel(D1, D2);
    for (uint8_t addr : {0x3c, 0x3d}) {
        panel.setI2CAddress(addr << 1);
        panel.begin();
        panel.clearDisplay();
        if (!code) {
            panel.setPowerSave(1);
            continue;
        }
        panel.setFont(u8x8_font_chroma48medium8_r);
        panel.drawString(0, 0, "Radio-Setup");
        panel.drawString(0, 2, code);
        panel.drawString(0, 5, "192.168.4.1");
    }
#else
    if (code) displayMessage(TR("WLAN einrichten", "Wi-Fi setup"), F("Radio-Setup"), code,
                             F("http://192.168.4.1"));
    else displayMessage("");
#endif
    if (code) radioReport(PSTR("Radio-Setup AP key=%s http://192.168.4.1/\n"), code);
}
} // namespace

bool setupPortal(bool hasSavedNetwork) {
    char code[13] = {};
    for (unsigned i = 0; i < 12; ++i)
        code[i] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"[ESP.random() & 31];
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    if (!WiFi.softAP("Radio-Setup", code)) return false;
    ip_addr_t ap{};
    ip4_addr_set_u32(ip_2_ip4(&ap), uint32_t(WiFi.softAPIP()));
    portal = webBeginSetup(ip4_addr_get_u32(ip_2_ip4(&ap)));
    if (!portal) return false;
    udp_pcb *resolver = udp_new();
    if (resolver && udp_bind(resolver, &ap, 53) == ERR_OK) udp_recv(resolver, dns, nullptr);
    showSetup(code);
    uint32_t started = millis(), changed = started;
    WifiSetup::State previous = WifiSetup::Idle;
    bool saved = false;
    while (true) {
        webserverLoop();
        auto &s = *portal;
        if (previous != s.state) {
            previous = s.state;
            changed = millis();
        }
        const uint32_t elapsed = millis() - changed;
        if (s.state == WifiSetup::Scan) {
            s.state = WifiSetup::Scanning;
            s.count = 0;
            if (!wifi_station_scan(nullptr, scanned)) s.state = WifiSetup::Ready;
        } else if (s.state == WifiSetup::Scanning && elapsed > 10000) {
            s.state = WifiSetup::Ready;
        } else if (s.state == WifiSetup::Pending && elapsed >= 500) {
            // WiFi.persistent(false) keeps failed attempts out of flash.
            WiFi.begin(s.ssid, s.password);
            memset(s.password, 0, sizeof(s.password));
            s.state = WifiSetup::Connecting;
        } else if (s.state == WifiSetup::Connecting) {
            if (WiFi.status() == WL_CONNECTED && WiFi.localIP().isSet()) {
                station_config config{};
                saved = wifi_station_get_config(&config) &&
                        !strncmp((const char *)config.ssid, s.ssid, sizeof(config.ssid)) &&
                        wifi_station_set_config(&config);
                s.state = saved ? WifiSetup::Saved : WifiSetup::Failed;
            } else if (elapsed >= 20000) {
                WiFi.disconnect(false, false);
                s.state = WifiSetup::Failed;
            }
        } else if (s.state == WifiSetup::Saved && elapsed >= 5000) {
            break;
        }
        if (!saved && hasSavedNetwork && millis() - started > 300000) break;
        delay(1);
    }
    if (resolver) udp_remove(resolver);
    portal = nullptr;
    webEnd();
    showSetup(nullptr);
    return saved;
}

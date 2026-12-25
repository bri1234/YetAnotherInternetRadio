// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <lwip/tcp.h>
#include "stream.h"
#include "playback_mode.h"

// One outgoing HTTP connection. The ESP8266 NO_SYS callbacks and the main
// loop run cooperatively. Never yield, parse HTTP or stop playback in a callback.
class StreamTcp {
    tcp_pcb *pcb = nullptr;
    // The peer can send at most one advertised window without credit.
    // Copy out of PBUF_RAM immediately, even when the decoder ring is full.
    uint8_t storage[TCP_WND];
    Mp3Ring pending;
    bool established = false, eof = false, refreshed = false;
    err_t failure = ERR_OK;
    uint32_t started = 0, connectedAt = 0;

    static err_t connected(void *arg, tcp_pcb *, err_t status) {
        auto &self = *static_cast<StreamTcp *>(arg);
        self.failure = status;
        self.established = status == ERR_OK;
        self.connectedAt = millis();
        return ERR_OK;
    }

    static void failed(void *arg, err_t status) {
        auto &self = *static_cast<StreamTcp *>(arg);
        // lwIP has already freed the PCB. Only our private FIFO remains.
        self.pcb = nullptr;
        self.failure = status;
    }

    static err_t receive(void *arg, tcp_pcb *, pbuf *packet, err_t status) {
        auto &self = *static_cast<StreamTcp *>(arg);
        if (status != ERR_OK) {
            self.failure = status;
            if (packet) pbuf_free(packet);
        } else if (!packet) {
            self.eof = true;
        } else {
            auto &queue = self.pending;
            if (packet->tot_len > queue.capacity() - queue.size()) return ERR_MEM;
            uint16_t offset = 0;
            while (offset < packet->tot_len) {
                size_t n = packet->tot_len - offset;
                auto *dest = queue.writeSpan(n);
                pbuf_copy_partial(packet, dest, n, offset);
                queue.commit(n);
                offset += n;
            }
            pbuf_free(packet);
            // Live sources often send a single short frame, then wait for
            // the ACK. Let tcp_input flush it before the delayed-ACK timer.
            // During a burst retain lwIP's normal cumulative ACK policy.
            if (queue.size() <= TCP_MSS) tcp_set_flags(self.pcb, TF_ACK_NOW);
        }
        return ERR_OK;
    }

#ifdef RADIO_TEST_REVERSE
    // LAN test only, when the notebook cannot accept incoming connections.
    tcp_pcb *listener = nullptr;
    ip_addr_t peer;
    static err_t acceptTest(void *arg, tcp_pcb *client, err_t status) {
        auto &self = *static_cast<StreamTcp *>(arg);
        if (!client) return ERR_MEM;
        if (status != ERR_OK || self.pcb || !ip_addr_cmp(&client->remote_ip, &self.peer)) {
            tcp_abort(client);
            return ERR_ABRT;
        }
        self.pcb = client;
        tcp_arg(client, &self);
        tcp_recv(client, receive);
        tcp_err(client, failed);
        return connected(arg, client, status);
    }
#endif

public:
    StreamTcp() = default;
    StreamTcp(const StreamTcp &) = delete;
    StreamTcp &operator=(const StreamTcp &) = delete;

    err_t open(const ip_addr_t *address, uint16_t port) {
        pending.begin(storage, sizeof(storage));
        started = millis();
        pcb = tcp_new();
        if (!pcb) return ERR_MEM;
#ifdef RADIO_TEST_REVERSE
        peer = *address;
        err_t status = tcp_bind(pcb, IP_ADDR_ANY, port);
        if (status != ERR_OK) return status;
        listener = tcp_listen(pcb);
        if (!listener) return ERR_MEM;
        pcb = nullptr;
        tcp_arg(listener, this);
        tcp_accept(listener, acceptTest);
        return ERR_OK;
#else
        tcp_arg(pcb, this);
        tcp_err(pcb, failed);
        tcp_recv(pcb, receive);
        return tcp_connect(pcb, address, port, connected);
#endif
    }

    uint32_t connectMs() const { return (established ? connectedAt : millis()) - started; }
    bool ready() const { return established && pcb; }
    err_t error() const { return failure; }
    bool finished() const { return eof || !pcb; }
    size_t available() const { return pending.size(); }

    // A window update can get lost just as a burst fills the FIFO.
    // Repeat the current ACK once per idle period, without granting credit.
    void refreshWindow(uint32_t idleMs) {
        if (idleMs < 250 || refreshed || pending.size() || !ready() || eof) return;
        refreshed = true;
        tcp_set_flags(pcb, TF_ACK_NOW);
        tcp_output(pcb);
    }

    err_t sendRequest(const char *request, uint16_t length) {
        // COPY allows the header parser to reuse this storage immediately.
        err_t result = tcp_write(pcb, request, length, TCP_WRITE_FLAG_COPY);
        if (result != ERR_OK) return result;
        // Once queued, never write the GET twice. lwIP retries pending output.
        result = tcp_output(pcb);
        return result == ERR_MEM ? ERR_OK : result;
    }

    uint16_t read(uint8_t *dest, uint16_t count) {
        if (!pcb || !count || !pending.size()) return 0;
        const uint16_t n = std::min(count, uint16_t(pending.size()));
        pending.peek(dest, n);
        pending.drop(n);
        refreshed = false;
        // Credit only drained bytes, never bytes merely copied in receive().
        tcp_recved(pcb, n);
        return n;
    }

    void stop() {
#ifdef RADIO_TEST_REVERSE
        if (listener) {
            tcp_close(listener);
            listener = nullptr;
        }
#endif
        if (pcb) {
            tcp_arg(pcb, nullptr);
            tcp_recv(pcb, nullptr);
            tcp_err(pcb, nullptr);
            // Cancel a pending handshake immediately. Never leave a connected
            // callback pointing at the next station's connection.
            if (!established || tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
            pcb = nullptr;
        }
        pending.clear();
        established = eof = refreshed = false;
        failure = ERR_OK;
    }
};

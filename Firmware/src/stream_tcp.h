// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <lwip/tcp.h>

// One outgoing HTTP connection. The ESP8266 NO_SYS callbacks and the main
// loop run cooperatively. Never yield, parse HTTP or stop playback in a callback.
class StreamTcp {
    tcp_pcb *pcb = nullptr;
    pbuf *pending = nullptr;
    bool established = false, eof = false;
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
        // lwIP has already freed the PCB. Queued pbufs still belong to us.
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
        } else if (self.pending) {
            // Transfer ownership without copying. The uncredited bytes are
            // bounded by TCP_WND, including when the MP3 ring is full.
            pbuf_cat(self.pending, packet);
        } else {
            self.pending = packet;
        }
        return ERR_OK;
    }

public:
    StreamTcp() = default;
    StreamTcp(const StreamTcp &) = delete;
    StreamTcp &operator=(const StreamTcp &) = delete;

    err_t open(const ip_addr_t *address, uint16_t port) {
        started = millis();
        pcb = tcp_new();
        if (!pcb) return ERR_MEM;
        tcp_arg(pcb, this);
        tcp_err(pcb, failed);
        tcp_recv(pcb, receive);
        return tcp_connect(pcb, address, port, connected);
    }

    uint32_t connectMs() const { return (established ? connectedAt : millis()) - started; }
    bool ready() const { return established && pcb; }
    err_t error() const { return failure; }
    bool finished() const { return eof || !pcb; }
    size_t available() const { return pending ? pending->tot_len : 0; }

    err_t sendRequest(const char *request, uint16_t length) {
        // COPY allows the header parser to reuse this storage immediately.
        err_t result = tcp_write(pcb, request, length, TCP_WRITE_FLAG_COPY);
        if (result != ERR_OK) return result;
        // Once queued, never write the GET twice. lwIP retries pending output.
        result = tcp_output(pcb);
        return result == ERR_MEM ? ERR_OK : result;
    }

    uint16_t read(uint8_t *dest, uint16_t count) {
        if (!pending || !pcb || !count) return 0;
        const uint16_t n = pbuf_copy_partial(pending, dest, count, 0);
        // Release complete segments and trim the partially consumed head.
        pending = pbuf_free_header(pending, n);
        tcp_recved(pcb, n);
        return n;
    }

    void stop() {
        if (pcb) {
            tcp_arg(pcb, nullptr);
            tcp_recv(pcb, nullptr);
            tcp_err(pcb, nullptr);
            // Cancel a pending handshake immediately. Never leave a connected
            // callback pointing at the next station's connection.
            if (!established || tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
            pcb = nullptr;
        }
        if (pending) pbuf_free(pending);
        pending = nullptr;
        established = eof = false;
        failure = ERR_OK;
    }
};

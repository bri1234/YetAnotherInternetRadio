// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <lwip/tcp.h>

// One HTTP session. Callbacks only transfer ownership. All parsing, flash I/O
// and response generation run cooperatively outside the lwIP callback stack.
class HttpTcp {
    tcp_pcb *listener = nullptr, *peer = nullptr;
    pbuf *input = nullptr;
    uint16_t inFlight = 0;
    bool fresh = false, eof = false;

    void clear() {
        if (input) pbuf_free(input);
        input = nullptr;
        peer = nullptr;
        inFlight = 0;
        fresh = eof = false;
    }

    static void failed(void *arg, err_t) {
        static_cast<HttpTcp *>(arg)->clear(); // lwIP already freed the PCB
    }

    static err_t received(void *arg, tcp_pcb *, pbuf *data, err_t status) {
        auto &s = *static_cast<HttpTcp *>(arg);
        if (status != ERR_OK) return status;
        if (!data) s.eof = true;
        else if (s.input) pbuf_cat(s.input, data);
        else s.input = data;
        return ERR_OK;
    }

    static err_t sent(void *arg, tcp_pcb *, uint16_t n) {
        auto &s = *static_cast<HttpTcp *>(arg);
        s.inFlight -= n;
        return ERR_OK;
    }

    static err_t accept(void *arg, tcp_pcb *p, err_t status) {
        auto &s = *static_cast<HttpTcp *>(arg);
        if (status != ERR_OK || !p) return ERR_VAL;
        if (s.peer) {
            tcp_abort(p);
            return ERR_ABRT;
        }
        s.peer = p;
        s.fresh = true;
        tcp_arg(p, &s);
        tcp_recv(p, received);
        tcp_sent(p, sent);
        tcp_err(p, failed);
        return ERR_OK;
    }

public:
    bool listen(uint32_t address) {
        tcp_pcb *p = tcp_new();
        if (!p) return false;
        ip_addr_t ip{};
        ip4_addr_set_u32(ip_2_ip4(&ip), address);
        if (tcp_bind(p, &ip, 80) == ERR_OK) listener = tcp_listen(p);
        if (!listener) {
            tcp_abort(p);
            return false;
        }
        tcp_arg(listener, this);
        tcp_accept(listener, accept);
        return true;
    }

    bool connected() const { return peer != nullptr; }
    bool opened() {
        bool flag = fresh;
        fresh = false;
        return flag;
    }
    bool ended() const { return eof && !input; }
    bool busy() const { return inFlight != 0; }

    uint16_t read(uint8_t *dest, uint16_t limit) {
        if (!input) return 0;
        uint16_t n = pbuf_copy_partial(input, dest, std::min<uint16_t>(limit, input->tot_len), 0);
        input = pbuf_free_header(input, n);
        tcp_recved(peer, n);
        return n;
    }

    // One outstanding block at a time leaves packet buffers for audio.
    // ERR_MEM is transient. Never advance the response cursor until copied.
    bool write(const char *data, uint16_t n) {
        if (!peer || busy() || tcp_sndbuf(peer) < n) return false;
        err_t status = tcp_write(peer, data, n, TCP_WRITE_FLAG_COPY);
        if (status != ERR_OK) {
            if (status != ERR_MEM) close(true);
            return false;
        }
        inFlight = n;
        tcp_output(peer);
        return true;
    }

    void close(bool abort = false) {
        if (peer) {
            tcp_arg(peer, nullptr);
            tcp_recv(peer, nullptr);
            tcp_sent(peer, nullptr);
            tcp_err(peer, nullptr);
            if (abort || tcp_close(peer) != ERR_OK) tcp_abort(peer);
        }
        clear();
    }

    void stop() {
        close(true);
        if (listener) {
            tcp_accept(listener, nullptr);
            tcp_arg(listener, nullptr);
            tcp_close(listener);
            listener = nullptr;
        }
    }
};

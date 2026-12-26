// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Host-only stand-in for the subset of lwIP used by StreamTcp.
using ip_addr_t = MockAddress;
using err_t = int;
constexpr err_t ERR_OK = 0, ERR_MEM = -1, ERR_VAL = -6, ERR_ABRT = -13;
inline ip_addr_t *ip_2_ip4(ip_addr_t *ip) { return ip; }
inline void ip4_addr_set_u32(ip_addr_t *, uint32_t) {}
constexpr int TCP_WRITE_FLAG_COPY = 1;
constexpr size_t TCP_MSS = 1460;
constexpr size_t TCP_WND = 3 * TCP_MSS;
struct pbuf {
    std::string bytes;
    size_t tot_len;
};
inline void pbuf_cat(pbuf *head, pbuf *tail) {
    head->bytes += tail->bytes;
    head->tot_len += tail->tot_len;
    delete tail;
}
inline void pbuf_free(pbuf *p) { delete p; }
inline uint16_t pbuf_copy_partial(pbuf *p, void *dest, uint16_t n, uint16_t offset) {
    return p->bytes.copy(static_cast<char *>(dest), n, offset);
}
inline pbuf *pbuf_free_header(pbuf *p, uint16_t n) {
    assert(n <= p->tot_len);
    p->bytes.erase(0, n);
    p->tot_len -= n;
    if (p->tot_len) return p;
    delete p;
    return nullptr;
}
struct tcp_pcb {
    void *arg;
    void (*error)(void *, err_t);
    err_t (*recv)(void *, tcp_pcb *, pbuf *, err_t);
    size_t outstanding;
    int flags;
    err_t (*ack)(void *, tcp_pcb *, uint16_t);
    err_t (*accept)(void *, tcp_pcb *, err_t);
    uint16_t queued;
};
constexpr int TF_ACK_NOW = 2;
inline void tcp_set_flags(tcp_pcb *p, int flags) { p->flags |= flags; }
inline tcp_pcb mockPcb{}, httpListener{}, httpPeer{};
inline bool webBlocked;
inline int webMemFailures;
inline void tcp_sent(tcp_pcb *p, decltype(p->ack) fn) { p->ack = fn; }
inline err_t tcp_bind(tcp_pcb *, const ip_addr_t *, uint16_t port) {
    return port == 80 ? ERR_OK : ERR_VAL;
}
inline tcp_pcb *tcp_listen(tcp_pcb *) { return &httpListener; }
inline void tcp_accept(tcp_pcb *p, decltype(p->accept) fn) { p->accept = fn; }
inline uint16_t tcp_sndbuf(tcp_pcb *) { return webBlocked ? 0 : TCP_MSS; }
inline bool deferHandshake;
inline tcp_pcb *tcp_new() {
    mockPcb = {};
    return &mockPcb;
}
inline void tcp_arg(tcp_pcb *p, void *arg) { p->arg = arg; }
inline void tcp_err(tcp_pcb *p, decltype(p->error) fn) { p->error = fn; }
inline void tcp_recv(tcp_pcb *p, decltype(p->recv) fn) { p->recv = fn; }
inline err_t tcp_connect(tcp_pcb *p, const ip_addr_t *, uint16_t,
                         err_t (*fn)(void *, tcp_pcb *, err_t)) {
    return deferHandshake ? ERR_OK : fn(p->arg, p, ERR_OK);
}
inline err_t tcp_write(tcp_pcb *p, const void *data, uint16_t n, int flags) {
    if (p == &httpPeer) {
        assert(!p->queued && flags == TCP_WRITE_FLAG_COPY);
        if (webMemFailures) {
            --webMemFailures;
            return ERR_MEM;
        }
        web.output.append(static_cast<const char *>(data), n);
        p->queued = n;
        return ERR_OK;
    }
    streamSocket.output.append(static_cast<const char *>(data), n);
    return ERR_OK;
}
inline err_t tcp_output(tcp_pcb *) { return ERR_OK; }
inline void tcp_recved(tcp_pcb *p, uint16_t n) {
    assert(n <= p->outstanding);
    p->outstanding -= n;
}
inline err_t tcp_close(tcp_pcb *p) {
    if (p == &httpPeer) web.live = false;
    *p = {};
    return ERR_OK;
}
inline void tcp_abort(tcp_pcb *p) { tcp_close(p); }

inline void deliverStream() {
    auto &p = mockPcb;
    if (!p.recv || streamSocket.input.empty()) return;
    size_t n = std::min(streamSocket.input.size(), TCP_WND - p.outstanding);
    if (!n) return;
    auto *packet = new pbuf{streamSocket.input.substr(0, n), n};
    streamSocket.input.erase(0, n);
    p.outstanding += n;
    const auto status = p.recv(p.arg, &p, packet, ERR_OK);
    assert(status == ERR_OK);
}

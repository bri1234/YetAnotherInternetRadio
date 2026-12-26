// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "tcp.h"

constexpr err_t ERR_INPROGRESS = -5;
using dns_found_callback = void (*)(const char *, const ip_addr_t *, void *);
inline bool deferDns;
inline dns_found_callback dnsCallback;
inline void *dnsArg;
inline err_t dns_gethostbyname(const char *, ip_addr_t *addr, dns_found_callback found, void *arg) {
    if (deferDns) {
        dnsCallback = found;
        dnsArg = arg;
        return ERR_INPROGRESS;
    }
    *addr = {};
    return ERR_OK;
}

#pragma once

// Radio configuration shared by the stack, Arduino core and application.
// Keep 32-bit allocation failure counters without protocol traffic counters.
#define LWIP_STATS 1
#define LWIP_STATS_LARGE 1
#define MEMP_STATS 1
#define MEM_STATS 1
#define LINK_STATS 0
#define ETHARP_STATS 0
#define IP_STATS 0
#define IPFRAG_STATS 0
#define ICMP_STATS 0
#define IGMP_STATS 0
#define UDP_STATS 0
#define TCP_STATS 0

#define MEM_LIBC_MALLOC 0
#define MEMP_MEM_MALLOC 0
#define MEM_USE_POOLS 1
#define MEMP_USE_CUSTOM_POOLS 1
#define MEM_USE_POOLS_TRY_BIGGER_POOL 1

// The ESP8266 adapter receives into PBUF_RAM, not PBUF_POOL.
#define PBUF_POOL_SIZE 0
// This station does not route packets. The ESP8266 port also ties PPP to NAPT.
#define IP_NAPT 0
#define IP_FORWARD 0
// The radio uses DHCP and configures its own NTP servers.
#define LWIP_AUTOIP 0
#define LWIP_DHCP_AUTOIP_COOP 0
#define LWIP_DHCP_GET_NTP_SRV 0
// The original heap profile sets this count to zero despite IPv4 reassembly.
#define MEMP_NUM_REASSDATA 2
#define MEMP_NUM_SYS_TIMEOUT (LWIP_NUM_SYS_TIMEOUT_INTERNAL + 4)
#include "../vendor/lwip2/glue-lwip/arduino/lwipopts.h"

#if TCP_MSS != 1460 || LWIP_IPV6 || !LWIP_FEATURES
#error "Radio pools require the ESP8266 IPv4 Higher Bandwidth profile"
#endif

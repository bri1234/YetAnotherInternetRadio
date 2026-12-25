// Intentionally included multiple times by lwIP. Keep sizes ascending.
// Small control packets, 384-byte stream chunks, full Ethernet frames.
LWIP_MALLOC_MEMPOOL_START
LWIP_MALLOC_MEMPOOL(7, 144)
LWIP_MALLOC_MEMPOOL(3, 480)
LWIP_MALLOC_MEMPOOL(3, 1568)
LWIP_MALLOC_MEMPOOL_END

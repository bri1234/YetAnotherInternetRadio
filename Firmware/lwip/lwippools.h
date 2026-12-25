// Intentionally included multiple times by lwIP. Keep sizes ascending.
// Small control packets, 384-byte stream chunks, full Ethernet frames.
LWIP_MALLOC_MEMPOOL_START
LWIP_MALLOC_MEMPOOL(6, 160)
LWIP_MALLOC_MEMPOOL(4, 512)
LWIP_MALLOC_MEMPOOL(4, 1600)
LWIP_MALLOC_MEMPOOL_END

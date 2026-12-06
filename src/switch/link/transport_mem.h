/**
 * @file transport_mem.h
 * @brief In-memory transport: two endpoints in one process (test + Opção A).
 *
 * FASE 1 — Adaptador serial virtual (docs/PLANO-2P.md §4).
 *
 * This is the FIRST transport behind the serial_transport interface
 * (transport.h): a shared-memory / loopback transport for the host.
 * Two simulated game instances in the same process exchange bytes
 * through it, which is how the adapter is tested without network —
 * and the same code is the transport of Opção A (two instances in the
 * same NRO, PLANO-2P.md §3), where the "shared memory" is literally
 * the two adapters' shared state.
 *
 * Model: one byte per direction (the cable holds one byte — see
 * transport.h). A send into an occupied slot fails (returns 0); the
 * adapter counts it as a dropped send. Delivery is immediate and
 * in-order (FIFO, one slot), so the adapter's sequence check never
 * fires here — it exists for the future network transport.
 *
 * Ownership: the pair owns both ends. Ends are BORROWED pointers into
 * the pair — never destroy an end on its own, never free it. Destroying
 * either end destroys the whole pair (tearing down one end of a cable
 * tears the cable down); after that, do not use the other end.
 * Destroy adapters BEFORE destroying the pair they point at.
 *
 * A loopback transport (one endpoint talking to itself) is also
 * provided for single-endpoint tests: what an endpoint sends, it
 * receives back, and its own completion signal completes itself.
 */

#ifndef TETRISDX_SERIAL_TRANSPORT_MEM_H
#define TETRISDX_SERIAL_TRANSPORT_MEM_H

#include "transport.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct serial_mem_pair serial_mem_pair_t;

/** Create a connected pair. Both ends start with peer_present() = 1. */
serial_mem_pair_t *serial_mem_pair_create(void);

/** Borrowed ends of the pair (A and B). Do not destroy individually. */
serial_transport_t *serial_mem_pair_end_a(serial_mem_pair_t *pair);
serial_transport_t *serial_mem_pair_end_b(serial_mem_pair_t *pair);

/** Destroy the pair (and both ends). Adapters first, pair second. */
void serial_mem_pair_destroy(serial_mem_pair_t *pair);

/**
 * Single-endpoint loopback: send() stages a byte for recv() on the
 * same transport, and signal_complete() is visible to peer_completed()
 * on the same transport. Owned by the caller; destroy with
 * serial_transport_destroy(). peer_present() reads 1 until disconnect.
 */
serial_transport_t *serial_mem_loopback_create(void);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_SERIAL_TRANSPORT_MEM_H */

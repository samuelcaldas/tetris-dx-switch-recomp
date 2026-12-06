/**
 * @file transport.h
 * @brief Pluggable transport interface for the virtual serial link (2P).
 *
 * FASE 1 — Adaptador serial virtual (docs/PLANO-2P.md §4, Opção B).
 *
 * The adapter (serial_link.h) models ONE end of a Game Boy link cable:
 * the SB/SC registers, the master/slave clock, the 8-bit shift and the
 * serial IRQ ($0058). It knows NOTHING about how bytes reach the other
 * console. That is the transport's job, behind this interface.
 *
 * Why a separate header (instead of folding the interface into
 * serial_link.h): the wireless transport (ldn / sockets, Fase 3) is a
 * different front — it will include only this header plus libnx/socket
 * headers, and must not depend on the adapter's internals. The adapter
 * includes this header; a transport implementation includes only this
 * header. The in-memory transport (transport_mem.h) is the first
 * implementation and the test transport.
 *
 * Wire model
 * ----------
 * The game exchanges raw bytes, one per transfer. The adapter frames
 * each byte on the wire as (seq, data):
 *
 *   - `seq` is a per-direction, per-endpoint monotonic counter (uint8_t,
 *     wraps). It is adapter-level framing, invisible to the game. The
 *     transport MUST preserve it byte-for-byte and MUST NOT interpret it.
 *   - `data` is the SB byte the game wrote.
 *
 * The adapter validates `seq` on receipt (see serial_link.h): a byte
 * whose seq is not the next expected one is an out-of-order / lost-byte
 * event and is discarded — the current transfer then reads $FF, exactly
 * one transfer is lost, and the link resyncs on the next byte. The
 * in-memory transport is FIFO and never reorders, so the check is dead
 * code there; it exists for the network transport, where packets can
 * arrive late or out of order.
 *
 * Depth: the cable holds ONE byte per direction. `send()` returns 0 when
 * the previous byte has not been consumed yet; the adapter counts that
 * as a dropped send. There is deliberately no deep queue: on real
 * hardware the shift register holds one byte, and a second byte sent
 * before the first was clocked out is lost. A transport that wants
 * reliability must NOT silently buffer — it must report the drop and let
 * the adapter (and, above it, the game's own protocol) deal with it.
 *
 * Timing / lockstep
 * -----------------
 * All transport calls are NON-BLOCKING and are driven from
 * serial_link_tick(), which the host calls once per frame with the
 * frame's CPU cycles (70224 cycles at 59.73 Hz). The transport never
 * calls back into the adapter and never blocks: a byte that has not
 * arrived when the master's clock expires is simply read as $FF (see
 * serial_link.h for the hardware grounding).
 *
 * Completion signalling: when the master finishes a transfer it calls
 * signal_complete(). The peer learns about it by polling
 * peer_completed() on its next tick — an edge, consumed on read. This
 * is how the slave side (which has no clock of its own) completes at
 * the same instant as the master, within one tick batch. A network
 * transport implements signal_complete() as "send a transfer-done
 * packet" and peer_completed() as "a transfer-done packet arrived".
 *
 * Disconnect: disconnect() is TERMINAL for that transport object. There
 * is no reconnect: re-pairing means creating a new transport (and, in
 * practice, a new link handshake — the game's protocol restarts). The
 * adapter keeps working after disconnect: transfers complete with $FF
 * and peer_present() reads 0, so the game sees exactly what a pulled
 * cable looks like. The adapter itself never times out — the game's own
 * timeout (whatever Fase 0 maps in the DX protocol) owns that decision.
 *
 * Ownership: the transport object is owned by whoever created it (the
 * mem pair owns its two ends; a loopback owns itself). The adapter only
 * borrows the pointer. Destroy the adapter BEFORE destroying the
 * transport it points at.
 */

#ifndef TETRISDX_SERIAL_TRANSPORT_H
#define TETRISDX_SERIAL_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * One byte on the wire: adapter-level framing around the game byte.
 * `seq` is opaque to the transport (preserve it); `data` is the SB byte.
 */
typedef struct {
    uint8_t seq;  /**< Per-direction sequence number (monotonic, wraps). */
    uint8_t data; /**< The game byte (SB content at transfer start). */
} serial_wire_byte_t;

typedef struct serial_transport serial_transport_t;

/** Vtable every transport implements. All calls are non-blocking. */
typedef struct serial_transport_vtable {
    /**
     * Stage `byte` for the peer. Returns 1 if accepted, 0 if the
     * one-byte pipe is still full (previous byte unconsumed) or the
     * peer is disconnected. A 0 is a dropped byte, never a retry: the
     * caller counts it and moves on.
     */
    int (*send)(serial_transport_t *t, serial_wire_byte_t byte);

    /**
     * Take a byte staged by the peer, if any. Returns 1 and fills
     * `*out` when a byte was available, 0 when the pipe is empty.
     * Each staged byte is delivered at most once.
     */
    int (*recv)(serial_transport_t *t, serial_wire_byte_t *out);

    /** 1 while the peer endpoint is attached and reachable. */
    int (*peer_present)(serial_transport_t *t);

    /**
     * 1 if the peer signalled a transfer completion since the last
     * call (edge, consumed on read). This is how a slave endpoint
     * learns that the master finished clocking 8 bits.
     */
    int (*peer_completed)(serial_transport_t *t);

    /** Tell the peer that this endpoint's transfer just completed. */
    void (*signal_complete)(serial_transport_t *t);

    /**
     * Pull the cable: after this, peer_present() reads 0 on both
     * sides and send() fails. In-flight staged bytes are discarded.
     * Terminal — there is no reconnect on the same object.
     */
    void (*disconnect)(serial_transport_t *t);

    /** Free the transport object and everything it owns. */
    void (*destroy)(serial_transport_t *t);
} serial_transport_vtable_t;

/** Opaque transport handle: vtable + implementation context. */
struct serial_transport {
    const serial_transport_vtable_t *vtable;
    void *ctx;
};

/* -- Null-safe wrappers: a NULL transport means "no cable". --------- */

static inline int serial_transport_send(serial_transport_t *t,
                                        serial_wire_byte_t byte) {
    return (t && t->vtable && t->vtable->send) ? t->vtable->send(t, byte) : 0;
}

static inline int serial_transport_recv(serial_transport_t *t,
                                        serial_wire_byte_t *out) {
    return (t && t->vtable && t->vtable->recv) ? t->vtable->recv(t, out) : 0;
}

static inline int serial_transport_peer_present(serial_transport_t *t) {
    return (t && t->vtable && t->vtable->peer_present)
               ? t->vtable->peer_present(t)
               : 0;
}

static inline int serial_transport_peer_completed(serial_transport_t *t) {
    return (t && t->vtable && t->vtable->peer_completed)
               ? t->vtable->peer_completed(t)
               : 0;
}

static inline void serial_transport_signal_complete(serial_transport_t *t) {
    if (t && t->vtable && t->vtable->signal_complete) {
        t->vtable->signal_complete(t);
    }
}

static inline void serial_transport_disconnect(serial_transport_t *t) {
    if (t && t->vtable && t->vtable->disconnect) {
        t->vtable->disconnect(t);
    }
}

static inline void serial_transport_destroy(serial_transport_t *t) {
    if (t && t->vtable && t->vtable->destroy) {
        t->vtable->destroy(t);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_SERIAL_TRANSPORT_H */

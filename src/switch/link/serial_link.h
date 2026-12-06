/**
 * @file serial_link.h
 * @brief Virtual serial link adapter: one end of a GB link cable (2P).
 *
 * FASE 1 — Adaptador serial virtual (docs/PLANO-2P.md §4, Opção B).
 *
 * The recompiled game is NOT patched. It keeps reading/writing SB
 * ($FF01) / SC ($FF02) and receiving the serial interrupt ($0058) as if
 * it talked to a cable. This adapter is the cable: one instance per
 * game instance, driven by the runtime, with a pluggable transport
 * (transport.h) behind it. The first transport is shared memory
 * (transport_mem.h); the wireless transport (ldn / sockets, Fase 3)
 * plugs in behind the same interface without touching this file.
 *
 * Hardware semantics implemented (Pan Docs / GB CPU manual grounding,
 * and the upstream runtime research/upstream/gb-recompiled/runtime/src/
 * gbrt.c, which models the same hardware):
 *
 *  - Simultaneous two-way exchange, one byte at a time. Each side
 *    shifts its SB byte out while shifting the peer's byte in; after
 *    8 bits both sides hold the byte the other side sent.
 *  - Master (internal clock, SC bit 0 = 1): starts a transfer by
 *    writing SC = 0x81 (bit 7 = start, bit 0 = internal clock). The
 *    transfer takes 4096 CPU cycles at the DMG clock of 8192 Hz
 *    (8 bits x 512 cycles/bit at 4.194304 MHz), i.e. ~1 KB/s — the
 *    same 4096 the upstream runtime uses in gb_serial_tick().
 *  - Slave (external clock, SC bit 0 = 0): arms by writing SC = 0x80
 *    and waits. It has NO clock of its own: it completes when the
 *    master's transfer completes, signalled through the transport
 *    (peer_completed edge). The upstream runtime does not model the
 *    slave at all (it only starts a transfer when SC.0 = 1); this
 *    adapter is what makes the slave side exist.
 *  - CGB fast clock (SC bit 1 = 1, CGB mode only): 262144 Hz, 8 bits
 *    in 128 CPU cycles (~32 KB/s) — the same 128 the upstream runtime
 *    uses. On DMG, SC bit 1 reads as 1 and is ignored for timing, as
 *    in the upstream SC write mask.
 *  - On completion (both sides): SC bit 7 is cleared and the serial
 *    interrupt fires — IF bit 3, vector $0058. This adapter latches an
 *    `irq_pending` flag; the runtime shim ORs serial_link_if_mask()
 *    (0x08) into IF and clears it with serial_link_ack_irq() when the
 *    CPU dispatches the handler.
 *  - No opponent: the master still completes its transfer and still
 *    raises the IRQ (the internal clock runs with no cable attached),
 *    but the byte read back is $FF — the line floats high. The game
 *    uses that (or its own handshake) to detect the absent opponent.
 *  - SC read mask: bits 2-6 read as 1 (upstream writes
 *    `0x7C | (value & 0x83)`); only bits 7 (transfer in progress),
 *    1 (CGB fast clock) and 0 (internal/external clock) are real.
 *
 * The plan's single interface (PLANO-2P.md §4)
 * ----------------------------------------------
 *   serial_exchange(byte_out) -> byte_in
 * is serial_link_exchange() here: master-only (a slave cannot initiate
 * a transfer — it has no clock; it arms with write_sc(0x80) and waits).
 * It writes SB, starts an internal-clock transfer, ticks exactly one
 * transfer duration and returns SB. The register-level API
 * (write_sb / write_sc / read_sb / read_sc / tick) is the same
 * interface at lower level and is what the runtime shim drives, so the
 * game can poll SC bit 7 and wait on the IRQ exactly like on hardware.
 *
 * Lockstep, late and out-of-order bytes
 * --------------------------------------
 * Both endpoints advance per frame (59.73 Hz, 70224 CPU cycles/frame).
 * A transfer is 4096 cycles (128 fast), so a transfer started in a
 * frame always completes in the same frame when the endpoint is ticked
 * with the frame's cycles. The host contract is: per frame, apply the
 * games' register writes, then tick both endpoints with the frame's
 * cycles; tick() polls the transport BEFORE advancing its clock, so a
 * byte sent earlier in the same frame is visible to a transfer that
 * completes in that frame.
 *
 *  - Byte arrives late (after the master's clock expired): the
 *    transfer already completed with $FF. A byte the peer sent waits
 *    in the transport pipe until this endpoint is in a transfer —
 *    tick() drains only while active/armed — so a byte sent by a
 *    slave that armed early is NOT dropped by the master's idle
 *    ticks; it belongs to the next transfer the master starts. But a
 *    byte that predates the receiver's arming (the peer's previous
 *    transfer, joined too late) is dropped at arm time
 *    (dropped_idle) and never leaks into the next transfer: on real
 *    hardware those bits were clocked into a line nobody was
 *    listening to; they are gone. If the sender sends a second byte
 *    while the first is still unconsumed in the 1-deep pipe, the
 *    send fails (dropped_send_full) — the pipe holds one byte.
 *  - Byte arrives out of order (only possible on a reordering
 *    transport, e.g. a future network one): the adapter validates the
 *    per-direction sequence number. A byte whose seq is not the next
 *    expected one is discarded (dropped_out_of_order), the link
 *    resyncs on the following byte, and the current transfer reads
 *    $FF. Exactly one transfer is lost per lost/reordered byte.
 *  - Slave arms late (after the master already sent): the master's
 *    byte was dropped (nobody was listening) and the slave stays
 *    armed for the NEXT master transfer. It does not complete on the
 *    transfer it missed.
 *  - Timeout: the adapter NEVER times out on its own. A slave with no
 *    peer clock waits indefinitely, exactly like a slave with a cable
 *    to a switched-off Game Boy. Whatever timeout the game has (to be
 *    mapped in Fase 0 / docs/PROTOCOLO-2P-DX.md) is the game's
 *    decision; the adapter only reports peer_present() so the UI can
 *    show "opponent disconnected".
 *
 * Runtime integration (documented here, wired in Fase 2 — this file
 * does not touch platform_switch.* or the upstream runtime)
 * -----------------------------------------------------------
 *  - The upstream runtime already calls GBPlatformCallbacks.on_serial_byte
 *    (ctx, outgoing) when a MASTER transfer completes, after it set
 *    SB = 0xFF, cleared SC.7 and set IF.3 (gbrt.c gb_serial_tick).
 *    The Fase 2 shim sets that callback to hand `outgoing` to the
 *    transport and write the received byte back into ctx->io[0x01],
 *    overwriting the runtime's $FF. Zero runtime changes for master.
 *  - The slave side has no upstream hook: the runtime never starts a
 *    transfer for SC = 0x80 and has no SC-write callback. Fase 2 needs
 *    either a polled shim (each frame, read ctx->io[0x02]; if the game
 *    armed as slave, drive this adapter and write the completion back
 *    into ctx->io[0x01]/[0x02]/[0x0F]) or a minimal upstream callback.
 *    The polled shim is sufficient in lockstep (frame granularity) and
 *    needs no upstream change.
 *  - The adapter pointer belongs in GBContext.serial (void*, upstream
 *    documents it as "Serial port") — set it from the platform layer.
 *  - 1P regression: with transport == NULL the adapter behaves exactly
 *    like the upstream runtime today (master completes, reads $FF,
 *    IRQ fires). Creating the adapter must not change 1P timing; the
 *    differential gate (SPEC-003, 500k/500k) is re-run in Fase 2 with
 *    the adapter present but no opponent.
 */

#ifndef TETRISDX_SERIAL_LINK_H
#define TETRISDX_SERIAL_LINK_H

#include <stdint.h>

#include "transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** CPU cycles per frame at 59.73 Hz (4194304 Hz / 59.7275). */
#define SERIAL_LINK_CYCLES_PER_FRAME 70224u
/** CPU cycles per 8-bit transfer, DMG clock 8192 Hz (8 x 512). */
#define SERIAL_LINK_CYCLES_PER_BYTE 4096u
/** CPU cycles per 8-bit transfer, CGB fast clock 262144 Hz (8 x 16). */
#define SERIAL_LINK_CYCLES_PER_BYTE_FAST 128u
/** Serial interrupt: IF bit 3, vector $0058. */
#define SERIAL_LINK_IRQ_MASK 0x08u
/** No peer / floating line: the byte a master reads back. */
#define SERIAL_LINK_NO_PEER_BYTE 0xFFu

/** Counters for evidence and debugging (all saturate, never wrap). */
typedef struct {
    uint32_t bytes_sent;               /**< Bytes handed to the transport. */
    uint32_t bytes_received;           /**< Peer bytes delivered into SB. */
    uint32_t transfers_completed;      /**< Transfers that raised the IRQ. */
    uint32_t missed_no_peer;           /**< Completed with $FF, no peer. */
    uint32_t missed_late_peer;         /**< Completed with $FF, peer late. */
    uint32_t dropped_idle;             /**< Peer byte arrived, nobody listening. */
    uint32_t dropped_out_of_order;     /**< Peer byte failed the seq check. */
    uint32_t dropped_send_full;        /**< Our send dropped: pipe full. */
    uint32_t stale_dropped;            /**< Staged byte discarded at frame end. */
    uint32_t slave_missed_transfers;   /**< Slave armed but missed the clock. */
    uint32_t dropped_overflow;       /**< Peer byte dropped: one already staged. */
} serial_link_stats_t;

/** One end of the virtual cable. */
typedef struct serial_link serial_link_t;

/**
 * Create one endpoint. `transport` may be NULL (no cable: every master
 * transfer reads $FF). `cgb` selects CGB mode: only then is SC bit 1
 * (fast clock) real; on DMG it reads as 1 and is ignored for timing.
 * The adapter borrows `transport`; destroy the adapter first.
 */
serial_link_t *serial_link_create(serial_transport_t *transport, int cgb);
void serial_link_destroy(serial_link_t *link);

/** Guest register access: SB ($FF01) and SC ($FF02). */
void serial_link_write_sb(serial_link_t *link, uint8_t value);
uint8_t serial_link_read_sb(serial_link_t *link);
void serial_link_write_sc(serial_link_t *link, uint8_t value);
uint8_t serial_link_read_sc(serial_link_t *link);

/**
 * Advance the endpoint by `cycles` CPU cycles. Polls the transport
 * first (a byte sent earlier in the frame is visible to a transfer
 * completing in this call), then advances the master clock, then
 * completes a slave whose peer just finished. Call once per frame per
 * endpoint with the frame's cycles (70224), after the games' register
 * writes for that frame.
 */
void serial_link_tick(serial_link_t *link, uint32_t cycles);

/** End-of-frame bookkeeping: drops a staged byte no transfer owns. */
void serial_link_end_frame(serial_link_t *link);

/** 1 while the serial IRQ ($0058) is latched and unacknowledged. */
int serial_link_irq_pending(serial_link_t *link);
/** Acknowledge the IRQ (the CPU dispatched the $0058 handler). */
void serial_link_ack_irq(serial_link_t *link);
/** IF mask to OR into the guest IF register (0x08 when pending). */
uint8_t serial_link_if_mask(serial_link_t *link);

/** 1 while the peer endpoint is attached and reachable. */
int serial_link_peer_present(serial_link_t *link);

/** Cycles the current transfer configuration takes (4096, or 128 fast). */
uint32_t serial_link_transfer_cycles(serial_link_t *link);

/**
 * The plan's single interface: one synchronous master exchange.
 * Writes SB, starts an internal-clock transfer (preserving the CGB
 * fast-clock bit), ticks exactly one transfer duration and returns SB
 * — the peer's byte, or $FF with no (or a late) peer. Master-only: a
 * slave cannot initiate a transfer; it arms with write_sc(0x80) and
 * waits for the peer's clock.
 */
uint8_t serial_link_exchange(serial_link_t *link, uint8_t byte_out);

/** Snapshot of the counters (for tests / evidence). */
void serial_link_stats(serial_link_t *link, serial_link_stats_t *out);

/** 1 while a master transfer is in progress; 1 while armed as slave. */
int serial_link_transfer_active(serial_link_t *link);
int serial_link_armed_as_slave(serial_link_t *link);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_SERIAL_LINK_H */

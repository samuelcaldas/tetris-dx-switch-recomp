/**
 * @file serial_link.c
 * @brief Virtual serial link adapter (see serial_link.h).
 *
 * One instance = one end of the cable. The game drives it through the
 * SB/SC register API; the transport (transport.h) carries the bytes.
 * No Switch/libnx dependency: pure C99, host-testable.
 */

#include "serial_link.h"

#include <stdlib.h>
#include <string.h>

struct serial_link {
    serial_transport_t *transport; /* Borrowed; NULL = no cable. */
    int cgb;                       /* CGB mode: SC.1 fast clock is real. */
    uint8_t sb;                    /* SB ($FF01). */
    uint8_t sc;                    /* SC ($FF02), masked as written. */
    uint8_t irq_pending;           /* Serial IRQ ($0058 / IF bit 3) latched. */
    uint8_t active;                /* Master transfer in progress. */
    uint8_t armed;                 /* Armed as slave, waiting for clock. */
    uint8_t fast_clock;            /* Latched at transfer start. */
    uint32_t cycles_remaining;     /* Until the master transfer completes. */
    uint8_t outgoing;              /* Byte staged for the peer. */
    uint8_t has_inbound;           /* A peer byte is staged for this transfer. */
    uint8_t inbound;               /* The staged peer byte. */
    uint8_t next_out_seq;          /* Seq of the next byte we send. */
    uint8_t next_in_seq;           /* Seq of the next byte we expect. */
    uint64_t frames;               /* Frames seen via end_frame(). */
    serial_link_stats_t stats;
};

/* Saturating counter bump (evidence counters never wrap). */
static void bump(uint32_t *c) {
    if (*c < 0xFFFFFFFFu) {
        (*c)++;
    }
}

/* SC write mask: only bits 7, 1, 0 are real; bits 2-6 read as 1. The
 * upstream runtime writes 0x7C | (value & 0x83) and forces bit 1 on
 * DMG; this adapter stores the same masked value. */
static uint8_t sc_mask(serial_link_t *link, uint8_t value) {
    uint8_t sc = (uint8_t)(0x7C | (value & 0x83));
    if (!link->cgb) {
        sc |= 0x02;
    }
    return sc;
}

/* Hand the staged outgoing byte to the transport. */
static void link_send(serial_link_t *link) {
    serial_wire_byte_t wire;
    wire.seq = link->next_out_seq;
    wire.data = link->outgoing;
    link->next_out_seq++;
    if (!serial_transport_send(link->transport, wire)) {
        bump(&link->stats.dropped_send_full);
    } else {
        bump(&link->stats.bytes_sent);
    }
}

/* Cancel any in-progress transfer (SC write semantics, upstream
 * gbrt.c: a new SC write clears serial_transfer first). A staged
 * inbound byte of the aborted transfer is discarded: the transfer it
 * belonged to no longer exists. */
static void link_cancel(serial_link_t *link) {
    link->active = 0;
    link->armed = 0;
    link->cycles_remaining = 0;
    link->has_inbound = 0;
    link->sc &= (uint8_t)~0x80;
}

static void link_complete_master(serial_link_t *link) {
    link->active = 0;
    link->cycles_remaining = 0;
    if (link->has_inbound) {
        /* Simultaneous exchange: the peer's byte arrives as ours goes
         * out. The peer staged it when it armed/started. */
        link->sb = link->inbound;
        bump(&link->stats.bytes_received);
    } else {
        /* No peer byte in time: the line floats high, the master reads
         * $FF. The transfer itself still completes and still raises
         * the IRQ — the internal clock runs with no cable attached. */
        link->sb = SERIAL_LINK_NO_PEER_BYTE;
        if (!serial_link_peer_present(link)) {
            bump(&link->stats.missed_no_peer);
        } else {
            bump(&link->stats.missed_late_peer);
        }
    }
    link->has_inbound = 0;
    link->sc &= (uint8_t)~0x80;
    link->irq_pending = 1;
    bump(&link->stats.transfers_completed);
    /* Tell the peer the clock stopped: an armed slave completes now.
     * Unconditional on purpose: the COMPLETE edge means the master's
     * clock stopped, and the slave completes whenever it received
     * the master's byte -- even if the master's own read was lost
     * ($FF). That is the hardware semantics (see the out_of_order
     * scenario in tests/test_serial_link.py). Frame alignment between
     * two processes is the peer harness's job (sync marker), not the
     * adapter's. */
    serial_transport_signal_complete(link->transport);
}

static void link_complete_slave(serial_link_t *link) {
    /* Called only when has_inbound is set: the peer completed a
     * transfer we were armed for, and its byte arrived in time. */
    link->armed = 0;
    link->sb = link->inbound;
    link->has_inbound = 0;
    link->sc &= (uint8_t)~0x80;
    link->irq_pending = 1;
    bump(&link->stats.bytes_received);
    bump(&link->stats.transfers_completed);
}

serial_link_t *serial_link_create(serial_transport_t *transport, int cgb) {
    serial_link_t *link =
        (serial_link_t *)calloc(1, sizeof(serial_link_t));
    if (!link) {
        return NULL;
    }
    link->transport = transport;
    link->cgb = cgb ? 1 : 0;
    link->sb = 0x00;
    /* Power-on SC: DMG reads 0x7E, CGB reads 0x7F (upstream gbrt.c). */
    link->sc = link->cgb ? (uint8_t)0x7F : (uint8_t)0x7E;
    return link;
}

void serial_link_destroy(serial_link_t *link) {
    free(link);
}

void serial_link_write_sb(serial_link_t *link, uint8_t value) {
    if (!link) {
        return;
    }
    link->sb = value;
    /* Last write wins before completion: the upstream runtime reads SB
     * at completion time, not at transfer start. */
    if (link->active || link->armed) {
        link->outgoing = value;
    }
}

uint8_t serial_link_read_sb(serial_link_t *link) {
    return link ? link->sb : SERIAL_LINK_NO_PEER_BYTE;
}

void serial_link_write_sc(serial_link_t *link, uint8_t value) {
    if (!link) {
        return;
    }
    uint8_t sc = sc_mask(link, value);
    link_cancel(link);
    link->sc = sc;
    if (!(sc & 0x80)) {
        return; /* Bit 7 = 0: no transfer, just the (cancelled) state. */
    }
    link->outgoing = link->sb;
    link->has_inbound = 0;
    if (sc & 0x01) {
        /* Master: internal clock. The transfer runs on our own clock
         * and completes after 4096 cycles (128 with the CGB fast
         * clock), whether or not a peer is there. */
        link->active = 1;
        link->fast_clock =
            (uint8_t)((link->cgb && (sc & 0x02)) ? 1 : 0);
        link->cycles_remaining = link->fast_clock
                                     ? SERIAL_LINK_CYCLES_PER_BYTE_FAST
                                     : SERIAL_LINK_CYCLES_PER_BYTE;
    } else {
        /* Slave: external clock. We arm and wait — we have no clock of
         * our own, so nothing completes until the peer's transfer
         * ends (transport peer_completed edge, consumed in tick()).
         *
         * First, drop anything already waiting in the pipe: it was
         * sent during a transfer this endpoint was not part of (e.g.
         * the peer's previous transfer, which we joined too late).
         * On hardware those bits were clocked into a line nobody was
         * listening to; they must not leak into the transfer we are
         * arming for now. Same for a stale completion edge. */
        serial_wire_byte_t stale;
        while (serial_transport_recv(link->transport, &stale)) {
            /* The byte was consumed from the pipe, so the expected
             * sequence advances past it — otherwise the peer's next
             * byte (seq+1) would look out of order. Same resync rule
             * as the out-of-order branch in tick(). */
            link->next_in_seq = (uint8_t)(stale.seq + 1u);
            bump(&link->stats.dropped_idle);
        }
        (void)serial_transport_peer_completed(link->transport);
        link->armed = 1;
    }
    link_send(link);
}

uint8_t serial_link_read_sc(serial_link_t *link) {
    return link ? link->sc : (uint8_t)0x7E;
}

void serial_link_tick(serial_link_t *link, uint32_t cycles) {
    serial_wire_byte_t wire;
    if (!link) {
        return;
    }

    /* 1. Poll the transport — but only while in a transfer. A byte the
     * peer sent earlier (e.g. a slave that armed and is waiting) sits
     * in the pipe until this endpoint starts/arms; draining it while
     * idle would drop a byte that belongs to the next transfer. The
     * pipe holds it; the sender counts a drop only if it sends a
     * second byte into the still-occupied pipe. Bytes that predate
     * this endpoint's arming are dropped at arm time (write_sc), not
     * here. Drain before advancing the clock, so a byte sent earlier
     * in this frame is visible to a transfer completing in this tick. */
    if (link->active || link->armed) {
        while (serial_transport_recv(link->transport, &wire)) {
            if (wire.seq != link->next_in_seq) {
                /* Out of order (or a gap: a byte was lost in transit).
                 * Discard, resync on the next byte. The current
                 * transfer reads $FF; exactly one transfer is lost. */
                bump(&link->stats.dropped_out_of_order);
                link->next_in_seq = (uint8_t)(wire.seq + 1u);
                continue;
            }
            link->next_in_seq++;
            if (link->has_inbound) {
                /* FIFO: a transfer clocks in the OLDEST byte the peer
                 * presented since the last transfer. Over the network
                 * the peer can present several bytes during one master
                 * transfer (it re-arms for the next frame while the
                 * master is still on this one); keeping only the last
                 * one let the next frame's byte overwrite this
                 * frame's byte, desyncing the two sides for good
                 * (host 1000 tries / 0 frames, client 1 frame -- see
                 * the two-process flake). The extras are dropped;
                 * the peer re-presents its byte on its next arm. */
                bump(&link->stats.dropped_overflow);
                continue;
            }
            link->inbound = wire.data;
            link->has_inbound = 1;
        }
    }

    /* A staged byte from a peer that is no longer present is a ghost
     * (cable pulled mid-transfer): drop it, the transfer reads $FF. */
    if (link->has_inbound && link->transport &&
        !serial_transport_peer_present(link->transport)) {
        link->has_inbound = 0;
        bump(&link->stats.stale_dropped);
    }

    /* 2. Advance the master clock. */
    if (link->active) {
        if (cycles >= link->cycles_remaining) {
            link_complete_master(link);
        } else {
            link->cycles_remaining -= cycles;
        }
    }

    /* 3. Slave completion: the peer's clock stopped. Complete only if
     * we were armed AND its byte arrived (i.e. we were armed when it
     * was sent). If we armed after the peer sent, we missed that
     * transfer: stay armed for the next one. */
    if (link->armed &&
        serial_transport_peer_completed(link->transport)) {
        if (link->has_inbound) {
            link_complete_slave(link);
        } else {
            bump(&link->stats.slave_missed_transfers);
        }
    }
}

void serial_link_end_frame(serial_link_t *link) {
    if (!link) {
        return;
    }
    link->frames++;
    /* Safety valve: a staged byte no transfer owns (e.g. the game
     * aborted a transfer after the peer byte arrived). It must not
     * leak into the next transfer. Normally unreachable: an inbound
     * byte is consumed by the transfer that staged it, in the same
     * frame (4096 cycles << 70224 cycles/frame). */
    if (link->has_inbound && !link->active && !link->armed) {
        link->has_inbound = 0;
        bump(&link->stats.stale_dropped);
    }
}

int serial_link_irq_pending(serial_link_t *link) {
    return link ? (link->irq_pending != 0) : 0;
}

void serial_link_ack_irq(serial_link_t *link) {
    if (link) {
        link->irq_pending = 0;
    }
}

uint8_t serial_link_if_mask(serial_link_t *link) {
    return serial_link_irq_pending(link) ? SERIAL_LINK_IRQ_MASK : 0;
}

int serial_link_peer_present(serial_link_t *link) {
    return link ? serial_transport_peer_present(link->transport) : 0;
}

uint32_t serial_link_transfer_cycles(serial_link_t *link) {
    int fast;
    if (!link) {
        return SERIAL_LINK_CYCLES_PER_BYTE;
    }
    fast = link->active ? link->fast_clock
                        : (link->cgb && (link->sc & 0x02));
    return fast ? SERIAL_LINK_CYCLES_PER_BYTE_FAST
                : SERIAL_LINK_CYCLES_PER_BYTE;
}

uint8_t serial_link_exchange(serial_link_t *link, uint8_t byte_out) {
    uint32_t cycles;
    uint8_t sc;
    if (!link) {
        return SERIAL_LINK_NO_PEER_BYTE;
    }
    /* Preserve the CGB fast-clock bit the game selected. */
    sc = (uint8_t)(0x81 | (link->sc & 0x02));
    cycles = serial_link_transfer_cycles(link);
    serial_link_write_sb(link, byte_out);
    serial_link_write_sc(link, sc);
    serial_link_tick(link, cycles);
    return serial_link_read_sb(link);
}

void serial_link_stats(serial_link_t *link, serial_link_stats_t *out) {
    if (!link || !out) {
        return;
    }
    memcpy(out, &link->stats, sizeof(link->stats));
}

int serial_link_transfer_active(serial_link_t *link) {
    return link ? (link->active != 0) : 0;
}

int serial_link_armed_as_slave(serial_link_t *link) {
    return link ? (link->armed != 0) : 0;
}

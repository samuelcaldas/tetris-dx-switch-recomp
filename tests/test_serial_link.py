"""FASE 1 — Adaptador serial virtual (PLANO-2P.md §4).

Host tests (no Switch, no ROM): compile a small C harness against
src/switch/link/ (serial_link.c + transport_mem.c) and assert the
adapter's hardware semantics with two simulated endpoints in one
process (the in-memory transport).

Covered (each is one scenario in the harness, PASS/FAIL in JSON):
  master_slave_exchange  A master 0x29 <-> B slave 0x55, simultaneous
  irq_0058               IRQ fires exactly at transfer end, ack clears
  sc_bit7_and_mask       SC.7 set during / clear after; SC read mask
  ff_no_peer             no transport: master reads $FF, IRQ still fires
  loopback_sequence      known byte sequence round-trips (pair + loopback)
  handshake_29_55        HYPOTHESIS: Tetris 1989 handshake bytes 0x29/0x55
                         (NOT verified for DX; Fase 0 trace pending)
  disconnect             cable pulled mid-match: $FF, peer lost, no crash
  out_of_order           reordered bytes discarded, receiver reads $FF
  cgb_fast_clock         128 cycles CGB fast, 4096 DMG (SC.1 ignored)
  slave_arms_late        slave that joins late misses that transfer
  exchange_api           serial_link_exchange() (plan's single interface)
  disconnect_mid_transfer ghost byte dropped, transfer completes $FF

The C harness is embedded here so the test is self-contained; it is
written to a temp dir, compiled with gcc, run, and its JSON output is
asserted. Uses only the stdlib (unittest) like the other host tests.
"""
import json
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
SRC_LINK = ROOT / "src" / "switch" / "link"

HARNESS_C = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "serial_link.h"
#include "transport_mem.h"

#define FRAME 70224u

/* Lockstep tick: both endpoints advance one frame, then a zero-cycle
 * settle pass so a completion signalled in this frame is observed in
 * this frame regardless of tick order. */
static void tick_frame(serial_link_t *a, serial_link_t *b) {
    serial_link_tick(a, FRAME);
    if (b) serial_link_tick(b, FRAME);
    serial_link_tick(a, 0);
    if (b) serial_link_tick(b, 0);
    serial_link_end_frame(a);
    if (b) serial_link_end_frame(b);
}

static void stats(serial_link_t *l, serial_link_stats_t *s) {
    serial_link_stats(l, s);
}

/* ---- Test-only transport: 2-deep queues, LIFO delivery ------------- */
/* Simulates a network that delivers out of order. Deliberately NOT
 * 1-deep: that is the point — it proves the ADAPTER enforces ordering
 * (seq check), not the transport. */
typedef struct { serial_wire_byte_t q[2]; int len; } ro_queue_t;
typedef struct {
    ro_queue_t ab, ba;
    int complete_ab, complete_ba;
    int connected;
} ro_state_t;
typedef struct { ro_state_t *state; int side; } ro_ctx_t;
typedef struct {
    ro_state_t state;
    ro_ctx_t ctx_a, ctx_b;
    serial_transport_t end_a, end_b;
} ro_pair_t;

static int ro_send(serial_transport_t *t, serial_wire_byte_t byte) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    ro_queue_t *slot;
    if (!ctx || !ctx->state || !ctx->state->connected) return 0;
    slot = (ctx->side == 0) ? &ctx->state->ab : &ctx->state->ba;
    if (slot->len >= 2) return 0;
    slot->q[slot->len++] = byte;
    return 1;
}

static int ro_recv(serial_transport_t *t, serial_wire_byte_t *out) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    ro_queue_t *slot;
    int idx;
    if (!ctx || !ctx->state || !out) return 0;
    slot = (ctx->side == 0) ? &ctx->state->ba : &ctx->state->ab;
    if (slot->len == 0) return 0;
    /* With 2 queued, deliver the NEWER one first: out of order. */
    idx = (slot->len == 2) ? 1 : 0;
    *out = slot->q[idx];
    if (idx == 0 && slot->len == 2) slot->q[0] = slot->q[1];
    slot->len--;
    return 1;
}

static int ro_peer_present(serial_transport_t *t) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    return (ctx && ctx->state && ctx->state->connected) ? 1 : 0;
}

static int ro_peer_completed(serial_transport_t *t) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    int *flag;
    if (!ctx || !ctx->state) return 0;
    flag = (ctx->side == 0) ? &ctx->state->complete_ba
                            : &ctx->state->complete_ab;
    if (*flag) { *flag = 0; return 1; }
    return 0;
}

static void ro_signal_complete(serial_transport_t *t) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    int *flag;
    if (!ctx || !ctx->state || !ctx->state->connected) return;
    flag = (ctx->side == 0) ? &ctx->state->complete_ab
                            : &ctx->state->complete_ba;
    *flag = 1;
}

static void ro_disconnect(serial_transport_t *t) {
    ro_ctx_t *ctx = (ro_ctx_t *)t->ctx;
    if (!ctx || !ctx->state) return;
    ctx->state->connected = 0;
    memset(&ctx->state->ab, 0, sizeof(ctx->state->ab));
    memset(&ctx->state->ba, 0, sizeof(ctx->state->ba));
    ctx->state->complete_ab = 0;
    ctx->state->complete_ba = 0;
}

static void ro_destroy(serial_transport_t *t) {
    ro_ctx_t *ctx;
    ro_pair_t *pair;
    size_t off;
    if (!t || !t->ctx) return;
    ctx = (ro_ctx_t *)t->ctx;
    off = (ctx->side == 0) ? (size_t)((char *)&((ro_pair_t *)0)->ctx_a - (char *)0)
                           : (size_t)((char *)&((ro_pair_t *)0)->ctx_b - (char *)0);
    pair = (ro_pair_t *)((char *)ctx - off);
    free(pair);
}

static const serial_transport_vtable_t ro_vtable = {
    ro_send, ro_recv, ro_peer_present, ro_peer_completed,
    ro_signal_complete, ro_disconnect, ro_destroy,
};

static ro_pair_t *ro_pair_create(void) {
    ro_pair_t *pair = (ro_pair_t *)calloc(1, sizeof(ro_pair_t));
    if (!pair) return NULL;
    pair->state.connected = 1;
    pair->ctx_a.state = &pair->state;
    pair->ctx_a.side = 0;
    pair->ctx_b.state = &pair->state;
    pair->ctx_b.side = 1;
    pair->end_a.vtable = &ro_vtable;
    pair->end_a.ctx = &pair->ctx_a;
    pair->end_b.vtable = &ro_vtable;
    pair->end_b.ctx = &pair->ctx_b;
    return pair;
}

/* ---- Scenarios ------------------------------------------------------ */

static int sc_master_slave_exchange(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    serial_link_stats_t sa, sb;
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80); /* slave arms first */
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81); /* master starts */
    if (!serial_link_irq_pending(a) && !serial_link_irq_pending(b) &&
        (serial_link_read_sc(a) & 0x80) && (serial_link_read_sc(b) & 0x80)) {
        /* pre-tick state sane; fall through */
    } else {
        return 0;
    }
    tick_frame(a, b);
    stats(a, &sa);
    stats(b, &sb);
    ok = (serial_link_read_sb(a) == 0x55) &&
         (serial_link_read_sb(b) == 0x29) &&
         !(serial_link_read_sc(a) & 0x80) &&
         !(serial_link_read_sc(b) & 0x80) &&
         serial_link_irq_pending(a) && serial_link_irq_pending(b) &&
         serial_link_if_mask(a) == 0x08 &&
         sa.transfers_completed == 1 && sb.transfers_completed == 1 &&
         sa.bytes_received == 1 && sb.bytes_received == 1;
    printf("  \"master_slave_exchange\": {\"pass\": %d, \"a_sb\": %d,"
           " \"b_sb\": %d, \"a_irq\": %d, \"b_irq\": %d},\n",
           ok ? 1 : 0, serial_link_read_sb(a), serial_link_read_sb(b),
           serial_link_irq_pending(a), serial_link_irq_pending(b));
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_irq_0058(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    int ok = 1;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    serial_link_tick(a, 100);
    ok &= !serial_link_irq_pending(a) &&
          (serial_link_read_sc(a) & 0x80) &&
          serial_link_transfer_active(a);
    serial_link_tick(a, 3996); /* 100 + 3996 = 4096: exact completion */
    ok &= serial_link_irq_pending(a) &&
          serial_link_if_mask(a) == 0x08 &&
          !(serial_link_read_sc(a) & 0x80) &&
          serial_link_read_sb(a) == 0x55;
    serial_link_tick(b, 0); /* settle: slave completes on master clock */
    ok &= serial_link_irq_pending(b) && serial_link_read_sb(b) == 0x29;
    serial_link_ack_irq(a);
    serial_link_ack_irq(b);
    ok &= !serial_link_irq_pending(a) && !serial_link_irq_pending(b) &&
          serial_link_if_mask(a) == 0x00;
    /* Exact-cycle boundary on a fresh pair: 4095 no IRQ, 4096 IRQ. */
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    pair = serial_mem_pair_create();
    a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    serial_link_tick(a, 4095);
    ok &= !serial_link_irq_pending(a) && serial_link_transfer_active(a);
    serial_link_tick(a, 1);
    ok &= serial_link_irq_pending(a);
    printf("  \"irq_0058\": {\"pass\": %d},\n", ok ? 1 : 0);
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_sc_bit7_and_mask(void) {
    serial_link_t *dmg = serial_link_create(NULL, 0);
    serial_link_t *cgb = serial_link_create(NULL, 1);
    int ok = 1;
    ok &= serial_link_read_sc(dmg) == 0x7E; /* power-on DMG */
    ok &= serial_link_read_sc(cgb) == 0x7F; /* power-on CGB */
    serial_link_write_sc(dmg, 0x00);
    ok &= serial_link_read_sc(dmg) == 0x7E; /* bits 2-6 read 1, bit1 forced */
    serial_link_write_sc(cgb, 0x00);
    ok &= serial_link_read_sc(cgb) == 0x7C;
    serial_link_write_sc(dmg, 0x81);
    ok &= serial_link_read_sc(dmg) == 0xFF; /* 0x7C|0x81, bit1 forced */
    ok &= serial_link_transfer_active(dmg) &&
          !serial_link_armed_as_slave(dmg);
    serial_link_tick(dmg, 4096);
    ok &= serial_link_read_sc(dmg) == 0x7F; /* bit7 cleared on completion */
    ok &= serial_link_read_sb(dmg) == 0xFF; /* no peer */
    serial_link_write_sc(cgb, 0x81);
    ok &= serial_link_read_sc(cgb) == 0xFD;
    serial_link_tick(cgb, 4096);
    ok &= serial_link_read_sc(cgb) == 0x7D;
    serial_link_write_sc(cgb, 0x80);
    ok &= serial_link_armed_as_slave(cgb) &&
          !serial_link_transfer_active(cgb) &&
          (serial_link_read_sc(cgb) & 0x80);
    printf("  \"sc_bit7_and_mask\": {\"pass\": %d},\n", ok ? 1 : 0);
    serial_link_destroy(dmg);
    serial_link_destroy(cgb);
    return ok;
}

static int sc_ff_no_peer(void) {
    serial_link_t *a = serial_link_create(NULL, 1);
    serial_link_stats_t s;
    uint8_t r;
    int ok;
    ok = !serial_link_peer_present(a);
    r = serial_link_exchange(a, 0x29);
    stats(a, &s);
    ok &= (r == 0xFF) && serial_link_irq_pending(a) &&
          !(serial_link_read_sc(a) & 0x80) &&
          s.missed_no_peer == 1 && s.transfers_completed == 1 &&
          s.bytes_received == 0;
    /* Direct register path, same result. */
    serial_link_destroy(a);
    a = serial_link_create(NULL, 1);
    serial_link_write_sb(a, 0xAB);
    serial_link_write_sc(a, 0x81);
    serial_link_tick(a, 4096);
    ok &= serial_link_read_sb(a) == 0xFF && serial_link_irq_pending(a);
    printf("  \"ff_no_peer\": {\"pass\": %d, \"exchange_result\": %d},\n",
           ok ? 1 : 0, r);
    serial_link_destroy(a);
    return ok;
}

static int sc_loopback_sequence(void) {
    static const uint8_t seq[8] = {0x29, 0x55, 0x00, 0xFF,
                                   0xA5, 0x5A, 0x81, 0x7E};
    serial_transport_t *lb = serial_mem_loopback_create();
    serial_link_t *l = serial_link_create(lb, 1);
    serial_link_stats_t s;
    int ok = 1, rounds_ok = 0, i, j;
    for (j = 0; j < 2; j++) { /* same sequence twice: deterministic */
        for (i = 0; i < 8; i++) {
            if (serial_link_exchange(l, seq[i]) != seq[i]) ok = 0;
        }
    }
    stats(l, &s);
    ok &= s.bytes_received == 16 && s.bytes_sent == 16 &&
          s.transfers_completed == 16;
    /* Same sequence through the pair: A sends seq[i], B replies ~seq[i]. */
    serial_link_destroy(l);
    serial_transport_destroy(lb);
    {
        serial_mem_pair_t *pair = serial_mem_pair_create();
        serial_link_t *a =
            serial_link_create(serial_mem_pair_end_a(pair), 1);
        serial_link_t *b =
            serial_link_create(serial_mem_pair_end_b(pair), 1);
        for (i = 0; i < 8; i++) {
            serial_link_write_sb(b, (uint8_t)~seq[i]);
            serial_link_write_sc(b, 0x80);
            serial_link_write_sb(a, seq[i]);
            serial_link_write_sc(a, 0x81);
            tick_frame(a, b);
            if (serial_link_read_sb(a) == (uint8_t)~seq[i] &&
                serial_link_read_sb(b) == seq[i] &&
                serial_link_irq_pending(a) && serial_link_irq_pending(b)) {
                rounds_ok++;
            }
            serial_link_ack_irq(a);
            serial_link_ack_irq(b);
        }
        ok &= rounds_ok == 8;
        serial_link_destroy(a);
        serial_link_destroy(b);
        serial_mem_pair_destroy(pair);
    }
    printf("  \"loopback_sequence\": {\"pass\": %d, \"rounds_ok\": %d,"
           " \"loopback_received\": %u},\n",
           ok ? 1 : 0, rounds_ok, s.bytes_received);
    return ok;
}

static int sc_handshake_29_55(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    tick_frame(a, b);
    ok = (serial_link_read_sb(a) == 0x55) &&
         (serial_link_read_sb(b) == 0x29);
    printf("  \"handshake_29_55\": {\"pass\": %d, \"a_sb\": %d, \"b_sb\": %d,"
           " \"hypothesis\": \"Tetris 1989 handshake bytes 0x29/0x55 -"
           " NOT verified for Tetris DX; Fase 0 trace pending\"},\n",
           ok ? 1 : 0, serial_link_read_sb(a), serial_link_read_sb(b));
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_disconnect(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    serial_link_stats_t sa;
    uint8_t r;
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    tick_frame(a, b);
    ok = (serial_link_read_sb(a) == 0x55);
    serial_link_ack_irq(a);
    serial_link_ack_irq(b);
    serial_transport_disconnect(serial_mem_pair_end_b(pair));
    ok &= !serial_link_peer_present(a) && !serial_link_peer_present(b);
    r = serial_link_exchange(a, 0x11);
    stats(a, &sa);
    ok &= (r == 0xFF) && sa.missed_no_peer >= 1 &&
          sa.transfers_completed == 2 && sa.dropped_send_full >= 1;
    /* Slave stays armed, no clock, no IRQ: it waits, like hardware. */
    serial_link_write_sb(b, 0x22);
    serial_link_write_sc(b, 0x80);
    tick_frame(a, b);
    ok &= serial_link_armed_as_slave(b) && !serial_link_irq_pending(b);
    printf("  \"disconnect\": {\"pass\": %d, \"exchange_after\": %d,"
           " \"missed_no_peer\": %u},\n",
           ok ? 1 : 0, r, sa.missed_no_peer);
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_out_of_order(void) {
    ro_pair_t *pair = ro_pair_create();
    serial_link_t *a = serial_link_create(&pair->end_a, 1);
    serial_link_t *b = serial_link_create(&pair->end_b, 1);
    serial_link_stats_t sa;
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80); /* sends seq 0 */
    serial_link_write_sb(b, 0xAA);
    serial_link_write_sc(b, 0x80); /* re-arms, sends seq 1 */
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    tick_frame(a, b);
    stats(a, &sa);
    ok = (serial_link_read_sb(a) == 0xFF) &&
         sa.dropped_out_of_order == 2 && sa.missed_late_peer == 1 &&
         (serial_link_read_sb(b) == 0x29) && serial_link_irq_pending(b);
    printf("  \"out_of_order\": {\"pass\": %d, \"a_sb\": %d,"
           " \"dropped_out_of_order\": %u, \"b_sb\": %d},\n",
           ok ? 1 : 0, serial_link_read_sb(a), sa.dropped_out_of_order,
           serial_link_read_sb(b));
    serial_link_destroy(a);
    serial_link_destroy(b);
    free(pair);
    return ok;
}

static int sc_cgb_fast_clock(void) {
    serial_transport_t *lb = serial_mem_loopback_create();
    serial_link_t *cgb = serial_link_create(lb, 1);
    serial_link_t *dmg = serial_link_create(lb, 0);
    int ok = 1;
    /* CGB fast: SC=0x83 completes in 128 cycles. */
    serial_link_write_sb(cgb, 0x42);
    serial_link_write_sc(cgb, 0x83);
    ok &= serial_link_transfer_cycles(cgb) == 128;
    serial_link_tick(cgb, 127);
    ok &= serial_link_transfer_active(cgb) && !serial_link_irq_pending(cgb);
    serial_link_tick(cgb, 1);
    ok &= serial_link_irq_pending(cgb) && serial_link_read_sb(cgb) == 0x42;
    /* DMG: SC.1 is ignored for timing, still 4096 cycles. */
    serial_link_write_sb(dmg, 0x42);
    serial_link_write_sc(dmg, 0x83);
    ok &= serial_link_transfer_cycles(dmg) == 4096;
    ok &= serial_link_read_sc(dmg) == 0xFF; /* bit1 reads as 1 on DMG */
    serial_link_tick(dmg, 4095);
    ok &= serial_link_transfer_active(dmg) && !serial_link_irq_pending(dmg);
    serial_link_tick(dmg, 1);
    ok &= serial_link_irq_pending(dmg) && serial_link_read_sb(dmg) == 0x42;
    printf("  \"cgb_fast_clock\": {\"pass\": %d},\n", ok ? 1 : 0);
    serial_link_destroy(cgb);
    serial_link_destroy(dmg);
    serial_transport_destroy(lb);
    return ok;
}

static int sc_slave_arms_late(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    serial_link_stats_t sb;
    int ok;
    /* Round 1: master alone. Slave never arms: no IRQ on B. */
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    tick_frame(a, b);
    ok = (serial_link_read_sb(a) == 0xFF) && serial_link_irq_pending(a) &&
         !serial_link_irq_pending(b) && !serial_link_armed_as_slave(b);
    serial_link_ack_irq(a);
    /* Round 2: slave arms now. Its stale round-1 byte must NOT leak. */
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x77);
    serial_link_write_sc(a, 0x81);
    tick_frame(a, b);
    stats(b, &sb);
    ok &= (serial_link_read_sb(a) == 0x55) &&
          (serial_link_read_sb(b) == 0x77) &&
          serial_link_irq_pending(a) && serial_link_irq_pending(b) &&
          sb.dropped_idle == 1;
    printf("  \"slave_arms_late\": {\"pass\": %d, \"a_sb\": %d,"
           " \"b_sb\": %d, \"b_dropped_idle\": %u},\n",
           ok ? 1 : 0, serial_link_read_sb(a), serial_link_read_sb(b),
           sb.dropped_idle);
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_exchange_api(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    uint8_t r;
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80); /* slave arms, waits for the clock */
    r = serial_link_exchange(a, 0x29); /* master: one synchronous exchange */
    ok = (r == 0x55) && serial_link_irq_pending(a);
    serial_link_tick(b, 0); /* slave observes the completion */
    ok &= (serial_link_read_sb(b) == 0x29) && serial_link_irq_pending(b);
    printf("  \"exchange_api\": {\"pass\": %d, \"result\": %d},\n",
           ok ? 1 : 0, r);
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

static int sc_disconnect_mid_transfer(void) {
    serial_mem_pair_t *pair = serial_mem_pair_create();
    serial_link_t *a = serial_link_create(serial_mem_pair_end_a(pair), 1);
    serial_link_t *b = serial_link_create(serial_mem_pair_end_b(pair), 1);
    serial_link_stats_t sa;
    int ok;
    serial_link_write_sb(b, 0x55);
    serial_link_write_sc(b, 0x80);
    serial_link_write_sb(a, 0x29);
    serial_link_write_sc(a, 0x81);
    serial_link_tick(a, 1); /* master stages the peer byte, mid-transfer */
    serial_transport_disconnect(serial_mem_pair_end_b(pair));
    serial_link_tick(a, 1); /* ghost byte dropped: peer is gone */
    stats(a, &sa);
    ok = (sa.stale_dropped == 1);
    serial_link_tick(a, 4094); /* finish the transfer */
    stats(a, &sa);
    ok &= (serial_link_read_sb(a) == 0xFF) && sa.missed_no_peer == 1 &&
          serial_link_irq_pending(a);
    tick_frame(a, b);
    ok &= serial_link_armed_as_slave(b) && !serial_link_irq_pending(b);
    printf("  \"disconnect_mid_transfer\": {\"pass\": %d,"
           " \"stale_dropped\": %u, \"a_sb\": %d},\n",
           ok ? 1 : 0, sa.stale_dropped, serial_link_read_sb(a));
    serial_link_destroy(a);
    serial_link_destroy(b);
    serial_mem_pair_destroy(pair);
    return ok;
}

int main(void) {
    int total = 0, passed = 0;
    printf("{\n");
    total++; passed += sc_master_slave_exchange();
    total++; passed += sc_irq_0058();
    total++; passed += sc_sc_bit7_and_mask();
    total++; passed += sc_ff_no_peer();
    total++; passed += sc_loopback_sequence();
    total++; passed += sc_handshake_29_55();
    total++; passed += sc_disconnect();
    total++; passed += sc_out_of_order();
    total++; passed += sc_cgb_fast_clock();
    total++; passed += sc_slave_arms_late();
    total++; passed += sc_exchange_api();
    total++; passed += sc_disconnect_mid_transfer();
    printf("  \"total\": %d,\n  \"passed\": %d\n}\n", total, passed);
    return (passed == total) ? 0 : 1;
}
"""


class TestSerialLink(unittest.TestCase):
    """FASE 1 — adaptador serial virtual: semântica GB via harness C."""

    @classmethod
    def setUpClass(cls):
        cls._tmp = tempfile.mkdtemp(prefix="tdx-serial-link-")
        harness_c = pathlib.Path(cls._tmp) / "harness_serial_link.c"
        harness_c.write_text(HARNESS_C, encoding="utf-8")
        exe = pathlib.Path(cls._tmp) / "harness_serial_link"
        cc = subprocess.run(
            ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
             "-I", str(SRC_LINK),
             str(harness_c),
             str(SRC_LINK / "serial_link.c"),
             str(SRC_LINK / "transport_mem.c"),
             "-o", str(exe)],
            capture_output=True, text=True)
        if cc.returncode != 0:
            raise AssertionError(f"harness compile failed:\n{cc.stderr}")
        run = subprocess.run([str(exe)], capture_output=True, text=True)
        cls.output = run.stdout
        cls.returncode = run.returncode
        try:
            cls.result = json.loads(run.stdout)
        except json.JSONDecodeError:
            raise AssertionError(
                f"harness output is not JSON (rc={run.returncode}):\n"
                f"{run.stdout}\n{run.stderr}")
        if run.returncode != 0:
            raise AssertionError(
                f"harness exited {run.returncode}:\n{run.stdout}")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls._tmp, ignore_errors=True)

    def _case(self, name):
        case = self.result.get(name)
        self.assertIsNotNone(case, f"scenario {name} missing from harness")
        self.assertEqual(case.get("pass"), 1,
                         f"scenario {name} FAILED: {case}")
        return case

    def test_master_slave_simultaneous_exchange(self):
        case = self._case("master_slave_exchange")
        self.assertEqual(case["a_sb"], 0x55)
        self.assertEqual(case["b_sb"], 0x29)
        self.assertEqual(case["a_irq"], 1)
        self.assertEqual(case["b_irq"], 1)

    def test_irq_0058_exact_timing(self):
        self._case("irq_0058")

    def test_sc_bit7_and_read_mask(self):
        self._case("sc_bit7_and_mask")

    def test_ff_without_peer(self):
        case = self._case("ff_no_peer")
        self.assertEqual(case["exchange_result"], 0xFF)

    def test_loopback_known_sequence(self):
        case = self._case("loopback_sequence")
        self.assertEqual(case["rounds_ok"], 8)
        self.assertEqual(case["loopback_received"], 16)

    def test_handshake_29_55_hypothesis(self):
        # HYPOTHESIS (Tetris 1989 values) — NOT verified for Tetris DX.
        # The trace in Fase 0 (docs/PROTOCOLO-2P-DX.md) decides the real
        # handshake; this test only proves the adapter moves the bytes.
        case = self._case("handshake_29_55")
        self.assertEqual(case["a_sb"], 0x55)
        self.assertEqual(case["b_sb"], 0x29)
        self.assertIn("NOT verified", case["hypothesis"])

    def test_disconnect_simulated(self):
        case = self._case("disconnect")
        self.assertEqual(case["exchange_after"], 0xFF)
        self.assertGreaterEqual(case["missed_no_peer"], 1)

    def test_out_of_order_byte_discarded(self):
        case = self._case("out_of_order")
        self.assertEqual(case["a_sb"], 0xFF)
        self.assertEqual(case["dropped_out_of_order"], 2)
        self.assertEqual(case["b_sb"], 0x29)

    def test_cgb_fast_clock(self):
        self._case("cgb_fast_clock")

    def test_slave_arms_late_misses_transfer(self):
        case = self._case("slave_arms_late")
        self.assertEqual(case["a_sb"], 0x55)
        self.assertEqual(case["b_sb"], 0x77)
        self.assertEqual(case["b_dropped_idle"], 1)

    def test_exchange_api(self):
        case = self._case("exchange_api")
        self.assertEqual(case["result"], 0x55)

    def test_disconnect_mid_transfer(self):
        case = self._case("disconnect_mid_transfer")
        self.assertEqual(case["stale_dropped"], 1)
        self.assertEqual(case["a_sb"], 0xFF)

    def test_all_scenarios_pass(self):
        self.assertEqual(self.result["passed"], self.result["total"])
        self.assertEqual(self.result["total"], 12)


if __name__ == "__main__":
    unittest.main()

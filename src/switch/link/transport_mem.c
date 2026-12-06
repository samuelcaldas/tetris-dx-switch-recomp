/**
 * @file transport_mem.c
 * @brief In-memory transport (see transport_mem.h). Pure C99, no I/O.
 */

#include "transport_mem.h"

#include <stdlib.h>
#include <string.h>

/* One byte per direction: the cable holds one byte (see transport.h). */
typedef struct {
    int occupied;
    serial_wire_byte_t byte;
} mem_slot_t;

typedef struct {
    mem_slot_t ab;       /* A -> B */
    mem_slot_t ba;       /* B -> A */
    int complete_ab;     /* A signalled completion; B consumes it. */
    int complete_ba;     /* B signalled completion; A consumes it. */
    int connected;
} mem_pair_state_t;

typedef struct {
    mem_pair_state_t *state;
    int side; /* 0 = A, 1 = B */
} mem_end_ctx_t;

struct serial_mem_pair {
    mem_pair_state_t state;
    mem_end_ctx_t ctx_a;
    mem_end_ctx_t ctx_b;
    serial_transport_t end_a;
    serial_transport_t end_b;
};

/* -- Pair vtable ------------------------------------------------------ */

static int mem_send(serial_transport_t *t, serial_wire_byte_t byte) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    mem_slot_t *slot;
    if (!ctx || !ctx->state || !ctx->state->connected) {
        return 0;
    }
    slot = (ctx->side == 0) ? &ctx->state->ab : &ctx->state->ba;
    if (slot->occupied) {
        return 0; /* Pipe full: previous byte unconsumed. Drop, don't queue. */
    }
    slot->byte = byte;
    slot->occupied = 1;
    return 1;
}

static int mem_recv(serial_transport_t *t, serial_wire_byte_t *out) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    mem_slot_t *slot;
    if (!ctx || !ctx->state || !out) {
        return 0;
    }
    slot = (ctx->side == 0) ? &ctx->state->ba : &ctx->state->ab;
    if (!slot->occupied) {
        return 0;
    }
    *out = slot->byte;
    slot->occupied = 0;
    return 1;
}

static int mem_peer_present(serial_transport_t *t) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    return (ctx && ctx->state && ctx->state->connected) ? 1 : 0;
}

static int mem_peer_completed(serial_transport_t *t) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    int *flag;
    if (!ctx || !ctx->state) {
        return 0;
    }
    flag = (ctx->side == 0) ? &ctx->state->complete_ba
                            : &ctx->state->complete_ab;
    if (*flag) {
        *flag = 0; /* Edge: consumed on read. */
        return 1;
    }
    return 0;
}

static void mem_signal_complete(serial_transport_t *t) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    int *flag;
    if (!ctx || !ctx->state || !ctx->state->connected) {
        return;
    }
    flag = (ctx->side == 0) ? &ctx->state->complete_ab
                            : &ctx->state->complete_ba;
    *flag = 1;
}

static void mem_disconnect(serial_transport_t *t) {
    mem_end_ctx_t *ctx = (mem_end_ctx_t *)t->ctx;
    if (!ctx || !ctx->state) {
        return;
    }
    /* Pull the cable: both sides see peer_present() == 0 and any
     * in-flight staged byte is discarded. Terminal. */
    ctx->state->connected = 0;
    memset(&ctx->state->ab, 0, sizeof(ctx->state->ab));
    memset(&ctx->state->ba, 0, sizeof(ctx->state->ba));
    ctx->state->complete_ab = 0;
    ctx->state->complete_ba = 0;
}

static void mem_destroy(serial_transport_t *t) {
    /* Destroying either end destroys the whole pair: the ends share
     * one state block and one allocation. Do not use the other end
     * afterwards. The pair pointer is recovered from the ctx. */
    mem_end_ctx_t *ctx;
    serial_mem_pair_t *pair;
    if (!t || !t->ctx) {
        return;
    }
    ctx = (mem_end_ctx_t *)t->ctx;
    pair = (serial_mem_pair_t *)((char *)ctx -
                                 ((ctx->side == 0)
                                      ? offsetof(serial_mem_pair_t, ctx_a)
                                      : offsetof(serial_mem_pair_t, ctx_b)));
    free(pair);
}

static const serial_transport_vtable_t mem_vtable = {
    mem_send, mem_recv, mem_peer_present, mem_peer_completed,
    mem_signal_complete, mem_disconnect, mem_destroy,
};

serial_mem_pair_t *serial_mem_pair_create(void) {
    serial_mem_pair_t *pair =
        (serial_mem_pair_t *)calloc(1, sizeof(serial_mem_pair_t));
    if (!pair) {
        return NULL;
    }
    pair->state.connected = 1;
    pair->ctx_a.state = &pair->state;
    pair->ctx_a.side = 0;
    pair->ctx_b.state = &pair->state;
    pair->ctx_b.side = 1;
    pair->end_a.vtable = &mem_vtable;
    pair->end_a.ctx = &pair->ctx_a;
    pair->end_b.vtable = &mem_vtable;
    pair->end_b.ctx = &pair->ctx_b;
    return pair;
}

serial_transport_t *serial_mem_pair_end_a(serial_mem_pair_t *pair) {
    return pair ? &pair->end_a : NULL;
}

serial_transport_t *serial_mem_pair_end_b(serial_mem_pair_t *pair) {
    return pair ? &pair->end_b : NULL;
}

void serial_mem_pair_destroy(serial_mem_pair_t *pair) {
    free(pair);
}

/* -- Loopback vtable -------------------------------------------------- */

typedef struct {
    serial_transport_t transport; /* Must be first: ctx points at this. */
    mem_slot_t slot;
    int complete;
    int connected;
} mem_loopback_t;

static int loopback_send(serial_transport_t *t, serial_wire_byte_t byte) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    if (!lb || !lb->connected || lb->slot.occupied) {
        return 0;
    }
    lb->slot.byte = byte;
    lb->slot.occupied = 1;
    return 1;
}

static int loopback_recv(serial_transport_t *t, serial_wire_byte_t *out) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    if (!lb || !out || !lb->slot.occupied) {
        return 0;
    }
    *out = lb->slot.byte;
    lb->slot.occupied = 0;
    return 1;
}

static int loopback_peer_present(serial_transport_t *t) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    return (lb && lb->connected) ? 1 : 0;
}

static int loopback_peer_completed(serial_transport_t *t) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    if (!lb || !lb->complete) {
        return 0;
    }
    lb->complete = 0;
    return 1;
}

static void loopback_signal_complete(serial_transport_t *t) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    if (lb && lb->connected) {
        lb->complete = 1;
    }
}

static void loopback_disconnect(serial_transport_t *t) {
    mem_loopback_t *lb = (mem_loopback_t *)t->ctx;
    if (!lb) {
        return;
    }
    lb->connected = 0;
    memset(&lb->slot, 0, sizeof(lb->slot));
    lb->complete = 0;
}

static void loopback_destroy(serial_transport_t *t) {
    if (t) {
        free(t->ctx);
    }
}

static const serial_transport_vtable_t loopback_vtable = {
    loopback_send, loopback_recv, loopback_peer_present,
    loopback_peer_completed, loopback_signal_complete, loopback_disconnect,
    loopback_destroy,
};

serial_transport_t *serial_mem_loopback_create(void) {
    mem_loopback_t *lb =
        (mem_loopback_t *)calloc(1, sizeof(mem_loopback_t));
    if (!lb) {
        return NULL;
    }
    lb->connected = 1;
    lb->transport.vtable = &loopback_vtable;
    lb->transport.ctx = lb;
    return &lb->transport;
}

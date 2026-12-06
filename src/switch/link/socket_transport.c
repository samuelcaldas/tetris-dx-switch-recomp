/**
 * @file socket_transport.c
 * @brief Transporte fallback por sockets UDP — ver socket_transport.h.
 *
 * Compila no host (POSIX) e no Switch (bsd:s; socketInitializeDefault
 * é libnx — no host vira no-op). A descoberta é síncrona e bloqueante;
 * o jogo em si nunca bloqueia: depois de conectado, tudo é
 * não-bloqueante via link_net (dreno com MSG_DONTWAIT).
 */

#include "socket_transport.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef __SWITCH__
#include <switch.h>
#endif
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "link_config.h"
#include "link_net.h"
#include "link_packet.h"

typedef struct {
    serial_transport_t transport; /* precisa ser o primeiro campo */
    link_net_t* net;
    int fd; /* socket; dono é o link_net depois de criado */
    int is_host;
#ifdef __SWITCH__
    int sockets_inited;
#endif
} socket_ctx_t;

/* -- vtable: tudo delega ao link_net ------------------------------- */

static int socket_send(serial_transport_t* t, serial_wire_byte_t byte) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_send(ctx->net, byte) : 0;
}

static int socket_recv(serial_transport_t* t, serial_wire_byte_t* out) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_recv(ctx->net, out) : 0;
}

static int socket_peer_present(serial_transport_t* t) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_peer_present(ctx->net) : 0;
}

static int socket_peer_completed(serial_transport_t* t) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_peer_completed(ctx->net) : 0;
}

static void socket_signal_complete(serial_transport_t* t) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    if (ctx && ctx->net) link_net_signal_complete(ctx->net);
}

static void socket_disconnect(serial_transport_t* t) {
    socket_ctx_t* ctx = (socket_ctx_t*)t->ctx;
    if (ctx && ctx->net) link_net_disconnect(ctx->net);
}

static void socket_destroy(serial_transport_t* t) {
    socket_ctx_t* ctx;
    if (!t || !t->ctx) return;
    ctx = (socket_ctx_t*)t->ctx;
    if (ctx->net) {
        link_net_destroy(ctx->net); /* fecha o fd */
        ctx->net = NULL;
        ctx->fd = -1;
    } else if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
#ifdef __SWITCH__
    if (ctx->sockets_inited) {
        socketExit();
        ctx->sockets_inited = 0;
    }
#endif
    free(ctx);
}

static const serial_transport_vtable_t socket_vtable = {
    socket_send, socket_recv, socket_peer_present, socket_peer_completed,
    socket_signal_complete, socket_disconnect, socket_destroy,
};

/* -- helpers de socket ---------------------------------------------- */

static int socket_open_bound(uint16_t port, int broadcast) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr;
    int opt = 1;
    if (fd < 0) return -1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const void*)&opt,
                     sizeof(opt));
    if (broadcast) {
        (void)setsockopt(fd, SOL_SOCKET, SO_BROADCAST, (const void*)&opt,
                         sizeof(opt));
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Espera legível no fd por até timeout_ms (>= 0). 1 = legível, 0 =
 * timeout, -1 = erro. */
static int socket_wait_readable(int fd, int timeout_ms) {
    fd_set set;
    struct timeval tv;
    int rc;
    FD_ZERO(&set);
    FD_SET(fd, &set);
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    do {
        rc = select(fd + 1, &set, NULL, NULL, &tv);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

static uint32_t make_session_id(uint32_t wanted) {
    static uint32_t counter = 0;
    uint64_t now;
    if (wanted != 0) return wanted;
    /* Sem RNG de propósito criptográfico aqui: o session_id só
     * distingue dois hosts por perto. relógio + contador basta. */
    now = link_now_ms();
    counter += 0x9E3779B9u;
    return (uint32_t)(now & 0xFFFFFFFFu) ^ counter ^ 0x5458444Cu;
}

static size_t build_hello(int is_host,
                          uint32_t session_id, uint8_t* out, size_t cap) {
    LinkAdvertise adv;
    uint8_t adv_buf[TETRISDX_LINK_ADVERTISE_SIZE];
    memset(&adv, 0, sizeof(adv));
    adv.session_id = session_id;
    adv.scene_id = (uint16_t)TETRISDX_LINK_LDN_SCENE_ID;
    adv.comm_version = (uint16_t)TETRISDX_LINK_LDN_COMM_VERSION;
    adv.role = is_host ? (uint8_t)LINK_ADVERTISE_ROLE_HOST
                       : (uint8_t)LINK_ADVERTISE_ROLE_CLIENT;
    adv.flags = 0;
    adv.reserved = 0;
    if (link_advertise_encode(&adv, adv_buf, sizeof(adv_buf)) == 0) {
        return 0;
    }
    return link_packet_encode(TETRISDX_LINK_PKT_HELLO, 0, adv_buf,
                              sizeof(adv_buf), out, cap);
}

static int parse_hello(const uint8_t* buf, size_t len, LinkAdvertise* adv) {
    uint8_t type = 0;
    uint32_t seq = 0;
    const uint8_t* payload = NULL;
    size_t payload_len = 0;
    if (link_packet_decode(buf, len, &type, &seq, &payload,
                           &payload_len) != 0) {
        return 0;
    }
    if (type != TETRISDX_LINK_PKT_HELLO) return 0;
    if (link_advertise_decode(payload, payload_len, adv) != 0) return 0;
    if (adv->scene_id != (uint16_t)TETRISDX_LINK_LDN_SCENE_ID) return 0;
    if (adv->comm_version != (uint16_t)TETRISDX_LINK_LDN_COMM_VERSION) {
        return 0;
    }
    return 1;
}

static serial_transport_t* socket_wrap(int fd, int is_host
#ifdef __SWITCH__
                                       ,
                                       int sockets_inited
#endif
) {
    socket_ctx_t* ctx = (socket_ctx_t*)calloc(1, sizeof(socket_ctx_t));
    if (!ctx) {
        close(fd);
        return NULL;
    }
    ctx->transport.vtable = &socket_vtable;
    ctx->transport.ctx = ctx;
    ctx->net = NULL;
    ctx->fd = fd;
    ctx->is_host = is_host;
#ifdef __SWITCH__
    ctx->sockets_inited = sockets_inited;
#endif
    return &ctx->transport;
}

/* -- descoberta ------------------------------------------------------ */

/* Host: beacons até um HELLO de cliente chegar, ou o prazo estourar.
 * Em sucesso, *peer_out é o endereço do cliente. */
static int socket_discover_host(int fd, const LinkSocketOptions* opts,
                                uint32_t session_id,
                                struct sockaddr_in* peer_out) {
    uint64_t deadline =
        link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    struct sockaddr_in dest;
    uint8_t hello[TETRISDX_LINK_MAX_PACKET_SIZE];
    size_t hello_len;
    memset(&dest, 0, sizeof(dest));
    dest.sin_family = AF_INET;
    dest.sin_port = htons(opts->remote_port);
    if (inet_pton(AF_INET, opts->broadcast_addr, &dest.sin_addr) != 1) {
        return 0;
    }
    hello_len = build_hello(1, session_id, hello, sizeof(hello));
    if (hello_len == 0) return 0;
    for (;;) {
        uint64_t now = link_now_ms();
        int wait_ms;
        if (now >= deadline) return 0;
        /* Beacon e depois escuta até o próximo beacon (ou o prazo). */
        (void)sendto(fd, hello, hello_len, 0,
                     (const struct sockaddr*)&dest, sizeof(dest));
        wait_ms = TETRISDX_LINK_BEACON_INTERVAL_MS;
        if (now + (uint64_t)wait_ms > deadline) {
            wait_ms = (int)(deadline - now);
        }
        if (socket_wait_readable(fd, wait_ms) <= 0) continue;
        for (;;) {
            uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t rc = recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT,
                                  (struct sockaddr*)&from, &from_len);
            LinkAdvertise adv;
            if (rc <= 0) break;
            if (!parse_hello(buf, (size_t)rc, &adv)) continue;
            if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_CLIENT) continue;
            /* Cliente achado: responde com HELLO (ele precisa do
             * nosso endereço também) e fecha a descoberta. */
            (void)sendto(fd, hello, hello_len, 0,
                         (const struct sockaddr*)&from, sizeof(from));
            *peer_out = from;
            return 1;
        }
    }
}

/* Cliente: escuta HELLOs de host (ou fala direto no modo direto).
 * Em sucesso, *peer_out é o endereço do host. */
static int socket_discover_client(int fd, const LinkSocketOptions* opts,
                                  uint32_t session_id,
                                  struct sockaddr_in* peer_out) {
    uint64_t deadline =
        link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    uint8_t hello[TETRISDX_LINK_MAX_PACKET_SIZE];
    size_t hello_len = build_hello(0, session_id, hello,
                                   sizeof(hello));
    if (hello_len == 0) return 0;
    if (opts->peer_host != NULL) {
        /* Modo direto: HELLO direto ao host conhecido. */
        struct sockaddr_in dest;
        memset(&dest, 0, sizeof(dest));
        dest.sin_family = AF_INET;
        dest.sin_port = htons(opts->peer_port);
        if (inet_pton(AF_INET, opts->peer_host, &dest.sin_addr) != 1) {
            return 0;
        }
        (void)sendto(fd, hello, hello_len, 0,
                     (const struct sockaddr*)&dest, sizeof(dest));
        *peer_out = dest;
        /* Confirma que o host respondeu (qualquer HELLO dele vale). */
        for (;;) {
            uint64_t now = link_now_ms();
            int wait_ms;
            if (now >= deadline) return 0;
            wait_ms = (int)(deadline - now);
            if (wait_ms > TETRISDX_LINK_BEACON_INTERVAL_MS) {
                wait_ms = TETRISDX_LINK_BEACON_INTERVAL_MS;
            }
            if (socket_wait_readable(fd, wait_ms) <= 0) {
                /* Reenvia o HELLO direto a cada intervalo. */
                (void)sendto(fd, hello, hello_len, 0,
                             (const struct sockaddr*)&dest, sizeof(dest));
                continue;
            }
            for (;;) {
                uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
                struct sockaddr_in from;
                socklen_t from_len = sizeof(from);
                ssize_t rc = recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT,
                                      (struct sockaddr*)&from, &from_len);
                LinkAdvertise adv;
                if (rc <= 0) break;
                if (!parse_hello(buf, (size_t)rc, &adv)) continue;
                if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_HOST) {
                    continue;
                }
                *peer_out = from;
                return 1;
            }
        }
    }
    /* Modo broadcast: escuta beacons; responde ao primeiro host. */
    for (;;) {
        uint64_t now = link_now_ms();
        int wait_ms;
        if (now >= deadline) return 0;
        wait_ms = (int)(deadline - now);
        if (wait_ms > TETRISDX_LINK_BEACON_INTERVAL_MS) {
            wait_ms = TETRISDX_LINK_BEACON_INTERVAL_MS;
        }
        if (socket_wait_readable(fd, wait_ms) <= 0) continue;
        for (;;) {
            uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t rc = recvfrom(fd, buf, sizeof(buf), MSG_DONTWAIT,
                                  (struct sockaddr*)&from, &from_len);
            LinkAdvertise adv;
            if (rc <= 0) break;
            if (!parse_hello(buf, (size_t)rc, &adv)) continue;
            if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_HOST) continue;
            (void)sendto(fd, hello, hello_len, 0,
                         (const struct sockaddr*)&from, sizeof(from));
            *peer_out = from;
            return 1;
        }
    }
}

static void fill_defaults(const LinkSocketOptions* in,
                          LinkSocketOptions* out) {
    memset(out, 0, sizeof(*out));
    out->local_port = TETRISDX_LINK_SOCKET_PORT;
    out->remote_port = TETRISDX_LINK_SOCKET_PORT;
    out->broadcast_addr = TETRISDX_LINK_SOCKET_BROADCAST_ADDR;
    out->peer_host = NULL;
    out->peer_port = TETRISDX_LINK_SOCKET_PORT;
    out->discover_timeout_ms = TETRISDX_LINK_DISCOVER_TIMEOUT_MS;
    out->session_id = 0;
    if (!in) return;
    if (in->local_port != 0) out->local_port = in->local_port;
    if (in->remote_port != 0) out->remote_port = in->remote_port;
    if (in->broadcast_addr != NULL) out->broadcast_addr = in->broadcast_addr;
    if (in->peer_host != NULL) out->peer_host = in->peer_host;
    if (in->peer_port != 0) out->peer_port = in->peer_port;
    if (in->discover_timeout_ms > 0) {
        out->discover_timeout_ms = in->discover_timeout_ms;
    }
    if (in->session_id != 0) out->session_id = in->session_id;
}

void socket_transport_default_options(LinkSocketOptions* opts) {
    if (!opts) return;
    fill_defaults(NULL, opts);
}

static serial_transport_t* socket_create(int is_host,
                                         const LinkSocketOptions* in_opts) {
    LinkSocketOptions opts;
    int fd = -1;
    struct sockaddr_in peer;
    uint32_t session_id;
    serial_transport_t* t = NULL;
    socket_ctx_t* ctx = NULL;
#ifdef __SWITCH__
    int sockets_inited = 0;
    Result rc = socketInitializeDefault();
    if (R_FAILED(rc)) return NULL;
    sockets_inited = 1;
#endif
    fill_defaults(in_opts, &opts);
    session_id = make_session_id(opts.session_id);
    fd = socket_open_bound(opts.local_port, 1);
    if (fd < 0) goto fail;
    memset(&peer, 0, sizeof(peer));
    if (is_host) {
        if (!socket_discover_host(fd, &opts, session_id, &peer)) {
            goto fail;
        }
    } else {
        if (!socket_discover_client(fd, &opts, session_id, &peer)) {
            goto fail;
        }
    }
#ifdef __SWITCH__
    t = socket_wrap(fd, is_host, sockets_inited);
#else
    t = socket_wrap(fd, is_host);
#endif
    if (!t) goto fail;
    ctx = (socket_ctx_t*)t->ctx;
    ctx->net = link_net_create(fd, &peer);
    if (!ctx->net) {
        serial_transport_destroy(t);
        return NULL;
    }
    return t;
fail:
    if (fd >= 0) close(fd);
#ifdef __SWITCH__
    if (sockets_inited) socketExit();
#endif
    return NULL;
}

serial_transport_t* socket_transport_create_host(
    const LinkSocketOptions* opts) {
    return socket_create(1, opts);
}

serial_transport_t* socket_transport_create_client(
    const LinkSocketOptions* opts) {
    return socket_create(0, opts);
}

#ifdef TETRISDX_LINK_TEST_FAULTS
void socket_transport_set_test_drop(serial_transport_t* t, int drop_next) {
    socket_ctx_t* ctx;
    if (!t || !t->ctx) return;
    ctx = (socket_ctx_t*)t->ctx;
    if (ctx->net) link_net_set_test_drop(ctx->net, drop_next);
}
#endif

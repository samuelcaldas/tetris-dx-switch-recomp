/**
 * @file socket_transport.c
 * @brief Transporte fallback por sockets UDP — ver socket_transport.h.
 *
 * Compila no host (POSIX) e no Switch (bsd:s; socketInitializeDefault
 * é libnx — no host vira no-op). A descoberta é síncrona e bloqueante;
 * o jogo em si nunca bloqueia: depois de conectado, tudo é
 * não-bloqueante via link_net (fd marcado O_NONBLOCK, dreno com
 * recvfrom(..., 0, ...); ver link_socket_set_nonblocking em
 * link_net.h — MSG_DONTWAIT não pode ser usado, some quando
 * _POSIX_C_SOURCE é definido).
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
#ifndef __SWITCH__
#include <sys/un.h> /* AF_UNIX: só o gancho de teste host usa */
#endif

#include "link_config.h"
#include "link_net.h"
#include "link_packet.h"

typedef struct {
    serial_transport_t transport; /* precisa ser o primeiro campo */
    link_net_t* net;
    int fd; /* socket; dono é o link_net depois de criado */
    int is_host;
    /* Caminho Unix deste lado (gancho de teste host), para unlink no
     * destroy; vazio quando o transporte é UDP/IPv4. */
    char unix_path[108];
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
#ifndef __SWITCH__
    if (ctx->unix_path[0] != '\0') {
        unlink(ctx->unix_path);
        ctx->unix_path[0] = '\0';
    }
#endif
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

/* -- helpers de endereço -------------------------------------------- */

/* Endereço genérico de datagrama (AF_INET no uso real; AF_UNIX só no
 * gancho de teste host). Toda a descoberta e o link_net usam este
 * tipo, para o código não depender da família. */
typedef struct {
    struct sockaddr_storage ss;
    socklen_t len;
} link_addr_t;

static int addr_inet(link_addr_t* a, const char* host, uint16_t port) {
    struct sockaddr_in* in;
    if (!a || !host) return 0;
    memset(a, 0, sizeof(*a));
    in = (struct sockaddr_in*)&a->ss;
    in->sin_family = AF_INET;
    in->sin_port = htons(port);
    if (inet_pton(AF_INET, host, &in->sin_addr) != 1) return 0;
    a->len = sizeof(*in);
    return 1;
}

#ifndef __SWITCH__
static int addr_unix(link_addr_t* a, const char* path) {
    struct sockaddr_un* un;
    size_t n;
    if (!a || !path) return 0;
    n = strlen(path);
    if (n == 0 || n >= sizeof(un->sun_path)) return 0;
    memset(a, 0, sizeof(*a));
    un = (struct sockaddr_un*)&a->ss;
    un->sun_family = AF_UNIX;
    memcpy(un->sun_path, path, n + 1);
    a->len = (socklen_t)(sizeof(un->sun_family) + n + 1);
    return 1;
}
#endif

/* Destino dos beacons HELLO do host: Unix direto quando o gancho de
 * teste está ativo, senão broadcast IPv4. */
static int addr_beacon_dest(const LinkSocketOptions* opts,
                            link_addr_t* out) {
#ifndef __SWITCH__
    if (opts->unix_local_path != NULL && opts->unix_peer_path != NULL) {
        return addr_unix(out, opts->unix_peer_path);
    }
#endif
    return addr_inet(out, opts->broadcast_addr, opts->remote_port);
}

/* Destino do HELLO direto do cliente (modo direto): Unix quando o
 * gancho está ativo, senão IPv4 (peer_host). */
static int addr_direct_dest(const LinkSocketOptions* opts,
                            link_addr_t* out) {
#ifndef __SWITCH__
    if (opts->unix_local_path != NULL && opts->unix_peer_path != NULL) {
        return addr_unix(out, opts->unix_peer_path);
    }
#endif
    return addr_inet(out, opts->peer_host, opts->peer_port);
}

static int socket_open_bound(uint16_t port, int broadcast) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr;
    int opt = 1;
    if (fd < 0) return -1;
    /* Não-bloqueante desde a criação: a descoberta drena o socket em
     * laço após select() e o link_net drena sem select (ver
     * link_socket_set_nonblocking em link_net.h). Se falhar, fecha —
     * sem fd bloqueante. */
    if (link_socket_set_nonblocking(fd) != 0) {
        close(fd);
        return -1;
    }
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

#ifndef __SWITCH__
/* Gancho de teste host: socket de datagrama Unix ligado a `path`
 * (remove um resto anterior, se houver). */
static int socket_open_bound_unix(const char* path) {
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    struct sockaddr_un addr;
    size_t n;
    if (fd < 0) return -1;
    if (link_socket_set_nonblocking(fd) != 0) {
        close(fd);
        return -1;
    }
    if (!path) {
        close(fd);
        return -1;
    }
    n = strlen(path);
    if (n == 0 || n >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    unlink(path);
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path, n + 1);
    if (bind(fd, (const struct sockaddr*)&addr,
             (socklen_t)(sizeof(addr.sun_family) + n + 1)) != 0) {
        close(fd);
        return -1;
    }
    /* O dreno da descoberta chama recvfrom(..., 0, ...) em loop até
     * EAGAIN: o fd TEM de ser não-bloqueante (mesma regra do
     * socket_open_bound — ver link_socket_set_nonblocking). */
    if (link_socket_set_nonblocking(fd) != 0) {
        close(fd);
        unlink(path);
        return -1;
    }
    return fd;
}
#endif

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
                                link_addr_t* peer_out) {
    uint64_t deadline =
        link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    link_addr_t dest;
    uint8_t hello[TETRISDX_LINK_MAX_PACKET_SIZE];
    size_t hello_len;
    if (!addr_beacon_dest(opts, &dest)) return 0;
    hello_len = build_hello(1, session_id, hello, sizeof(hello));
    if (hello_len == 0) return 0;
    for (;;) {
        uint64_t now = link_now_ms();
        int wait_ms;
        if (now >= deadline) return 0;
        /* Beacon e depois escuta até o próximo beacon (ou o prazo). */
        (void)sendto(fd, hello, hello_len, 0,
                     (const struct sockaddr*)&dest.ss, dest.len);
        wait_ms = TETRISDX_LINK_BEACON_INTERVAL_MS;
        if (now + (uint64_t)wait_ms > deadline) {
            wait_ms = (int)(deadline - now);
        }
        if (socket_wait_readable(fd, wait_ms) <= 0) continue;
        for (;;) {
            uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
            link_addr_t from;
            socklen_t from_len = sizeof(from.ss);
            ssize_t rc = recvfrom(fd, buf, sizeof(buf), 0,
                                  (struct sockaddr*)&from.ss, &from_len);
            LinkAdvertise adv;
            if (rc <= 0) break;
            if (!parse_hello(buf, (size_t)rc, &adv)) continue;
            if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_CLIENT) continue;
            /* Cliente achado: responde com HELLO (ele precisa do
             * nosso endereço também) e fecha a descoberta. */
            from.len = from_len;
            (void)sendto(fd, hello, hello_len, 0,
                         (const struct sockaddr*)&from.ss, from.len);
            *peer_out = from;
            return 1;
        }
    }
}

/* Cliente: escuta HELLOs de host (ou fala direto no modo direto).
 * Em sucesso, *peer_out é o endereço do host. */
static int socket_discover_client(int fd, const LinkSocketOptions* opts,
                                  uint32_t session_id,
                                  link_addr_t* peer_out) {
    uint64_t deadline =
        link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    uint8_t hello[TETRISDX_LINK_MAX_PACKET_SIZE];
    size_t hello_len = build_hello(0, session_id, hello,
                                   sizeof(hello));
    if (hello_len == 0) return 0;
#ifndef __SWITCH__
    /* Gancho Unix sem modo direto explícito: o host manda os beacons
     * direto para o nosso caminho — basta escutar (o ramo de
     * broadcast abaixo). */
    if (opts->unix_local_path != NULL && opts->peer_host == NULL) {
        goto listen_mode;
    }
#endif
    if (opts->peer_host != NULL
#ifndef __SWITCH__
        || opts->unix_peer_path != NULL
#endif
        ) {
        /* Modo direto: HELLO direto ao host conhecido. */
        link_addr_t dest;
        if (!addr_direct_dest(opts, &dest)) return 0;
        (void)sendto(fd, hello, hello_len, 0,
                     (const struct sockaddr*)&dest.ss, dest.len);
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
                             (const struct sockaddr*)&dest.ss, dest.len);
                continue;
            }
            for (;;) {
                uint8_t buf[TETRISDX_LINK_MAX_PACKET_SIZE];
                link_addr_t from;
                socklen_t from_len = sizeof(from.ss);
                ssize_t rc = recvfrom(fd, buf, sizeof(buf), 0,
                                      (struct sockaddr*)&from.ss,
                                      &from_len);
                LinkAdvertise adv;
                if (rc <= 0) break;
                if (!parse_hello(buf, (size_t)rc, &adv)) continue;
                if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_HOST) {
                    continue;
                }
                from.len = from_len;
                *peer_out = from;
                return 1;
            }
        }
    }
#ifndef __SWITCH__
listen_mode:
#endif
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
            link_addr_t from;
            socklen_t from_len = sizeof(from.ss);
            ssize_t rc = recvfrom(fd, buf, sizeof(buf), 0,
                                  (struct sockaddr*)&from.ss, &from_len);
            LinkAdvertise adv;
            if (rc <= 0) break;
            if (!parse_hello(buf, (size_t)rc, &adv)) continue;
            if (adv.role != (uint8_t)LINK_ADVERTISE_ROLE_HOST) continue;
            from.len = from_len;
            (void)sendto(fd, hello, hello_len, 0,
                         (const struct sockaddr*)&from.ss, from.len);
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
    out->unix_local_path = NULL;
    out->unix_peer_path = NULL;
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
    if (in->unix_local_path != NULL) {
        out->unix_local_path = in->unix_local_path;
    }
    if (in->unix_peer_path != NULL) {
        out->unix_peer_path = in->unix_peer_path;
    }
}

void socket_transport_default_options(LinkSocketOptions* opts) {
    if (!opts) return;
    fill_defaults(NULL, opts);
}

static serial_transport_t* socket_create(int is_host,
                                         const LinkSocketOptions* in_opts) {
    LinkSocketOptions opts;
    int fd = -1;
    link_addr_t peer;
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
#ifndef __SWITCH__
    if (opts.unix_local_path != NULL) {
        fd = socket_open_bound_unix(opts.unix_local_path);
    } else {
        fd = socket_open_bound(opts.local_port, 1);
    }
#else
    fd = socket_open_bound(opts.local_port, 1);
#endif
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
#ifndef __SWITCH__
    if (opts.unix_local_path != NULL) {
        size_t n = strlen(opts.unix_local_path);
        if (n >= sizeof(ctx->unix_path)) {
            serial_transport_destroy(t);
            return NULL;
        }
        memcpy(ctx->unix_path, opts.unix_local_path, n + 1);
    }
#endif
    ctx->net = link_net_create(fd, (const struct sockaddr*)&peer.ss,
                               peer.len);
    if (!ctx->net) {
        serial_transport_destroy(t);
        return NULL;
    }
    return t;
fail:
    if (fd >= 0) close(fd);
#ifndef __SWITCH__
    if (opts.unix_local_path != NULL) unlink(opts.unix_local_path);
#endif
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

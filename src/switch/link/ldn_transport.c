/**
 * @file ldn_transport.c
 * @brief Transporte primário por local wireless (ldn) — ver ldn_transport.h.
 *
 * No Switch: implementação real sobre libnx (ldn:u + sockets bsd:s).
 * No host: stub — todas as criações devolvem NULL e
 * ldn_transport_is_available() devolve 0. Não há ldn fora do Switch e
 * o Ryujinx não o testa de forma útil; fingir o contrário seria mentir
 * sobre a validação.
 *
 * Fontes das chamadas (todas verificadas em 2026-12-06):
 *  - switchbrew.org/wiki/LDN_services (comandos, estados, structs)
 *  - libnx include/switch/services/ldn.h (assinaturas)
 *  - switch-examples/network/ldn/source/main.c (ordem das chamadas,
 *    uso de sockets UDP por cima da rede ldn, byteswap do IPv4)
 *
 * Detalhes que o exemplo oficial fixa e este arquivo segue:
 *  - ldnInitialize(LdnServiceType_User); socketInitializeDefault()
 *    ANTES dos sockets.
 *  - Host: ldnOpenAccessPoint() -> ldnCreateNetwork() ->
 *    ldnSetAdvertiseData(). Cliente: ldnOpenStation() -> ldnScan(0,
 *    filter, list, 0x18, &total) -> ldnConnect(sec, user, 0, 0, info).
 *  - O IP do nó vem de LdnNetworkInfo.nodes[i].ip_addr, e o endereço
 *    do socket é htonl(ip_addr.addr) (LdnIpv4Address é little-endian;
 *    ldn.h: "byteswap required"). nodes[0] é sempre o AccessPoint.
 *  - Saída: o inverso da entrada (DestroyNetwork/Disconnect, depois
 *    CloseAccessPoint/CloseStation, ldnExit, socketExit) — o mesmo
 *    leave_network() do exemplo.
 */

#include "ldn_transport.h"

#include <stdlib.h>
#include <string.h>

#include "link_config.h"

#ifndef __SWITCH__

/* -- Host: stub explícito. Não há ldn fora do Switch. ---------------- */

int ldn_transport_is_available(void) {
    return 0;
}

void ldn_transport_default_options(LinkLdnOptions* opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->user_name = NULL;
    opts->discover_timeout_ms = TETRISDX_LINK_DISCOVER_TIMEOUT_MS;
    opts->session_id = 0;
}

serial_transport_t* ldn_transport_create_host(const LinkLdnOptions* opts) {
    (void)opts;
    return NULL;
}

serial_transport_t* ldn_transport_create_client(
    const LinkLdnOptions* opts) {
    (void)opts;
    return NULL;
}

#else /* __SWITCH__ */

#include <switch.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "link_net.h"
#include "link_packet.h"

int ldn_transport_is_available(void) {
    return 1;
}

void ldn_transport_default_options(LinkLdnOptions* opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->user_name = NULL;
    opts->discover_timeout_ms = TETRISDX_LINK_DISCOVER_TIMEOUT_MS;
    opts->session_id = 0;
}

typedef struct {
    serial_transport_t transport; /* precisa ser o primeiro campo */
    link_net_t* net;
    int fd;
    int is_host;
    int ldn_inited;
    int sockets_inited;
    LdnState ldn_state; /* último estado lido (para o leave) */
} ldn_ctx_t;

/* -- vtable: delega ao link_net, com checagem de estado ldn ---------- */

static int ldn_send(serial_transport_t* t, serial_wire_byte_t byte) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_send(ctx->net, byte) : 0;
}

static int ldn_recv(serial_transport_t* t, serial_wire_byte_t* out) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_recv(ctx->net, out) : 0;
}

static int ldn_peer_present(serial_transport_t* t) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    LdnState state;
    if (!ctx || !ctx->net) return 0;
    /* A rede ldn caiu (ex.: SignalLost) -> o oponente sumiu mesmo que
     * o canal ainda não tenha estourado o prazo de 2 s. */
    if (R_SUCCEEDED(ldnGetState(&state))) {
        ctx->ldn_state = state;
        if (ctx->is_host) {
            if (state != LdnState_AccessPointCreated) return 0;
        } else {
            if (state != LdnState_StationConnected) return 0;
        }
    }
    return link_net_peer_present(ctx->net);
}

static int ldn_peer_completed(serial_transport_t* t) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    return (ctx && ctx->net) ? link_net_peer_completed(ctx->net) : 0;
}

static void ldn_signal_complete(serial_transport_t* t) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    if (ctx && ctx->net) link_net_signal_complete(ctx->net);
}

static void ldn_disconnect(serial_transport_t* t) {
    ldn_ctx_t* ctx = (ldn_ctx_t*)t->ctx;
    if (ctx && ctx->net) link_net_disconnect(ctx->net);
}

/* Desfaz a rede ldn na ordem inversa da criação (exemplo oficial). */
static void ldn_leave_network(ldn_ctx_t* ctx) {
    LdnState state = ctx->ldn_state;
    if (R_FAILED(ldnGetState(&state))) {
        state = ctx->ldn_state;
    }
    if (state == LdnState_AccessPoint ||
        state == LdnState_AccessPointCreated) {
        if (state == LdnState_AccessPointCreated) {
            (void)ldnDestroyNetwork();
        }
        (void)ldnCloseAccessPoint();
    }
    if (state == LdnState_Station ||
        state == LdnState_StationConnected) {
        if (state == LdnState_StationConnected) {
            (void)ldnDisconnect();
        }
        (void)ldnCloseStation();
    }
    ctx->ldn_state = LdnState_Initialized;
}

static void ldn_destroy(serial_transport_t* t) {
    ldn_ctx_t* ctx;
    if (!t || !t->ctx) return;
    ctx = (ldn_ctx_t*)t->ctx;
    if (ctx->net) {
        link_net_destroy(ctx->net); /* fecha o fd */
        ctx->net = NULL;
        ctx->fd = -1;
    } else if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
    if (ctx->ldn_inited) {
        ldn_leave_network(ctx);
        ldnExit();
        ctx->ldn_inited = 0;
    }
    if (ctx->sockets_inited) {
        socketExit();
        ctx->sockets_inited = 0;
    }
    free(ctx);
}

static const serial_transport_vtable_t ldn_vtable = {
    ldn_send, ldn_recv, ldn_peer_present, ldn_peer_completed,
    ldn_signal_complete, ldn_disconnect, ldn_destroy,
};

/* -- setup ldn -------------------------------------------------------- */

static uint32_t make_session_id(uint32_t wanted) {
    static uint32_t counter = 0;
    uint64_t now;
    if (wanted != 0) return wanted;
    now = link_now_ms();
    counter += 0x9E3779B9u;
    return (uint32_t)(now & 0xFFFFFFFFu) ^ counter ^ 0x54444C44u;
}

static void fill_ldn_configs(const LinkLdnOptions* opts,
                             uint32_t session_id,
                             LdnSecurityConfig* sec,
                             LdnUserConfig* user,
                             LdnNetworkConfig* netcfg,
                             LdnScanFilter* filter,
                             uint8_t* advert, size_t* advert_len) {
    LinkAdvertise adv;
    memset(sec, 0, sizeof(*sec));
    memset(user, 0, sizeof(*user));
    memset(netcfg, 0, sizeof(*netcfg));
    memset(filter, 0, sizeof(*filter));
    sec->security_mode = (u16)TETRISDX_LINK_LDN_SECURITY_MODE;
    sec->passphrase_size = (u16)TETRISDX_LINK_LDN_PASSPHRASE_LEN;
    memcpy(sec->passphrase, TETRISDX_LINK_LDN_PASSPHRASE,
           TETRISDX_LINK_LDN_PASSPHRASE_LEN);
    /* Nome do usuário: o nickname da conta pré-selecionada quando
     * disponível; o chamador pode passar um nome direto. */
    if (opts->user_name != NULL) {
        strncpy(user->user_name, opts->user_name,
                sizeof(user->user_name) - 1);
    } else {
        strncpy(user->user_name, "Player",
                sizeof(user->user_name) - 1);
    }
    user->user_name[sizeof(user->user_name) - 1] = 0;
    netcfg->intent_id.local_communication_id =
        (s64)TETRISDX_LINK_LOCAL_COMMUNICATION_ID;
    netcfg->intent_id.scene_id = (u16)TETRISDX_LINK_LDN_SCENE_ID;
    netcfg->channel = (s16)TETRISDX_LINK_LDN_CHANNEL;
    netcfg->node_count_max = (s8)TETRISDX_LINK_LDN_NODE_COUNT_MAX;
    netcfg->local_communication_version =
        (s16)TETRISDX_LINK_LDN_COMM_VERSION;
    filter->network_id.intent_id = netcfg->intent_id;
    filter->flags = LdnScanFilterFlag_IntentId;
    memset(&adv, 0, sizeof(adv));
    adv.session_id = session_id;
    adv.scene_id = (u16)TETRISDX_LINK_LDN_SCENE_ID;
    adv.comm_version = (u16)TETRISDX_LINK_LDN_COMM_VERSION;
    adv.role = LINK_ADVERTISE_ROLE_HOST;
    adv.flags = 0;
    adv.reserved = 0;
    *advert_len = link_advertise_encode(&adv, advert,
                                        TETRISDX_LINK_ADVERTISE_SIZE);
}

/* Dorme ms milissegundos (thread do setup; nunca no tick do jogo). */
static void ldn_sleep_ms(uint64_t ms) {
    svcSleepThread(ms * 1000000ULL);
}

static int ldn_open_udp_socket(uint16_t port,
                               struct sockaddr_in* peer_addr) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr;
    int opt = 1;
    (void)peer_addr;
    if (fd < 0) return -1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const void*)&opt,
                     sizeof(opt));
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

/* Host: cria a rede e espera o segundo nó (node_count == 2). */
static int ldn_host_setup(ldn_ctx_t* ctx, const LinkLdnOptions* opts,
                          uint32_t session_id,
                          struct sockaddr_in* peer_out) {
    LdnSecurityConfig sec;
    LdnUserConfig user;
    LdnNetworkConfig netcfg;
    LdnScanFilter filter;
    uint8_t advert[TETRISDX_LINK_ADVERTISE_SIZE];
    size_t advert_len = 0;
    uint64_t deadline;
    Result rc;
    fill_ldn_configs(opts, session_id, &sec, &user, &netcfg, &filter,
                     advert, &advert_len);
    if (advert_len == 0) return 0;
    rc = ldnOpenAccessPoint();
    if (R_FAILED(rc)) return 0;
    ctx->ldn_state = LdnState_AccessPoint;
    rc = ldnCreateNetwork(&sec, &user, &netcfg);
    if (R_FAILED(rc)) return 0;
    ctx->ldn_state = LdnState_AccessPointCreated;
    rc = ldnSetAdvertiseData(advert, advert_len);
    if (R_FAILED(rc)) return 0;
    deadline = link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    for (;;) {
        LdnNetworkInfo info;
        LdnNodeLatestUpdate nodes[8];
        if (link_now_ms() >= deadline) return 0;
        rc = ldnGetNetworkInfoAndHistory(&info, nodes, 8);
        if (R_SUCCEEDED(rc) && info.node_count >= 2 &&
            info.nodes[1].is_connected) {
            memset(peer_out, 0, sizeof(*peer_out));
            peer_out->sin_family = AF_INET;
            /* LdnIpv4Address é little-endian: byteswap exigido
             * (ldn.h / exemplo oficial). */
            peer_out->sin_addr.s_addr =
                htonl(info.nodes[1].ip_addr.addr);
            peer_out->sin_port = htons(TETRISDX_LINK_SOCKET_PORT);
            return 1;
        }
        ldn_sleep_ms(TETRISDX_LINK_LDN_SCAN_INTERVAL_MS);
    }
}

/* Cliente: escaneia, casa o advertise e conecta. */
static int ldn_client_setup(ldn_ctx_t* ctx, const LinkLdnOptions* opts,
                            uint32_t session_id,
                            struct sockaddr_in* peer_out) {
    LdnSecurityConfig sec;
    LdnUserConfig user;
    LdnNetworkConfig netcfg;
    LdnScanFilter filter;
    uint8_t advert[TETRISDX_LINK_ADVERTISE_SIZE];
    size_t advert_len = 0;
    uint64_t deadline;
    Result rc;
    (void)session_id;
    fill_ldn_configs(opts, session_id, &sec, &user, &netcfg, &filter,
                     advert, &advert_len);
    if (advert_len == 0) return 0;
    rc = ldnOpenStation();
    if (R_FAILED(rc)) return 0;
    ctx->ldn_state = LdnState_Station;
    deadline = link_now_ms() + (uint64_t)opts->discover_timeout_ms;
    for (;;) {
        LdnNetworkInfo list[0x18];
        s32 total_out = 0;
        int i;
        if (link_now_ms() >= deadline) return 0;
        rc = ldnScan(0, &filter, list, 0x18, &total_out);
        if (R_FAILED(rc) || total_out <= 0) {
            ldn_sleep_ms(TETRISDX_LINK_LDN_SCAN_INTERVAL_MS);
            continue;
        }
        for (i = 0; i < total_out && i < 0x18; i++) {
            LinkAdvertise adv;
            /* Casa o advertise: mesmo jogo, mesma cena/versão. O
             * session_id difere por host e NÃO é comparado. */
            if (list[i].advertise_data_size <
                TETRISDX_LINK_ADVERTISE_SIZE) {
                continue;
            }
            if (link_advertise_decode(list[i].advertise_data,
                                      list[i].advertise_data_size,
                                      &adv) != 0) {
                continue;
            }
            if (adv.scene_id != (u16)TETRISDX_LINK_LDN_SCENE_ID ||
                adv.comm_version !=
                    (u16)TETRISDX_LINK_LDN_COMM_VERSION ||
                adv.role != (uint8_t)LINK_ADVERTISE_ROLE_HOST) {
                continue;
            }
            rc = ldnConnect(&sec, &user,
                            (s32)TETRISDX_LINK_LDN_COMM_VERSION, 0,
                            &list[i]);
            if (R_FAILED(rc)) continue;
            ctx->ldn_state = LdnState_StationConnected;
            /* Espera o estado assentar e lê o IP do AccessPoint
             * (nodes[0] é sempre o AP). */
            for (;;) {
                LdnNetworkInfo info;
                LdnState state;
                if (R_FAILED(ldnGetState(&state)) ||
                    state != LdnState_StationConnected) {
                    break;
                }
                if (R_SUCCEEDED(ldnGetNetworkInfo(&info)) &&
                    info.node_count >= 1 &&
                    info.nodes[0].is_connected) {
                    memset(peer_out, 0, sizeof(*peer_out));
                    peer_out->sin_family = AF_INET;
                    peer_out->sin_addr.s_addr =
                        htonl(info.nodes[0].ip_addr.addr);
                    peer_out->sin_port =
                        htons(TETRISDX_LINK_SOCKET_PORT);
                    return 1;
                }
                if (link_now_ms() >= deadline) return 0;
                ldn_sleep_ms(TETRISDX_LINK_LDN_SCAN_INTERVAL_MS);
            }
            /* Conectou mas o NetworkInfo não assentou: desfaz e
             * tenta a próxima rede. */
            (void)ldnDisconnect();
            ctx->ldn_state = LdnState_Station;
        }
        ldn_sleep_ms(TETRISDX_LINK_LDN_SCAN_INTERVAL_MS);
    }
}

static void fill_defaults_ldn(const LinkLdnOptions* in,
                              LinkLdnOptions* out) {
    memset(out, 0, sizeof(*out));
    out->user_name = NULL;
    out->discover_timeout_ms = TETRISDX_LINK_DISCOVER_TIMEOUT_MS;
    out->session_id = 0;
    if (!in) return;
    if (in->user_name != NULL) out->user_name = in->user_name;
    if (in->discover_timeout_ms > 0) {
        out->discover_timeout_ms = in->discover_timeout_ms;
    }
    if (in->session_id != 0) out->session_id = in->session_id;
}

static serial_transport_t* ldn_create(int is_host,
                                      const LinkLdnOptions* in_opts) {
    LinkLdnOptions opts;
    ldn_ctx_t* ctx = NULL;
    serial_transport_t* t = NULL;
    struct sockaddr_in peer;
    uint32_t session_id;
    int ok = 0;
    Result rc;
    fill_defaults_ldn(in_opts, &opts);
    session_id = make_session_id(opts.session_id);
    rc = socketInitializeDefault();
    if (R_FAILED(rc)) return NULL;
    ctx = (ldn_ctx_t*)calloc(1, sizeof(ldn_ctx_t));
    if (!ctx) {
        socketExit();
        return NULL;
    }
    ctx->sockets_inited = 1;
    ctx->fd = -1;
    ctx->is_host = is_host;
    ctx->ldn_state = LdnState_None;
    rc = ldnInitialize(LdnServiceType_User);
    if (R_FAILED(rc)) goto fail;
    ctx->ldn_inited = 1;
    ctx->ldn_state = LdnState_Initialized;
    memset(&peer, 0, sizeof(peer));
    if (is_host) {
        ok = ldn_host_setup(ctx, &opts, session_id, &peer);
    } else {
        ok = ldn_client_setup(ctx, &opts, session_id, &peer);
    }
    if (!ok) goto fail;
    ctx->fd = ldn_open_udp_socket(TETRISDX_LINK_SOCKET_PORT, &peer);
    if (ctx->fd < 0) goto fail;
    ctx->transport.vtable = &ldn_vtable;
    ctx->transport.ctx = ctx;
    t = &ctx->transport;
    ctx->net = link_net_create(ctx->fd, (const struct sockaddr*)&peer,
                               sizeof(peer));
    if (!ctx->net) goto fail;
    return t;
fail:
    if (ctx) {
        /* Reaproveita o destroy (fecha rede ldn e sockets). */
        serial_transport_t tmp;
        tmp.vtable = &ldn_vtable;
        tmp.ctx = ctx;
        ldn_destroy(&tmp);
    } else {
        socketExit();
    }
    return NULL;
}

serial_transport_t* ldn_transport_create_host(const LinkLdnOptions* opts) {
    return ldn_create(1, opts);
}

serial_transport_t* ldn_transport_create_client(
    const LinkLdnOptions* opts) {
    return ldn_create(0, opts);
}

#endif /* __SWITCH__ */

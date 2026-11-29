/*
 * hf3glink.c - event-driven 3G ALE link state machine
 *
 * Clean-room state machine over the LE-PDUs defined by hf3g.h.  It is
 * transport independent: callers supply decoded PDUs, tick timers and send
 * the PDUs returned through the configured callback.  Authentication and
 * confidentiality of payloads are delegated to an external COMSEC device via
 * hf_comsec_path; no classified or Type 1 algorithm is implemented here.
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf3glink.h"

#include <string.h>

static void notify(hf3g_link *link, hf3g_link_notification_type type,
                   const hf3g_pdu *pdu, unsigned value)
{
    hf3g_link_notification note;

    if (link == NULL || link->config.notify == NULL) {
        return;
    }
    memset(&note, 0, sizeof(note));
    note.type = type;
    note.state = link->state;
    note.pdu = pdu;
    note.value = value;
    link->config.notify(link->config.context, &note);
}

static void notify_payload(hf3g_link *link, const uint8_t *payload,
                           size_t payload_len, uint32_t spi,
                           uint32_t sequence)
{
    hf3g_link_notification note;

    if (link == NULL || link->config.notify == NULL) {
        return;
    }
    memset(&note, 0, sizeof(note));
    note.type = HF3G_LINK_NOTIFY_PAYLOAD;
    note.state = link->state;
    note.payload = payload;
    note.payload_len = payload_len;
    note.spi = spi;
    note.sequence = sequence;
    link->config.notify(link->config.context, &note);
}

static void set_state(hf3g_link *link, hf3g_link_state state)
{
    if (link == NULL || link->state == state) {
        return;
    }
    link->state = state;
    notify(link, HF3G_LINK_NOTIFY_STATE_CHANGED, NULL, (unsigned)state);
}

static void send_pdu(hf3g_link *link, const hf3g_pdu *pdu)
{
    if (link != NULL && link->config.send_pdu != NULL) {
        link->config.send_pdu(link->config.context, pdu);
    }
}

static void start_timer(hf3g_link *link, const hf3g_pdu *pdu)
{
    if (link == NULL || pdu == NULL) {
        return;
    }
    link->last_pdu = *pdu;
    link->last_pdu_valid = 1;
    link->retries_left = link->config.retries;
    if (link->retries_left > (unsigned)HF3G_LINK_MAX_RETRIES) {
        link->retries_left = (unsigned)HF3G_LINK_MAX_RETRIES;
    }
    link->ticks_left = link->config.timeout_ticks == 0u
                           ? 1u
                           : link->config.timeout_ticks;
}

static void stop_timer(hf3g_link *link)
{
    if (link == NULL) {
        return;
    }
    link->last_pdu_valid = 0;
    link->retries_left = 0u;
    link->ticks_left = 0u;
}

/* LE_Call has no link-id field, so both stations derive the same 6-bit link
 * id from the call parameters.  This makes a synchronous PDU callback work
 * without requiring the caller to rewrite handshake fields. */
static unsigned derive_call_link_id(const hf3g_pdu *call)
{
    unsigned id;

    id = (call->caller_member * 17u + call->called_member * 31u +
          call->call_type * 7u + call->caller_group * 3u + 1u) & 0x3Fu;
    return id == 0u ? 1u : id;
}

static void make_call(hf3g_link *link, unsigned called_member,
                      unsigned call_type, hf3g_pdu *out)
{
    hf3g_pdu_init(out);
    out->type = HF3G_PDU_LE_CALL;
    out->called_member = called_member;
    out->call_type = call_type;
    out->caller_member = link->config.local_member;
    out->caller_group = link->config.local_group;
}

static void make_handshake(hf3g_link *link, unsigned command,
                           unsigned argument, hf3g_pdu *out)
{
    hf3g_pdu_init(out);
    out->type = HF3G_PDU_LE_HANDSHAKE;
    out->link_id = link->link_id;
    out->command = command;
    out->argument = argument & 0x7Fu;
}

void hf3g_link_config_init(hf3g_link_config *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->retries = (unsigned)HF3G_LINK_DEFAULT_RETRIES;
    config->timeout_ticks = (unsigned)HF3G_LINK_DEFAULT_TIMEOUT_TICKS;
}

void hf3g_link_init(hf3g_link *link, const hf3g_link_config *config)
{
    if (link == NULL) {
        return;
    }
    memset(link, 0, sizeof(*link));
    if (config != NULL) {
        link->config = *config;
    } else {
        hf3g_link_config_init(&link->config);
    }
    if (link->config.local_member >= 48u) {
        link->config.local_member = 0u;
    }
    if (link->config.local_group >= 32u) {
        link->config.local_group = 0u;
    }
    if (link->config.retries > (unsigned)HF3G_LINK_MAX_RETRIES) {
        link->config.retries = (unsigned)HF3G_LINK_DEFAULT_RETRIES;
    }
    if (link->config.timeout_ticks == 0u) {
        link->config.timeout_ticks = (unsigned)HF3G_LINK_DEFAULT_TIMEOUT_TICKS;
    }
    link->state = HF3G_LINK_STATE_IDLE;
}

void hf3g_link_set_comsec_path(hf3g_link *link, hf_comsec_path *path)
{
    if (link != NULL) {
        link->config.comsec = path;
    }
}

hf3g_link_state hf3g_link_state_get(const hf3g_link *link)
{
    return link == NULL ? HF3G_LINK_STATE_IDLE : link->state;
}

unsigned hf3g_link_link_id(const hf3g_link *link)
{
    return link == NULL ? 0u : link->link_id;
}

unsigned hf3g_link_peer(const hf3g_link *link)
{
    return link == NULL ? 0u : link->peer_member;
}

const char *hf3g_link_state_name(hf3g_link_state state)
{
    switch (state) {
    case HF3G_LINK_STATE_IDLE:         return "IDLE";
    case HF3G_LINK_STATE_CALLING:      return "CALLING";
    case HF3G_LINK_STATE_RINGING:      return "RINGING";
    case HF3G_LINK_STATE_HANDSHAKE:    return "HANDSHAKE";
    case HF3G_LINK_STATE_LINKED:       return "LINKED";
    case HF3G_LINK_STATE_DISCONNECTING: return "DISCONNECTING";
    case HF3G_LINK_STATE_SCANNING:     return "SCANNING";
    default:                           return "unknown";
    }
}

const char *hf3g_link_notification_name(hf3g_link_notification_type type)
{
    switch (type) {
    case HF3G_LINK_NOTIFY_STATE_CHANGED: return "state_changed";
    case HF3G_LINK_NOTIFY_CALL_STARTED:  return "call_started";
    case HF3G_LINK_NOTIFY_INCOMING_CALL: return "incoming_call";
    case HF3G_LINK_NOTIFY_LINK_UP:       return "link_up";
    case HF3G_LINK_NOTIFY_LINK_DOWN:     return "link_down";
    case HF3G_LINK_NOTIFY_CALL_REJECTED: return "call_rejected";
    case HF3G_LINK_NOTIFY_TIMEOUT:       return "timeout";
    case HF3G_LINK_NOTIFY_RETRY:         return "retry";
    case HF3G_LINK_NOTIFY_KEEP_ALIVE:    return "keep_alive";
    case HF3G_LINK_NOTIFY_STATUS:        return "status";
    case HF3G_LINK_NOTIFY_TIME_OFFSET:   return "time_offset";
    case HF3G_LINK_NOTIFY_GROUP_TIME:    return "group_time";
    case HF3G_LINK_NOTIFY_BROADCAST:     return "broadcast";
    case HF3G_LINK_NOTIFY_SCANNING_CALL: return "scanning_call";
    case HF3G_LINK_NOTIFY_PAYLOAD:       return "payload";
    case HF3G_LINK_NOTIFY_ERROR:         return "error";
    default:                             return "unknown";
    }
}

const char *hf3g_link_handshake_name(unsigned command)
{
    switch (command) {
    case HF3G_LINK_HS_REQUEST:      return "REQUEST";
    case HF3G_LINK_HS_ACCEPT:       return "ACCEPT";
    case HF3G_LINK_HS_REJECT:       return "REJECT";
    case HF3G_LINK_HS_CONFIRM:      return "CONFIRM";
    case HF3G_LINK_HS_DISCONNECT:   return "DISCONNECT";
    case HF3G_LINK_HS_DISCONNECT_ACK: return "DISCONNECT_ACK";
    case HF3G_LINK_HS_KEEP_ALIVE:   return "KEEP_ALIVE";
    default:                        return "reserved";
    }
}

hf_status hf3g_link_call(hf3g_link *link, unsigned called_member,
                         unsigned call_type)
{
    hf3g_pdu pdu;

    if (link == NULL || called_member >= 48u || call_type >= 8u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_IDLE &&
        link->state != HF3G_LINK_STATE_SCANNING) {
        return HF_ERR_UNSUPPORTED;
    }
    stop_timer(link);
    link->peer_member = called_member;
    link->peer_group = 0u;
    link->initiator = 1;
    make_call(link, called_member, call_type, &pdu);
    link->link_id = derive_call_link_id(&pdu);
    start_timer(link, &pdu);
    set_state(link, HF3G_LINK_STATE_CALLING);
    notify(link, HF3G_LINK_NOTIFY_CALL_STARTED, &pdu,
           (unsigned)link->link_id);
    send_pdu(link, &pdu);
    return HF_OK;
}

static void begin_incoming_call(hf3g_link *link, const hf3g_pdu *pdu)
{
    hf3g_pdu answer;

    stop_timer(link);
    link->peer_member = pdu->caller_member;
    link->peer_group = pdu->caller_group;
    link->initiator = 0;
    link->link_id = derive_call_link_id(pdu);
    notify(link, HF3G_LINK_NOTIFY_INCOMING_CALL, pdu,
           (unsigned)link->link_id);
    if (link->config.auto_accept != 0) {
        make_handshake(link, HF3G_LINK_HS_ACCEPT,
                       link->config.local_group, &answer);
        start_timer(link, &answer);
        set_state(link, HF3G_LINK_STATE_HANDSHAKE);
        send_pdu(link, &answer);
    } else {
        set_state(link, HF3G_LINK_STATE_RINGING);
    }
}

hf_status hf3g_link_accept(hf3g_link *link)
{
    hf3g_pdu answer;

    if (link == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_RINGING) {
        return HF_ERR_UNSUPPORTED;
    }
    make_handshake(link, HF3G_LINK_HS_ACCEPT, link->config.local_group,
                   &answer);
    start_timer(link, &answer);
    set_state(link, HF3G_LINK_STATE_HANDSHAKE);
    send_pdu(link, &answer);
    return HF_OK;
}

hf_status hf3g_link_reject(hf3g_link *link)
{
    hf3g_pdu answer;

    if (link == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_RINGING) {
        return HF_ERR_UNSUPPORTED;
    }
    make_handshake(link, HF3G_LINK_HS_REJECT, 0u, &answer);
    stop_timer(link);
    set_state(link, HF3G_LINK_STATE_IDLE);
    notify(link, HF3G_LINK_NOTIFY_CALL_REJECTED, &answer, 0u);
    send_pdu(link, &answer);
    return HF_OK;
}

hf_status hf3g_link_disconnect(hf3g_link *link)
{
    hf3g_pdu pdu;

    if (link == NULL || link->state != HF3G_LINK_STATE_LINKED) {
        return link == NULL ? HF_ERR_INVALID_ARGUMENT : HF_ERR_UNSUPPORTED;
    }
    make_handshake(link, HF3G_LINK_HS_DISCONNECT, 0u, &pdu);
    start_timer(link, &pdu);
    set_state(link, HF3G_LINK_STATE_DISCONNECTING);
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_start_scanning(hf3g_link *link, unsigned called_station)
{
    hf3g_pdu pdu;

    if (link == NULL || called_station >= 2048u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_IDLE) {
        return HF_ERR_UNSUPPORTED;
    }
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_SCANNING_CALL;
    pdu.called_station = called_station;
    start_timer(link, &pdu);
    set_state(link, HF3G_LINK_STATE_SCANNING);
    notify(link, HF3G_LINK_NOTIFY_SCANNING_CALL, &pdu, called_station);
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_stop_scanning(hf3g_link *link)
{
    if (link == NULL || link->state != HF3G_LINK_STATE_SCANNING) {
        return link == NULL ? HF_ERR_INVALID_ARGUMENT : HF_ERR_UNSUPPORTED;
    }
    stop_timer(link);
    set_state(link, HF3G_LINK_STATE_IDLE);
    return HF_OK;
}

hf_status hf3g_link_send_time_offset(hf3g_link *link, unsigned time_quality,
                                     unsigned sign, unsigned offset)
{
    hf3g_pdu pdu;

    if (link == NULL || time_quality >= 8u || sign >= 2u || offset >= 512u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_TIME_OFFSET;
    pdu.time_quality = time_quality;
    pdu.sign = sign;
    pdu.offset = offset;
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_send_group_time(hf3g_link *link, unsigned server_group,
                                    unsigned dwell, unsigned slot)
{
    hf3g_pdu pdu;

    if (link == NULL || server_group >= 32u || dwell >= 16u || slot >= 8u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_GROUP_TIME_BROADCAST;
    pdu.server_group = server_group;
    pdu.dwell = dwell;
    pdu.slot = slot;
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_send_broadcast(hf3g_link *link, unsigned countdown,
                                   unsigned call_type, unsigned channel)
{
    hf3g_pdu pdu;

    if (link == NULL || countdown >= 8u || call_type >= 8u ||
        channel >= 128u) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_BROADCAST;
    pdu.countdown = countdown;
    pdu.call_type = call_type;
    pdu.channel = channel;
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_send_status(hf3g_link *link, unsigned caller_status,
                                unsigned member, unsigned group)
{
    hf3g_pdu pdu;

    if (link == NULL || member >= 64u || group >= 32u ||
        (caller_status != 0u && caller_status != 1u &&
         caller_status != 6u && caller_status != 7u)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_NOTIFICATION;
    pdu.caller_status = caller_status;
    pdu.caller_member = member;
    pdu.caller_group = group;
    send_pdu(link, &pdu);
    return HF_OK;
}

hf_status hf3g_link_send_keep_alive(hf3g_link *link)
{
    hf3g_pdu pdu;

    if (link == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_LINKED) {
        return HF_ERR_UNSUPPORTED;
    }
    make_handshake(link, HF3G_LINK_HS_KEEP_ALIVE,
                   (unsigned)HF3G_LINK_HS_KA_REQUEST, &pdu);
    send_pdu(link, &pdu);
    return HF_OK;
}

static void handle_handshake(hf3g_link *link, const hf3g_pdu *pdu)
{
    hf3g_pdu answer;

    if (pdu->command == 5u) {
        notify(link, HF3G_LINK_NOTIFY_ERROR, pdu, (unsigned)HF_ERR_FORMAT);
        return;
    }
    switch (link->state) {
    case HF3G_LINK_STATE_CALLING:
        if (pdu->link_id != link->link_id) {
            return;
        }
        if (pdu->command == HF3G_LINK_HS_ACCEPT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_LINKED);
            make_handshake(link, HF3G_LINK_HS_CONFIRM,
                           link->config.local_group, &answer);
            notify(link, HF3G_LINK_NOTIFY_LINK_UP, pdu,
                   (unsigned)link->link_id);
            send_pdu(link, &answer);
        } else if (pdu->command == HF3G_LINK_HS_REJECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            notify(link, HF3G_LINK_NOTIFY_CALL_REJECTED, pdu, 1u);
        }
        break;

    case HF3G_LINK_STATE_HANDSHAKE:
        if (pdu->link_id != link->link_id) {
            return;
        }
        if (pdu->command == HF3G_LINK_HS_CONFIRM) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_LINKED);
            notify(link, HF3G_LINK_NOTIFY_LINK_UP, pdu,
                   (unsigned)link->link_id);
        } else if (pdu->command == HF3G_LINK_HS_REJECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            notify(link, HF3G_LINK_NOTIFY_CALL_REJECTED, pdu, 1u);
        } else if (pdu->command == HF3G_LINK_HS_DISCONNECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            make_handshake(link, HF3G_LINK_HS_DISCONNECT_ACK, 0u, &answer);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
            send_pdu(link, &answer);
        }
        break;

    case HF3G_LINK_STATE_LINKED:
        if (pdu->link_id != link->link_id) {
            return;
        }
        if (pdu->command == HF3G_LINK_HS_DISCONNECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            make_handshake(link, HF3G_LINK_HS_DISCONNECT_ACK, 0u, &answer);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
            send_pdu(link, &answer);
        } else if (pdu->command == HF3G_LINK_HS_DISCONNECT_ACK) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
        } else if (pdu->command == HF3G_LINK_HS_KEEP_ALIVE) {
            notify(link, HF3G_LINK_NOTIFY_KEEP_ALIVE, pdu,
                   pdu->argument == (unsigned)HF3G_LINK_HS_KA_REPLY ? 1u
                                                                    : 0u);
            if (pdu->argument != (unsigned)HF3G_LINK_HS_KA_REPLY) {
                make_handshake(link, HF3G_LINK_HS_KEEP_ALIVE,
                               (unsigned)HF3G_LINK_HS_KA_REPLY, &answer);
                send_pdu(link, &answer);
            }
        }
        break;

    case HF3G_LINK_STATE_DISCONNECTING:
        if (pdu->link_id != link->link_id) {
            return;
        }
        if (pdu->command == HF3G_LINK_HS_DISCONNECT_ACK) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
        } else if (pdu->command == HF3G_LINK_HS_DISCONNECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            make_handshake(link, HF3G_LINK_HS_DISCONNECT_ACK, 0u, &answer);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
            send_pdu(link, &answer);
        }
        break;

    case HF3G_LINK_STATE_RINGING:
        if (pdu->command == HF3G_LINK_HS_DISCONNECT) {
            stop_timer(link);
            set_state(link, HF3G_LINK_STATE_IDLE);
            make_handshake(link, HF3G_LINK_HS_DISCONNECT_ACK, 0u, &answer);
            notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, pdu, 0u);
            send_pdu(link, &answer);
        }
        break;

    default:
        break;
    }
}

hf_status hf3g_link_on_pdu(hf3g_link *link, const hf3g_pdu *pdu)
{
    if (link == NULL || pdu == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    switch (pdu->type) {
    case HF3G_PDU_LE_CALL:
        if ((link->state == HF3G_LINK_STATE_IDLE ||
             link->state == HF3G_LINK_STATE_SCANNING) &&
            pdu->called_member == link->config.local_member) {
            begin_incoming_call(link, pdu);
        } else if (link->state == HF3G_LINK_STATE_CALLING &&
                   pdu->called_member == link->config.local_member &&
                   pdu->caller_member == link->peer_member &&
                   link->config.local_member < link->peer_member) {
            /* Simultaneous calls: the lower address backs down and answers. */
            begin_incoming_call(link, pdu);
        }
        break;

    case HF3G_PDU_LE_HANDSHAKE:
        handle_handshake(link, pdu);
        break;

    case HF3G_PDU_LE_NOTIFICATION:
        notify(link, HF3G_LINK_NOTIFY_STATUS, pdu, pdu->caller_status);
        break;

    case HF3G_PDU_LE_TIME_OFFSET:
        notify(link, HF3G_LINK_NOTIFY_TIME_OFFSET, pdu, pdu->time_quality);
        break;

    case HF3G_PDU_LE_GROUP_TIME_BROADCAST:
        notify(link, HF3G_LINK_NOTIFY_GROUP_TIME, pdu, pdu->dwell);
        break;

    case HF3G_PDU_LE_BROADCAST:
        notify(link, HF3G_LINK_NOTIFY_BROADCAST, pdu, pdu->countdown);
        break;

    case HF3G_PDU_LE_SCANNING_CALL:
        notify(link, HF3G_LINK_NOTIFY_SCANNING_CALL, pdu,
               pdu->called_station);
        break;

    default:
        notify(link, HF3G_LINK_NOTIFY_ERROR, pdu, (unsigned)HF_ERR_FORMAT);
        break;
    }
    return HF_OK;
}

hf_status hf3g_link_tick(hf3g_link *link)
{
    hf3g_link_state previous;

    if (link == NULL) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (!link->last_pdu_valid) {
        return HF_OK;
    }
    if (link->ticks_left > 0u) {
        --link->ticks_left;
        if (link->ticks_left > 0u) {
            return HF_OK;
        }
    }
    if (link->retries_left > 0u) {
        send_pdu(link, &link->last_pdu);
        if (!link->last_pdu_valid) {
            return HF_OK;
        }
        --link->retries_left;
        link->ticks_left = link->config.timeout_ticks;
        notify(link, HF3G_LINK_NOTIFY_RETRY, &link->last_pdu,
               link->retries_left);
        return HF_OK;
    }

    previous = link->state;
    stop_timer(link);
    set_state(link, HF3G_LINK_STATE_IDLE);
    notify(link, HF3G_LINK_NOTIFY_TIMEOUT, NULL, (unsigned)previous);
    if (previous == HF3G_LINK_STATE_DISCONNECTING) {
        notify(link, HF3G_LINK_NOTIFY_LINK_DOWN, NULL, 1u);
    }
    return HF_OK;
}

hf_status hf3g_link_send_payload(hf3g_link *link, const uint8_t *payload,
                                 size_t payload_len)
{
    hf_crypto_envelope envelope;
    hf_status status;
    uint32_t spi;
    uint32_t sequence;

    if (link == NULL ||
        (payload == NULL && payload_len > 0u)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (link->state != HF3G_LINK_STATE_LINKED ||
        link->config.comsec == NULL) {
        return HF_ERR_UNSUPPORTED;
    }
    status = hf_comsec_path_prepare(link->config.comsec, payload,
                                    payload_len, &envelope);
    if (status != HF_OK) {
        return status;
    }
    spi = hf_crypto_spi(&envelope);
    sequence = hf_crypto_sequence(&envelope);
    if (link->config.send_payload != NULL) {
        link->config.send_payload(link->config.context, envelope.data,
                                  envelope.length, spi, sequence);
    }
    return HF_OK;
}

hf_status hf3g_link_on_payload(hf3g_link *link, const uint8_t *data,
                               size_t length)
{
    hf_crypto_envelope envelope;
    uint8_t plaintext[HF_CRYPTO_MAX_PAYLOAD];
    size_t payload_len = 0u;
    uint32_t spi = 0u;
    uint32_t sequence = 0u;
    hf_status status;

    if (link == NULL || (data == NULL && length > 0u)) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    if (length > (size_t)HF_CRYPTO_MAX_ENVELOPE) {
        return HF_ERR_TOO_LARGE;
    }
    if (link->state != HF3G_LINK_STATE_LINKED ||
        link->config.comsec == NULL) {
        return HF_ERR_UNSUPPORTED;
    }
    memset(&envelope, 0, sizeof(envelope));
    if (length > 0u) {
        memcpy(envelope.data, data, length);
    }
    envelope.length = length;
    status = hf_comsec_path_process(link->config.comsec, &envelope,
                                    plaintext, sizeof(plaintext),
                                    &payload_len, &spi, &sequence);
    if (status != HF_OK) {
        notify(link, HF3G_LINK_NOTIFY_ERROR, NULL, (unsigned)status);
        return status;
    }
    notify_payload(link, plaintext, payload_len, spi, sequence);
    return HF_OK;
}

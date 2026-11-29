/*
 * hf3glink.h - event-driven 3G ALE link state machine
 *
 * This layer sits above the BW0 / LE-PDU primitives in hf3g.h.  It owns the
 * call / handshake / linked / disconnect sequence, retransmission timers,
 * scanning calls, broadcasts, time announcements and opaque payload transport.
 * It does not generate audio itself: feed decoded LE-PDUs into
 * hf3g_link_on_pdu(), call hf3g_link_tick() once per channel opportunity, and
 * transmit the PDUs delivered to the send_pdu callback with hf3g_encode().
 *
 * The payload path is COMSEC-ready, not COMSEC itself.  Callers register an
 * external crypto device by SPI; the device performs encryption/decryption
 * while this layer supplies sequencing, replay filtering and the authenticated
 * HFC1 transport header.  No Type 1 or certified algorithm is implemented.
 *
 * Notification pointers are valid only for the duration of the callback.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HF3GLINK_H
#define HF3GLINK_H

#include <stddef.h>

#include "hf3g.h"
#include "hfcrypto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HF3G_LINK_MAX_RETRIES 8u
#define HF3G_LINK_DEFAULT_RETRIES 3u
#define HF3G_LINK_DEFAULT_TIMEOUT_TICKS 4u

/* LE_Handshake command values used by this link layer.  Value 5 is reserved
 * by MIL-STD-188-141B Table C-XXIII and is never generated. */
#define HF3G_LINK_HS_REQUEST 0u
#define HF3G_LINK_HS_ACCEPT 1u
#define HF3G_LINK_HS_REJECT 2u
#define HF3G_LINK_HS_CONFIRM 3u
#define HF3G_LINK_HS_DISCONNECT 4u
#define HF3G_LINK_HS_DISCONNECT_ACK 6u
#define HF3G_LINK_HS_KEEP_ALIVE 7u

/* LE_Handshake KEEP_ALIVE argument: a request is answered once with a reply;
 * a reply is only reported, so two stations cannot ping-pong forever. */
#define HF3G_LINK_HS_KA_REQUEST 0u
#define HF3G_LINK_HS_KA_REPLY 1u

typedef enum hf3g_link_state {
    HF3G_LINK_STATE_IDLE = 0,
    HF3G_LINK_STATE_CALLING,
    HF3G_LINK_STATE_RINGING,
    HF3G_LINK_STATE_HANDSHAKE,
    HF3G_LINK_STATE_LINKED,
    HF3G_LINK_STATE_DISCONNECTING,
    HF3G_LINK_STATE_SCANNING
} hf3g_link_state;

typedef enum hf3g_link_notification_type {
    HF3G_LINK_NOTIFY_STATE_CHANGED = 0,
    HF3G_LINK_NOTIFY_CALL_STARTED,
    HF3G_LINK_NOTIFY_INCOMING_CALL,
    HF3G_LINK_NOTIFY_LINK_UP,
    HF3G_LINK_NOTIFY_LINK_DOWN,
    HF3G_LINK_NOTIFY_CALL_REJECTED,
    HF3G_LINK_NOTIFY_TIMEOUT,
    HF3G_LINK_NOTIFY_RETRY,
    HF3G_LINK_NOTIFY_KEEP_ALIVE,
    HF3G_LINK_NOTIFY_STATUS,
    HF3G_LINK_NOTIFY_TIME_OFFSET,
    HF3G_LINK_NOTIFY_GROUP_TIME,
    HF3G_LINK_NOTIFY_BROADCAST,
    HF3G_LINK_NOTIFY_SCANNING_CALL,
    HF3G_LINK_NOTIFY_PAYLOAD,
    HF3G_LINK_NOTIFY_ERROR
} hf3g_link_notification_type;

typedef struct hf3g_link_notification {
    hf3g_link_notification_type type;
    hf3g_link_state state;          /* set for STATE_CHANGED */
    const hf3g_pdu *pdu;            /* set for PDU-derived notifications */
    const uint8_t *payload;         /* set for PAYLOAD */
    size_t payload_len;             /* set for PAYLOAD */
    uint32_t spi;                   /* set for PAYLOAD */
    uint32_t sequence;              /* set for PAYLOAD */
    unsigned value;                 /* reason, status, retry count, or
                                     * KEEP_ALIVE request/reply indicator */
} hf3g_link_notification;

typedef void (*hf3g_link_send_pdu_fn)(void *context, const hf3g_pdu *pdu);
typedef void (*hf3g_link_send_payload_fn)(void *context, const uint8_t *data,
                                          size_t length, uint32_t spi,
                                          uint32_t sequence);
typedef void (*hf3g_link_notify_fn)(void *context,
                                    const hf3g_link_notification *notification);

typedef struct hf3g_link_config {
    unsigned local_member;          /* 0..47; 48..63 are reserved addresses */
    unsigned local_group;           /* 0..31 */
    unsigned retries;               /* 0..HF3G_LINK_MAX_RETRIES */
    unsigned timeout_ticks;         /* ticks between retransmissions, >= 1 */
    int auto_accept;                /* non-zero: accept LE_Call immediately */
    hf_comsec_path *comsec;         /* optional external-crypto payload path */
    hf3g_link_send_pdu_fn send_pdu;
    hf3g_link_send_payload_fn send_payload;
    hf3g_link_notify_fn notify;
    void *context;
} hf3g_link_config;

typedef struct hf3g_link {
    hf3g_link_config config;
    hf3g_link_state state;
    hf3g_pdu last_pdu;              /* retransmission template */
    int last_pdu_valid;
    unsigned peer_member;
    unsigned peer_group;
    unsigned link_id;
    unsigned retries_left;
    unsigned ticks_left;
    int initiator;
} hf3g_link;

void hf3g_link_config_init(hf3g_link_config *config);
void hf3g_link_init(hf3g_link *link, const hf3g_link_config *config);
void hf3g_link_set_comsec_path(hf3g_link *link, hf_comsec_path *path);

hf3g_link_state hf3g_link_state_get(const hf3g_link *link);
unsigned hf3g_link_link_id(const hf3g_link *link);
unsigned hf3g_link_peer(const hf3g_link *link);
const char *hf3g_link_state_name(hf3g_link_state state);
const char *hf3g_link_notification_name(hf3g_link_notification_type type);
const char *hf3g_link_handshake_name(unsigned command);

/* Originating and answering calls. */
hf_status hf3g_link_call(hf3g_link *link, unsigned called_member,
                         unsigned call_type);
hf_status hf3g_link_accept(hf3g_link *link);
hf_status hf3g_link_reject(hf3g_link *link);
hf_status hf3g_link_disconnect(hf3g_link *link);

/* Scanning and unsolicited LE-PDU helpers. */
hf_status hf3g_link_start_scanning(hf3g_link *link,
                                   unsigned called_station);
hf_status hf3g_link_stop_scanning(hf3g_link *link);
hf_status hf3g_link_send_time_offset(hf3g_link *link, unsigned time_quality,
                                     unsigned sign, unsigned offset);
hf_status hf3g_link_send_group_time(hf3g_link *link, unsigned server_group,
                                    unsigned dwell, unsigned slot);
hf_status hf3g_link_send_broadcast(hf3g_link *link, unsigned countdown,
                                   unsigned call_type, unsigned channel);
hf_status hf3g_link_send_status(hf3g_link *link, unsigned caller_status,
                                unsigned member, unsigned group);

/* Send a KEEP_ALIVE request on a linked session.  The peer answers with a
 * KEEP_ALIVE reply; replies received locally are reported but not answered. */
hf_status hf3g_link_send_keep_alive(hf3g_link *link);

/* Event entry points.  Call tick() once per BW0 channel opportunity. */
hf_status hf3g_link_on_pdu(hf3g_link *link, const hf3g_pdu *pdu);
hf_status hf3g_link_tick(hf3g_link *link);

/* Opaque payload path.  Both calls require a LINKED state and a configured
 * hf_comsec_path.  on_payload() authenticates, decrypts and reports the
 * plaintext through the notification callback. */
hf_status hf3g_link_send_payload(hf3g_link *link, const uint8_t *payload,
                                 size_t payload_len);
hf_status hf3g_link_on_payload(hf3g_link *link, const uint8_t *data,
                               size_t length);

#ifdef __cplusplus
}
#endif

#endif /* HF3GLINK_H */

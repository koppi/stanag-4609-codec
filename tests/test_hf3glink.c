/*
 * test_hf3glink.c - unit tests for the 3G ALE link state machine
 *
 * SPDX-License-Identifier: MIT
 */

#include "hf3glink.h"

#include <stdio.h>
#include <string.h>

static int checks_run = 0;
static int checks_failed = 0;

#define CHECK(condition)                                                       \
    do {                                                                       \
        ++checks_run;                                                          \
        if (!(condition)) {                                                    \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,            \
                    #condition);                                               \
        }                                                                      \
    } while (0)

#define CHECK_STATUS(expression, expected)                                     \
    do {                                                                       \
        hf_status status_ = (expression);                                      \
        ++checks_run;                                                          \
        if (status_ != (expected)) {                                           \
            ++checks_failed;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s = %d (expected %d)\n", __FILE__,   \
                    __LINE__, #expression, (int)status_, (int)(expected));     \
        }                                                                      \
    } while (0)

#define MAX_NOTES 128u
#define MAX_SENT 32u

typedef struct fake_device {
    uint8_t mask;
    uint32_t last_sequence;
} fake_device;

typedef struct harness {
    hf3g_link link;
    hf_comsec_path comsec;
    fake_device device;
    hf3g_pdu sent[MAX_SENT];
    size_t sent_count;
    uint8_t sent_payload[HF_CRYPTO_MAX_ENVELOPE];
    size_t sent_payload_len;
    uint32_t sent_payload_spi;
    uint32_t sent_payload_sequence;
    size_t sent_payload_count;
    hf3g_link_notification_type notes[MAX_NOTES];
    unsigned note_values[MAX_NOTES];
    size_t note_count;
    uint8_t decoded[HF_CRYPTO_MAX_PAYLOAD];
    size_t decoded_len;
    uint32_t decoded_spi;
    uint32_t decoded_sequence;
} harness;

static hf_status fake_encrypt(void *context, uint32_t spi, uint32_t sequence,
                              const uint8_t *plaintext, size_t plaintext_len,
                              uint8_t *ciphertext, size_t ciphertext_capacity,
                              size_t *ciphertext_len)
{
    fake_device *device = (fake_device *)context;
    size_t i;

    (void)spi;
    if (device == NULL || ciphertext_len == NULL || ciphertext == NULL ||
        (plaintext == NULL && plaintext_len > 0u) ||
        plaintext_len > ciphertext_capacity) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < plaintext_len; ++i) {
        ciphertext[i] = (uint8_t)(plaintext[i] ^ device->mask);
    }
    *ciphertext_len = plaintext_len;
    device->last_sequence = sequence;
    return HF_OK;
}

static hf_status fake_decrypt(void *context, uint32_t spi, uint32_t sequence,
                              const uint8_t *ciphertext, size_t ciphertext_len,
                              uint8_t *plaintext, size_t plaintext_capacity,
                              size_t *plaintext_len)
{
    fake_device *device = (fake_device *)context;
    size_t i;

    (void)spi;
    if (device == NULL || plaintext_len == NULL || plaintext == NULL ||
        (ciphertext == NULL && ciphertext_len > 0u) ||
        ciphertext_len > plaintext_capacity) {
        return HF_ERR_INVALID_ARGUMENT;
    }
    for (i = 0u; i < ciphertext_len; ++i) {
        plaintext[i] = (uint8_t)(ciphertext[i] ^ device->mask);
    }
    *plaintext_len = ciphertext_len;
    device->last_sequence = sequence;
    return HF_OK;
}

static void on_send_pdu(void *context, const hf3g_pdu *pdu)
{
    harness *h = (harness *)context;

    if (h != NULL && pdu != NULL && h->sent_count < MAX_SENT) {
        h->sent[h->sent_count] = *pdu;
        ++h->sent_count;
    }
}

static void on_send_payload(void *context, const uint8_t *data, size_t length,
                            uint32_t spi, uint32_t sequence)
{
    harness *h = (harness *)context;

    if (h == NULL) {
        return;
    }
    if (length <= sizeof(h->sent_payload)) {
        memcpy(h->sent_payload, data, length);
        h->sent_payload_len = length;
    }
    h->sent_payload_spi = spi;
    h->sent_payload_sequence = sequence;
    ++h->sent_payload_count;
}

static void on_notify(void *context, const hf3g_link_notification *note)
{
    harness *h = (harness *)context;

    if (h == NULL || note == NULL) {
        return;
    }
    if (h->note_count < MAX_NOTES) {
        h->notes[h->note_count] = note->type;
        h->note_values[h->note_count] = note->value;
        ++h->note_count;
    }
    if (note->type == HF3G_LINK_NOTIFY_PAYLOAD && note->payload != NULL &&
        note->payload_len <= sizeof(h->decoded)) {
        memcpy(h->decoded, note->payload, note->payload_len);
        h->decoded_len = note->payload_len;
        h->decoded_spi = note->spi;
        h->decoded_sequence = note->sequence;
    }
}

static void harness_init(harness *h, int auto_accept, int with_comsec)
{
    hf3g_link_config config;

    memset(h, 0, sizeof(*h));
    hf3g_link_config_init(&config);
    config.local_member = 7u;
    config.local_group = 2u;
    config.retries = 1u;
    config.timeout_ticks = 2u;
    config.auto_accept = auto_accept;
    config.send_pdu = on_send_pdu;
    config.send_payload = on_send_payload;
    config.notify = on_notify;
    config.context = h;
    if (with_comsec != 0) {
        hf_comsec_path_init(&h->comsec);
        h->device.mask = 0x5Au;
        CHECK(hf_comsec_path_register(&h->comsec, 0x31u, fake_encrypt,
                                      fake_decrypt, &h->device) == HF_OK);
        CHECK(hf_comsec_path_select(&h->comsec, 0x31u) == HF_OK);
        config.comsec = &h->comsec;
    }
    hf3g_link_init(&h->link, &config);
}

static int has_note(const harness *h, hf3g_link_notification_type type)
{
    size_t i;

    if (h == NULL) {
        return 0;
    }
    for (i = 0u; i < h->note_count; ++i) {
        if (h->notes[i] == type) {
            return 1;
        }
    }
    return 0;
}

#define PAIR_MAX_SENT 16u
#define PAIR_MAX_NOTES 32u

typedef struct pair_node {
    hf3g_link link;
    hf_comsec_path comsec;
    fake_device device;
    struct pair_node *peer;
    hf3g_pdu sent[PAIR_MAX_SENT];
    size_t sent_count;
    hf3g_link_notification_type notes[PAIR_MAX_NOTES];
    unsigned note_values[PAIR_MAX_NOTES];
    size_t note_count;
    uint8_t received[HF_CRYPTO_MAX_PAYLOAD];
    size_t received_len;
    uint32_t received_sequence;
} pair_node;

typedef struct pair {
    pair_node a;
    pair_node b;
} pair;

static void pair_send_pdu(void *context, const hf3g_pdu *pdu)
{
    pair_node *node = (pair_node *)context;

    if (node == NULL || pdu == NULL) {
        return;
    }
    if (node->sent_count < PAIR_MAX_SENT) {
        node->sent[node->sent_count] = *pdu;
        ++node->sent_count;
    }
    if (node->peer != NULL) {
        (void)hf3g_link_on_pdu(&node->peer->link, pdu);
    }
}

static void pair_send_payload(void *context, const uint8_t *data, size_t length,
                              uint32_t spi, uint32_t sequence)
{
    pair_node *node = (pair_node *)context;

    (void)spi;
    (void)sequence;
    if (node != NULL && node->peer != NULL) {
        (void)hf3g_link_on_payload(&node->peer->link, data, length);
    }
}

static void pair_notify(void *context, const hf3g_link_notification *note)
{
    pair_node *node = (pair_node *)context;

    if (node == NULL || note == NULL) {
        return;
    }
    if (node->note_count < PAIR_MAX_NOTES) {
        node->notes[node->note_count] = note->type;
        node->note_values[node->note_count] = note->value;
        ++node->note_count;
    }
    if (note->type == HF3G_LINK_NOTIFY_PAYLOAD && note->payload != NULL &&
        note->payload_len <= sizeof(node->received)) {
        memcpy(node->received, note->payload, note->payload_len);
        node->received_len = note->payload_len;
        node->received_sequence = note->sequence;
    }
}

static void pair_node_init(pair_node *node, unsigned member, unsigned group)
{
    hf3g_link_config config;

    hf3g_link_config_init(&config);
    config.local_member = member;
    config.local_group = group;
    config.auto_accept = 1;
    config.send_pdu = pair_send_pdu;
    config.send_payload = pair_send_payload;
    config.notify = pair_notify;
    config.context = node;
    hf_comsec_path_init(&node->comsec);
    node->device.mask = 0x5Au;
    CHECK(hf_comsec_path_register(&node->comsec, 0x31u, fake_encrypt,
                                  fake_decrypt, &node->device) == HF_OK);
    config.comsec = &node->comsec;
    hf3g_link_init(&node->link, &config);
}

static void pair_init(pair *p)
{
    memset(p, 0, sizeof(*p));
    pair_node_init(&p->a, 7u, 2u);
    pair_node_init(&p->b, 11u, 3u);
    p->a.peer = &p->b;
    p->b.peer = &p->a;
}

static int pair_has_note(const pair_node *node,
                         hf3g_link_notification_type type)
{
    size_t i;

    for (i = 0u; i < node->note_count; ++i) {
        if (node->notes[i] == type) {
            return 1;
        }
    }
    return 0;
}

static unsigned pair_note_value(const pair_node *node,
                                hf3g_link_notification_type type)
{
    size_t i;

    for (i = 0u; i < node->note_count; ++i) {
        if (node->notes[i] == type) {
            return node->note_values[i];
        }
    }
    return 0u;
}

static void make_call_pdu(hf3g_pdu *pdu, unsigned called, unsigned caller,
                          unsigned group)
{
    hf3g_pdu_init(pdu);
    pdu->type = HF3G_PDU_LE_CALL;
    pdu->called_member = called;
    pdu->call_type = 1u;
    pdu->caller_member = caller;
    pdu->caller_group = group;
}

static void make_handshake_pdu(hf3g_pdu *pdu, unsigned link_id,
                               unsigned command)
{
    hf3g_pdu_init(pdu);
    pdu->type = HF3G_PDU_LE_HANDSHAKE;
    pdu->link_id = link_id;
    pdu->command = command;
}

static void establish_link(harness *h, unsigned peer)
{
    hf3g_pdu pdu;

    CHECK_STATUS(hf3g_link_call(&h->link, peer, 0u), HF_OK);
    make_handshake_pdu(&pdu, hf3g_link_link_id(&h->link),
                       HF3G_LINK_HS_ACCEPT);
    CHECK_STATUS(hf3g_link_on_pdu(&h->link, &pdu), HF_OK);
}

static void test_config_and_names(void)
{
    hf3g_link_config config;

    hf3g_link_config_init(&config);
    CHECK(config.retries == (unsigned)HF3G_LINK_DEFAULT_RETRIES);
    CHECK(config.timeout_ticks ==
          (unsigned)HF3G_LINK_DEFAULT_TIMEOUT_TICKS);
    CHECK(config.local_member == 0u && config.local_group == 0u);
    CHECK(config.auto_accept == 0 && config.comsec == NULL);
    CHECK(strcmp(hf3g_link_state_name(HF3G_LINK_STATE_IDLE), "IDLE") == 0);
    CHECK(strcmp(hf3g_link_notification_name(HF3G_LINK_NOTIFY_LINK_UP),
                 "link_up") == 0);
    CHECK(strcmp(hf3g_link_handshake_name(HF3G_LINK_HS_ACCEPT), "ACCEPT") ==
          0);
    CHECK(strcmp(hf3g_link_state_name((hf3g_link_state)99), "unknown") == 0);
    CHECK(hf3g_link_state_get(NULL) == HF3G_LINK_STATE_IDLE);
    CHECK(hf3g_link_link_id(NULL) == 0u);
    CHECK(hf3g_link_peer(NULL) == 0u);
    hf3g_link_config_init(NULL);
    hf3g_link_init(NULL, &config);
    hf3g_link_set_comsec_path(NULL, NULL);
    CHECK_STATUS(hf3g_link_tick(NULL), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_on_pdu(NULL, NULL), HF_ERR_INVALID_ARGUMENT);
}

static void test_outbound_call_and_timers(void)
{
    harness h;
    hf3g_pdu incoming;

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_call(&h.link, 11u, 2u), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_CALLING);
    CHECK(hf3g_link_peer(&h.link) == 11u);
    CHECK(hf3g_link_link_id(&h.link) != 0u);
    CHECK(h.sent_count == 1u);
    CHECK(h.sent[0].type == HF3G_PDU_LE_CALL);
    CHECK(h.sent[0].called_member == 11u);
    CHECK(h.sent[0].call_type == 2u);
    CHECK(h.sent[0].caller_member == 7u);
    CHECK(h.sent[0].caller_group == 2u);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_CALL_STARTED));
    CHECK_STATUS(hf3g_link_call(&h.link, 12u, 0u), HF_ERR_UNSUPPORTED);
    CHECK_STATUS(hf3g_link_disconnect(&h.link), HF_ERR_UNSUPPORTED);

    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK(h.sent_count == 1u);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK(h.sent_count == 2u);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_RETRY));
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_IDLE);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_TIMEOUT));

    /* A simultaneous call from the lower address is ignored by the higher
     * station, which keeps its own call in progress. */
    harness_init(&h, 0, 0);
    h.link.config.local_member = 11u;
    CHECK_STATUS(hf3g_link_call(&h.link, 7u, 0u), HF_OK);
    make_call_pdu(&incoming, 11u, 7u, 3u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &incoming), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_CALLING);

    /* The lower address backs down and answers the simultaneous call. */
    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_call(&h.link, 11u, 0u), HF_OK);
    make_call_pdu(&incoming, 7u, 11u, 3u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &incoming), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_RINGING);

    CHECK_STATUS(hf3g_link_call(NULL, 1u, 0u), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_call(&h.link, 48u, 0u), HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_call(&h.link, 1u, 8u), HF_ERR_INVALID_ARGUMENT);
}

static void test_incoming_auto_accept(void)
{
    harness h;
    hf3g_pdu pdu;
    unsigned link_id;

    harness_init(&h, 1, 0);
    make_call_pdu(&pdu, 7u, 11u, 3u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_HANDSHAKE);
    CHECK(hf3g_link_peer(&h.link) == 11u);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_INCOMING_CALL));
    CHECK(h.sent_count == 1u);
    CHECK(h.sent[0].type == HF3G_PDU_LE_HANDSHAKE);
    CHECK(h.sent[0].command == HF3G_LINK_HS_ACCEPT);
    CHECK(h.sent[0].argument == 2u);
    link_id = hf3g_link_link_id(&h.link);
    CHECK(h.sent[0].link_id == link_id);

    make_handshake_pdu(&pdu, link_id, HF3G_LINK_HS_CONFIRM);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_LINKED);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_LINK_UP));
    CHECK(h.sent_count == 1u);

    make_handshake_pdu(&pdu, link_id, HF3G_LINK_HS_KEEP_ALIVE);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_LINKED);
    CHECK(h.sent_count == 2u);
    CHECK(h.sent[1].command == HF3G_LINK_HS_KEEP_ALIVE);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_KEEP_ALIVE));

    CHECK_STATUS(hf3g_link_disconnect(&h.link), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_DISCONNECTING);
    CHECK(h.sent[2].command == HF3G_LINK_HS_DISCONNECT);
    make_handshake_pdu(&pdu, link_id, HF3G_LINK_HS_DISCONNECT_ACK);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_IDLE);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_LINK_DOWN));
}

static void test_manual_answer_and_outbound_responses(void)
{
    harness h;
    hf3g_pdu pdu;

    harness_init(&h, 0, 0);
    make_call_pdu(&pdu, 7u, 11u, 3u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_RINGING);
    CHECK_STATUS(hf3g_link_accept(&h.link), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_HANDSHAKE);
    CHECK(h.sent[0].command == HF3G_LINK_HS_ACCEPT);
    make_handshake_pdu(&pdu, hf3g_link_link_id(&h.link),
                       HF3G_LINK_HS_CONFIRM);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_LINKED);

    harness_init(&h, 0, 0);
    make_call_pdu(&pdu, 7u, 11u, 3u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK_STATUS(hf3g_link_reject(&h.link), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_IDLE);
    CHECK(h.sent[0].command == HF3G_LINK_HS_REJECT);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_CALL_REJECTED));
    CHECK_STATUS(hf3g_link_accept(&h.link), HF_ERR_UNSUPPORTED);

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_call(&h.link, 11u, 0u), HF_OK);
    make_handshake_pdu(&pdu, hf3g_link_link_id(&h.link),
                       HF3G_LINK_HS_REJECT);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_IDLE);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_CALL_REJECTED));

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_call(&h.link, 11u, 0u), HF_OK);
    make_handshake_pdu(&pdu, hf3g_link_link_id(&h.link),
                       HF3G_LINK_HS_ACCEPT);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_LINKED);
    CHECK(h.sent[1].command == HF3G_LINK_HS_CONFIRM);
    CHECK_STATUS(hf3g_link_call(&h.link, 12u, 0u), HF_ERR_UNSUPPORTED);
}

static void test_scanning_and_unsolicited_pdus(void)
{
    harness h;
    hf3g_pdu pdu;

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_start_scanning(&h.link, 2047u), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_SCANNING);
    CHECK(h.sent[0].type == HF3G_PDU_LE_SCANNING_CALL);
    CHECK(h.sent[0].called_station == 2047u);
    make_call_pdu(&pdu, 7u, 9u, 1u);
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_RINGING);
    CHECK_STATUS(hf3g_link_stop_scanning(&h.link), HF_ERR_UNSUPPORTED);
    CHECK_STATUS(hf3g_link_start_scanning(&h.link, 2048u),
                 HF_ERR_INVALID_ARGUMENT);

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_start_scanning(&h.link, 11u), HF_OK);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK_STATUS(hf3g_link_tick(&h.link), HF_OK);
    CHECK(hf3g_link_state_get(&h.link) == HF3G_LINK_STATE_IDLE);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_TIMEOUT));

    harness_init(&h, 0, 0);
    CHECK_STATUS(hf3g_link_send_time_offset(&h.link, 5u, 1u, 421u), HF_OK);
    CHECK(h.sent[0].type == HF3G_PDU_LE_TIME_OFFSET);
    CHECK(h.sent[0].offset == 421u);
    CHECK_STATUS(hf3g_link_send_group_time(&h.link, 4u, 9u, 2u), HF_OK);
    CHECK(h.sent[1].type == HF3G_PDU_LE_GROUP_TIME_BROADCAST);
    CHECK_STATUS(hf3g_link_send_broadcast(&h.link, 3u, 1u, 44u), HF_OK);
    CHECK(h.sent[2].type == HF3G_PDU_LE_BROADCAST);
    CHECK_STATUS(hf3g_link_send_status(&h.link, 6u, 11u, 3u), HF_OK);
    CHECK(h.sent[3].type == HF3G_PDU_LE_NOTIFICATION);
    CHECK_STATUS(hf3g_link_send_time_offset(&h.link, 8u, 0u, 0u),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_send_group_time(&h.link, 0u, 16u, 0u),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_send_broadcast(&h.link, 0u, 0u, 128u),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_send_status(&h.link, 2u, 0u, 0u),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_send_status(NULL, 0u, 0u, 0u),
                 HF_ERR_INVALID_ARGUMENT);

    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &h.sent[0]), HF_OK);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_TIME_OFFSET));
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &h.sent[1]), HF_OK);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_GROUP_TIME));
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &h.sent[2]), HF_OK);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_BROADCAST));
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &h.sent[3]), HF_OK);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_STATUS));
    hf3g_pdu_init(&pdu);
    pdu.type = HF3G_PDU_LE_SCANNING_CALL;
    pdu.called_station = 11u;
    CHECK_STATUS(hf3g_link_on_pdu(&h.link, &pdu), HF_OK);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_SCANNING_CALL));
}

static void test_payload_path(void)
{
    static const char payload[] = "COMSEC-ready payload";
    harness h;
    hf_crypto_envelope foreign;

    harness_init(&h, 0, 1);
    CHECK_STATUS(hf3g_link_send_payload(&h.link,
                                        (const uint8_t *)payload,
                                        strlen(payload)),
                 HF_ERR_UNSUPPORTED);

    establish_link(&h, 11u);
    CHECK_STATUS(hf3g_link_send_payload(&h.link,
                                        (const uint8_t *)payload,
                                        strlen(payload)), HF_OK);
    CHECK(h.sent_payload_count == 1u);
    CHECK(h.sent_payload_spi == 0x31u);
    CHECK(h.sent_payload_sequence == 1u);
    CHECK(hf_comsec_path_next_sequence(&h.comsec) == 2u);

    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      h.sent_payload_len), HF_OK);
    CHECK(h.decoded_len == strlen(payload));
    CHECK(memcmp(h.decoded, payload, strlen(payload)) == 0);
    CHECK(h.decoded_spi == 0x31u && h.decoded_sequence == 1u);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_PAYLOAD));

    /* Replay of the same authenticated sequence is rejected. */
    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      h.sent_payload_len), HF_ERR_FORMAT);
    CHECK(has_note(&h, HF3G_LINK_NOTIFY_ERROR));

    CHECK_STATUS(hf3g_link_send_payload(&h.link,
                                        (const uint8_t *)payload,
                                        strlen(payload)), HF_OK);
    CHECK(h.sent_payload_sequence == 2u);
    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      h.sent_payload_len), HF_OK);
    CHECK(h.decoded_sequence == 2u);

    h.sent_payload[HF_CRYPTO_HEADER_SIZE] ^= 1u;
    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      h.sent_payload_len), HF_ERR_FORMAT);
    h.sent_payload[HF_CRYPTO_HEADER_SIZE] ^= 1u;

    CHECK(hf_crypto_wrap_external_seq(0x99u, (const uint8_t *)payload,
                                      strlen(payload), 7u, &foreign) == 0);
    CHECK_STATUS(hf3g_link_on_payload(&h.link, foreign.data, foreign.length),
                 HF_ERR_UNSUPPORTED);

    CHECK_STATUS(hf3g_link_send_payload(&h.link,
                                        (const uint8_t *)payload,
                                        (size_t)HF_CRYPTO_MAX_PAYLOAD + 1u),
                 HF_ERR_INVALID_ARGUMENT);
    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      (size_t)HF_CRYPTO_MAX_ENVELOPE + 1u),
                 HF_ERR_TOO_LARGE);
    CHECK_STATUS(hf3g_link_on_payload(NULL, h.sent_payload,
                                      h.sent_payload_len),
                 HF_ERR_INVALID_ARGUMENT);

    CHECK_STATUS(hf3g_link_disconnect(&h.link), HF_OK);
    CHECK_STATUS(hf3g_link_on_payload(&h.link, h.sent_payload,
                                      h.sent_payload_len),
                 HF_ERR_UNSUPPORTED);
}

static void test_synchronous_pair(void)
{
    static const char payload[] = "linked payload";
    pair p;

    pair_init(&p);
    CHECK_STATUS(hf3g_link_call(&p.a.link, 11u, 0u), HF_OK);
    CHECK(hf3g_link_state_get(&p.a.link) == HF3G_LINK_STATE_LINKED);
    CHECK(hf3g_link_state_get(&p.b.link) == HF3G_LINK_STATE_LINKED);
    CHECK(hf3g_link_link_id(&p.a.link) == hf3g_link_link_id(&p.b.link));
    CHECK(hf3g_link_peer(&p.a.link) == 11u);
    CHECK(hf3g_link_peer(&p.b.link) == 7u);
    CHECK(p.a.sent_count == 2u);
    CHECK(p.b.sent_count == 1u);
    CHECK(p.a.sent[0].type == HF3G_PDU_LE_CALL);
    CHECK(p.b.sent[0].type == HF3G_PDU_LE_HANDSHAKE);
    CHECK(p.b.sent[0].command == HF3G_LINK_HS_ACCEPT);
    CHECK(p.b.sent[0].link_id == hf3g_link_link_id(&p.a.link));
    CHECK(p.a.sent[1].command == HF3G_LINK_HS_CONFIRM);
    CHECK(pair_has_note(&p.a, HF3G_LINK_NOTIFY_LINK_UP));
    CHECK(pair_has_note(&p.b, HF3G_LINK_NOTIFY_LINK_UP));

    CHECK_STATUS(hf3g_link_send_payload(&p.a.link, (const uint8_t *)payload,
                                        strlen(payload)), HF_OK);
    CHECK(p.b.received_len == strlen(payload));
    CHECK(memcmp(p.b.received, payload, strlen(payload)) == 0);
    CHECK(p.b.received_sequence == 1u);

    CHECK_STATUS(hf3g_link_send_keep_alive(&p.a.link), HF_OK);
    CHECK(p.a.sent_count == 3u);
    CHECK(p.b.sent_count == 2u);
    CHECK(p.a.sent[2].command == HF3G_LINK_HS_KEEP_ALIVE);
    CHECK(p.a.sent[2].argument == (unsigned)HF3G_LINK_HS_KA_REQUEST);
    CHECK(p.b.sent[1].command == HF3G_LINK_HS_KEEP_ALIVE);
    CHECK(p.b.sent[1].argument == (unsigned)HF3G_LINK_HS_KA_REPLY);
    CHECK(pair_note_value(&p.b, HF3G_LINK_NOTIFY_KEEP_ALIVE) == 0u);
    CHECK(pair_note_value(&p.a, HF3G_LINK_NOTIFY_KEEP_ALIVE) == 1u);

    CHECK_STATUS(hf3g_link_disconnect(&p.a.link), HF_OK);
    CHECK(hf3g_link_state_get(&p.a.link) == HF3G_LINK_STATE_IDLE);
    CHECK(hf3g_link_state_get(&p.b.link) == HF3G_LINK_STATE_IDLE);
    CHECK(p.a.sent_count == 4u);
    CHECK(p.b.sent_count == 3u);
    CHECK(pair_has_note(&p.a, HF3G_LINK_NOTIFY_LINK_DOWN));
    CHECK(pair_has_note(&p.b, HF3G_LINK_NOTIFY_LINK_DOWN));
    CHECK_STATUS(hf3g_link_send_keep_alive(&p.a.link), HF_ERR_UNSUPPORTED);
    CHECK_STATUS(hf3g_link_send_keep_alive(NULL), HF_ERR_INVALID_ARGUMENT);
}

int main(void)
{
    test_config_and_names();
    test_outbound_call_and_timers();
    test_incoming_auto_accept();
    test_manual_answer_and_outbound_responses();
    test_scanning_and_unsolicited_pdus();
    test_payload_path();
    test_synchronous_pair();

    printf("test_hf3glink: %d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed == 0 ? 0 : 1;
}

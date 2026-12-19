/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The sensor hub (SSC, on the SLPI) as an APPS client reaches it: QRTR packets on the GLINK "IPCRTR" channel, QMI messages of the
 * sensor client service (service 400) inside them, and the protobuf messages of the SSC client API inside those. Pure encoders and
 * decoders over caller buffers: no allocation, no hardware, so the kernel driver (MarbleSlpi.cpp) and the host tests share them.
 *
 * Message layouts are the public ones of the Linux QRTR (include/uapi/linux/qrtr.h, net/qrtr), the QMI wire format (TLVs after a
 * 7-byte header) and the SSC client protos as libssc (postmarketOS) uses them: sns_client_request_msg, sns_client_event_msg,
 * sns_suid_req/event and sns_std_sensor_config/event. */
#ifndef MARBLE_SSC_H
#define MARBLE_SSC_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* ---- QRTR (version 1 header, 32 bytes, all little endian) ---- */
#define MARBLE_QRTR_HEADER 32u
#define MARBLE_QRTR_PORT_CTRL 0xfffffffeu
#define MARBLE_QRTR_NODE_BCAST 0xffffffffu
#define MARBLE_QRTR_NODE_APPS 1u
enum {
    MARBLE_QRTR_DATA = 1, MARBLE_QRTR_HELLO = 2, MARBLE_QRTR_BYE = 3, MARBLE_QRTR_NEW_SERVER = 4, MARBLE_QRTR_DEL_SERVER = 5,
    MARBLE_QRTR_DEL_CLIENT = 6, MARBLE_QRTR_RESUME_TX = 7, MARBLE_QRTR_EXIT = 8, MARBLE_QRTR_PING = 9, MARBLE_QRTR_NEW_LOOKUP = 10,
    MARBLE_QRTR_DEL_LOOKUP = 11,
};
typedef struct {
    uint32_t type, src_node, src_port, confirm_rx, size, dst_node, dst_port;
    const uint8_t *payload;  /* size bytes, inside the parsed packet */
} MarbleQrtrPacket;
/* A control packet's body (NEW_SERVER/DEL_SERVER: service, instance, node, port; DEL_CLIENT/RESUME_TX: node, port). */
typedef struct {uint32_t cmd, a, b, c, d;} MarbleQrtrCtrl;
/* Writes header + payload (padded to 4) into out; returns the bytes written or 0 when cap is too small. */
size_t marble_qrtr_pack(uint8_t *out, size_t cap, uint32_t type, uint32_t src_node, uint32_t src_port, uint32_t dst_node,
                      uint32_t dst_port, uint32_t confirm_rx, const void *payload, uint32_t size);
/* A control packet from our control port (cmd is also the type); words a..d as in MarbleQrtrCtrl. */
size_t marble_qrtr_ctrl(uint8_t *out, size_t cap, uint32_t cmd, uint32_t src_node, uint32_t dst_node, uint32_t a, uint32_t b,
                      uint32_t c, uint32_t d);
/* 0 when data holds a version 1 packet whose payload fits; fills p. */
int marble_qrtr_parse(const uint8_t *data, size_t length, MarbleQrtrPacket *p);
int marble_qrtr_parse_ctrl(const MarbleQrtrPacket *p, MarbleQrtrCtrl *c);

/* ---- QMI ---- */
#define MARBLE_QMI_REQUEST 0u
#define MARBLE_QMI_RESPONSE 2u
#define MARBLE_QMI_INDICATION 4u
#define MARBLE_QMI_HEADER 7u
#define MARBLE_SNS_SERVICE 400u
#define MARBLE_SNS_CLIENT_REQ 0x20u
#define MARBLE_SNS_CLIENT_REPORT_IND 0x21u
#define MARBLE_SNS_CLIENT_JUMBO_REPORT_IND 0x22u
typedef struct {
    uint8_t type;
    uint16_t txn, msg;
    const uint8_t *tlv;
    uint16_t tlv_length;
} MarbleQmiMessage;
int marble_qmi_parse(const uint8_t *data, size_t length, MarbleQmiMessage *m);
/* The value of TLV type in m; 0 when found. */
int marble_qmi_tlv(const MarbleQmiMessage *m, uint8_t type, const uint8_t **value, uint16_t *length);
/* SNS_CLIENT_REQ with the protobuf request in TLV 1 (u16 count + bytes); returns the bytes written, 0 on overflow. */
size_t marble_sns_qmi_request(uint8_t *out, size_t cap, uint16_t txn, const uint8_t *request, size_t request_length);
/* The response: QMI result/error (TLV 2), client id (TLV 0x10, 0 if absent), SSC result (TLV 0x11, -1 if absent). */
int marble_sns_qmi_response(const MarbleQmiMessage *m, uint16_t *result, uint16_t *error, uint64_t *client, int32_t *sns_result);
/* A report indication (normal or jumbo): the client id and the protobuf event message. */
int marble_sns_qmi_report(const MarbleQmiMessage *m, uint64_t *client, const uint8_t **event, uint16_t *event_length);

/* ---- SSC client protobuf messages ---- */
#define MARBLE_SUID_SENSOR_LOW 0xababababababababull
#define MARBLE_SUID_SENSOR_HIGH 0xababababababababull
#define MARBLE_SNS_SUID_REQ 512u
#define MARBLE_SNS_SUID_EVENT 768u
#define MARBLE_SNS_STD_ATTR_REQ 1u
#define MARBLE_SNS_STD_FLUSH_EVENT 1024u
#define MARBLE_SNS_STD_SENSOR_CONFIG 513u
#define MARBLE_SNS_STD_SENSOR_EVENT 1025u
#define MARBLE_SNS_STD_SENSOR_CONFIG_EVENT 1026u
#define MARBLE_SNS_STD_DISABLE 10u
#define MARBLE_SNS_STD_ERROR_EVENT 6u
typedef struct {uint64_t low, high;} MarbleSuid;
/* sns_client_request_msg for suid/msg_id with a sns_std_request carrying payload (may be empty); 0 on overflow. */
size_t marble_sns_request(uint8_t *out, size_t cap, MarbleSuid suid, uint32_t msg_id, const uint8_t *payload, size_t payload_length);
/* sns_suid_req {data_type, register_updates, default_only} */
size_t marble_sns_suid_req(uint8_t *out, size_t cap, const char *data_type, int register_updates, int default_only);
/* sns_std_sensor_config {sample_rate}; the rate in whole Hz (the kernel builds without floating point registers: floats are carried
 * as their IEEE-754 bit patterns and converted with integer arithmetic). */
size_t marble_sns_sensor_config(uint8_t *out, size_t cap, uint32_t sample_rate_hz);
/* IEEE-754 single bits of a small non-negative integer, and round(f * scale) of single bits f (saturating to the int32 range). */
uint32_t marble_f32_from_uint(uint32_t value);
int32_t marble_f32_scale(uint32_t bits, int32_t scale);
/* Walks a sns_client_event_msg: calls each(context, suid, msg_id, timestamp, payload, length) per event; returns the event count
 * or a negative value when the message is malformed. */
typedef void (*MarbleSnsEach)(void *context, MarbleSuid suid, uint32_t msg_id, uint64_t timestamp, const uint8_t *payload,
                            size_t length);
int marble_sns_events(const uint8_t *message, size_t length, MarbleSnsEach each, void *context);
/* sns_suid_event: copies data_type (NUL terminated, truncated to type_cap) and up to max suids; returns the suid count or < 0. */
int marble_sns_suid_event(const uint8_t *payload, size_t length, char *type, size_t type_cap, MarbleSuid *suids, unsigned max);
/* sns_std_sensor_event: up to max floats of data (packed or not, as bit patterns) and the status (-1 if absent); returns the float
 * count or < 0. */
int marble_sns_sensor_event(const uint8_t *payload, size_t length, uint32_t *data, unsigned max, int32_t *status);

#ifdef __cplusplus
}
#endif
#endif

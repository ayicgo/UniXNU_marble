#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "MarbleSsc.h"

static int events_seen, last_msg;
static uint32_t last_data[3];
static void each(void *context, MarbleSuid suid, uint32_t msg_id, uint64_t timestamp, const uint8_t *payload, size_t length)
{
    (void)context; (void)suid; (void)timestamp;
    ++events_seen; last_msg = (int)msg_id;
    if (msg_id == MARBLE_SNS_STD_SENSOR_EVENT) {
        int32_t status = 0;
        assert(marble_sns_sensor_event(payload, length, last_data, 3, &status) == 3);
    }
}
int main(void)
{
    uint8_t buffer[512], qmi[600], packet[700], request[512];
    MarbleQrtrPacket parsed;
    MarbleQmiMessage message;
    const size_t suid_request = marble_sns_suid_req(request, sizeof request, "accel", 0, 1);
    assert(suid_request > 0);
    MarbleSuid suid = {MARBLE_SUID_SENSOR_LOW, MARBLE_SUID_SENSOR_HIGH};
    const size_t wrapped = marble_sns_request(buffer, sizeof buffer, suid, MARBLE_SNS_SUID_REQ, request, suid_request);
    assert(wrapped > suid_request);
    const size_t qmi_length = marble_sns_qmi_request(qmi, sizeof qmi, 7, buffer, wrapped);
    assert(qmi_length > wrapped);
    const size_t packed = marble_qrtr_pack(packet, sizeof packet, MARBLE_QRTR_DATA, 1, 0x4001, 3, 0x20, 0, qmi, (uint32_t)qmi_length);
    assert(packed >= MARBLE_QRTR_HEADER + qmi_length);
    assert(marble_qrtr_parse(packet, packed, &parsed) == 0);
    assert(parsed.type == MARBLE_QRTR_DATA && parsed.dst_port == 0x20 && parsed.src_port == 0x4001 && parsed.size == qmi_length);
    assert(marble_qmi_parse(parsed.payload, parsed.size, &message) == 0);
    assert(message.type == MARBLE_QMI_REQUEST && message.msg == MARBLE_SNS_CLIENT_REQ && message.txn == 7);
    const uint8_t *value = 0; uint16_t value_length = 0;
    assert(marble_qmi_tlv(&message, 1, &value, &value_length) == 0 && value_length == wrapped + 2);
    uint8_t hello[64];
    const size_t hello_length = marble_qrtr_ctrl(hello, sizeof hello, MARBLE_QRTR_HELLO, 1, MARBLE_QRTR_NODE_BCAST, 0, 0, 0, 0);
    assert(hello_length >= MARBLE_QRTR_HEADER);
    assert(marble_qrtr_parse(hello, hello_length, &parsed) == 0 && parsed.type == MARBLE_QRTR_HELLO);
    assert(marble_qrtr_parse(packet, 8, &parsed) != 0);
    assert(marble_qrtr_parse(packet, MARBLE_QRTR_HEADER + 4, &parsed) != 0 || parsed.size <= 4);
    const uint32_t one = marble_f32_from_uint(1);
    assert(one == 0x3f800000u);
    assert(marble_f32_scale(0x411c0000u, 1000) == 9750);
    assert(marble_f32_scale(0xc11c0000u, 1000) == -9750);
    const size_t config = marble_sns_sensor_config(buffer, sizeof buffer, 25);
    assert(config > 0);
    assert(marble_sns_events(buffer, 3, each, 0) != 0 || events_seen == 0);
    printf("PASS marble ssc: encode/parse round trip, hello, float scale, malformed inputs\n");
    return 0;
}

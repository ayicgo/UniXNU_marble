/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM7475 marble S5K3P9 sensor-table host regression (front S5K3P9 only; OV64B40 gated). */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "QcomCamSensor.h"

typedef struct {
    uint32_t region;
    uint32_t master;
    uint32_t addr7;
    uint16_t reg;
    uint16_t val;
    uint8_t  nbytes;
    uint32_t udelay_after;
} WrRec;

typedef struct {
    uint32_t cci_st;
    uint32_t cci_q_words[2][2][8]; /* [master][queue][word] */
    uint32_t cci_q_cnt[2][2];
    WrRec    wrs[4096];
    uint32_t wr_cnt;
    uint32_t attempts;
    uint32_t fail_at;
    uint32_t fail_remaining;
    uint32_t udelay_total;
    uint32_t udelay_calls;
    uint32_t msleep_total;
} FakeSensorBus;

static uint32_t sb_rd(void *ctx, uint32_t region, uint32_t off)
{
    FakeSensorBus *b = (FakeSensorBus *)ctx;
    if (region != QCOM_CAM_REG_CCI0) return 0U;
    if (off == CCI2_HW_VERSION) return 0x01020000U;
    if (off == CCI2_IRQ_STATUS_0) return b->cci_st;
    for (uint32_t m = 0U; m < 2U; m++) {
        for (uint32_t q = 0U; q < 2U; q++) {
            if (off == CCI2_Q_CUR_WORD_CNT(m, q)) return b->cci_q_cnt[m][q];
        }
    }
    return 0U;
}

static void sb_exec_queue(FakeSensorBus *b, uint32_t m, uint32_t q)
{
    uint32_t cnt = b->cci_q_cnt[m][q];
    b->cci_q_cnt[m][q] = 0U;
    if (cnt == 0U) return;
    if (q != 0U) {
        b->cci_st = (m == 0U) ? CCI2_IRQ_M0_RD_DONE : CCI2_IRQ_M1_RD_DONE;
        return;
    }

    const uint32_t w0 = b->cci_q_words[m][q][0];
    const uint32_t addr7 = (w0 >> 4) & 0x7FU;
    uint8_t bytes[16] = {0};
    uint32_t bi = 0U;
    for (uint32_t wi = 1U; wi < cnt && bi < 12U; wi++) {
        const uint32_t w = b->cci_q_words[m][q][wi];
        if ((w & 0xFU) == CCI2_OP_REPORT && wi + 1U == cnt) break;
        for (uint32_t k = 0U; k < 4U && bi < 16U; k++) {
            bytes[bi++] = (uint8_t)((w >> (k * 8U)) & 0xFFU);
        }
    }
    const uint32_t op = bytes[0] & 0xFU;
    const uint32_t len = (uint32_t)(bytes[0] >> 4);
    if (op == CCI2_OP_WRITE && len >= 3U) {
        b->attempts++;
        if (b->fail_at != 0U && (b->wr_cnt + 1U) == b->fail_at && b->fail_remaining > 0U) {
            b->fail_remaining--;
            b->cci_st = (m == 0U) ? CCI2_IRQ_M0_Q0_NACK_ERR : CCI2_IRQ_M1_Q0_NACK_ERR;
            return;
        }
        assert(b->wr_cnt < (uint32_t)(sizeof(b->wrs) / sizeof(b->wrs[0])));
        WrRec *r = &b->wrs[b->wr_cnt++];
        memset(r, 0, sizeof(*r));
        r->region = QCOM_CAM_REG_CCI0;
        r->master = m;
        r->addr7 = addr7;
        r->reg = (uint16_t)(((uint16_t)bytes[1] << 8) | bytes[2]);
        if (len >= 4U) {
            r->val = (uint16_t)(((uint16_t)bytes[3] << 8) | bytes[4]);
            r->nbytes = 2U;
        } else {
            r->val = bytes[3];
            r->nbytes = 1U;
        }
    }
    b->cci_st = (m == 0U) ? CCI2_IRQ_M0_Q0_REPORT : CCI2_IRQ_M1_Q0_REPORT;
}

static void sb_wr(void *ctx, uint32_t region, uint32_t off, uint32_t val)
{
    FakeSensorBus *b = (FakeSensorBus *)ctx;
    if (region != QCOM_CAM_REG_CCI0) return;
    if (off == CCI2_RESET_CMD) {
        b->cci_st = CCI2_IRQ_RST_DONE_ACK;
        memset(b->cci_q_cnt, 0, sizeof(b->cci_q_cnt));
        return;
    }
    if (off == CCI2_IRQ_CLEAR_0) {
        b->cci_st &= ~val;
        return;
    }
    if (off == CCI2_HALT_REQ) {
        b->cci_st |= CCI2_IRQ_M0_HALT_ACK | CCI2_IRQ_M1_HALT_ACK;
        return;
    }
    if (off == CCI2_QUEUE_START) {
        for (uint32_t m = 0U; m < 2U; m++) {
            for (uint32_t q = 0U; q < 2U; q++) {
                if (val & (1U << (m * 2U + q))) sb_exec_queue(b, m, q);
            }
        }
        return;
    }
    for (uint32_t m = 0U; m < 2U; m++) {
        for (uint32_t q = 0U; q < 2U; q++) {
            if (off == CCI2_Q_LOAD_DATA(m, q)) {
                uint32_t *c = &b->cci_q_cnt[m][q];
                assert(*c < 8U);
                b->cci_q_words[m][q][(*c)++] = val;
                return;
            }
        }
    }
}

static void sb_udelay(void *ctx, uint32_t us)
{
    FakeSensorBus *b = (FakeSensorBus *)ctx;
    if (b->wr_cnt > 0U) b->wrs[b->wr_cnt - 1U].udelay_after = us;
    b->udelay_total += us;
    b->udelay_calls++;
}

static void sb_msleep(void *ctx, uint32_t ms)
{
    FakeSensorBus *b = (FakeSensorBus *)ctx;
    b->msleep_total += ms;
}

static int find_table_entry(const QcomCamSensorReg *tbl, uint32_t count,
                            uint16_t reg, uint16_t val, uint8_t nbytes, uint16_t delay_us)
{
    for (uint32_t i = 0U; i < count; i++) {
        if (tbl[i].reg == reg && tbl[i].val == val && tbl[i].nbytes == nbytes &&
            tbl[i].delay_us == delay_us) {
            return (int)i;
        }
    }
    return -1;
}

static const WrRec *find_wr(const FakeSensorBus *b, uint16_t reg)
{
    for (uint32_t i = 0U; i < b->wr_cnt; i++) {
        if (b->wrs[i].reg == reg) return &b->wrs[i];
    }
    return NULL;
}

int main(void)
{
    const QcomCamSensorDesc *front = qcom_cam_sensor_desc(QCOM_CAM_FRONT);
    assert(front);
    assert(front->raw_width == S5K3P9_RAW_WIDTH &&
           front->raw_height == S5K3P9_RAW_HEIGHT &&
           front->raw_stride == S5K3P9_RAW_STRIDE &&
           front->raw_bytes == S5K3P9_RAW_BYTES);
    assert(front->raw_width == 2304U && front->raw_height == 1728U);
    assert(front->raw_stride == 2880U && (front->raw_stride % 16U) == 0U);
    assert(front->raw_bytes == 4976640U);
    assert(front->bayer_fmt == QCOM_CAM_BAYER_GRBG);
    assert(front->cci_region == QCOM_CAM_REG_CCI0 && front->cci_master == 0U &&
           front->i2c_addr7 == 0x10U);
    assert(front->chip_id_reg == 0x0000U && front->chip_id_reg_bytes == 2U &&
           front->chip_id_val_bytes == 2U && front->expected_chip_id == 0x3109U);

    uint32_t init_n = 0U, mode_n = 0U, on_n = 0U, off_n = 0U;
    const QcomCamSensorReg *init = qcom_cam_s5k3p9_init_regs(&init_n);
    const QcomCamSensorReg *mode = qcom_cam_s5k3p9_mode_regs(&mode_n);
    const QcomCamSensorReg *on = qcom_cam_s5k3p9_stream_on_regs(&on_n);
    const QcomCamSensorReg *off = qcom_cam_s5k3p9_stream_off_regs(&off_n);
    assert(init && mode && on && off);
    assert(init_n == 1524U && mode_n == 72U && on_n == 2U && off_n == 1U);

    /* Key S5K3P9 entries copied from xigua (cba129f) and the 3000us delay. */
    for (uint32_t i = 0U; i < init_n; i++) {
        assert(init[i].nbytes == 2U);
        assert(init[i].delay_us == 0U || (init[i].reg == 0x6010U && init[i].val == 0x0001U &&
                                          init[i].delay_us == 3000U));
    }
    assert(find_table_entry(init, init_n, 0x6028U, 0x4000U, 2U, 0U) == 0);
    const int init_delay_idx = find_table_entry(init, init_n, 0x6010U, 0x0001U, 2U, 3000U);
    assert(init_delay_idx == 3);
    assert(find_table_entry(mode, mode_n, 0x034CU, 0x0900U, 2U, 0U) >= 0); /* width 2304 */
    assert(find_table_entry(mode, mode_n, 0x034EU, 0x06C0U, 2U, 0U) >= 0); /* height 1728 */
    assert(find_table_entry(mode, mode_n, 0x0340U, 0x0BC0U, 2U, 0U) >= 0); /* FLL 3008 */
    assert(find_table_entry(mode, mode_n, 0x0342U, 0x1800U, 2U, 0U) >= 0); /* HTS 6144 */
    assert(find_table_entry(mode, mode_n, 0x0202U, 0x0800U, 2U, 0U) >= 0);
    assert(on[0].reg == 0x0100U && on[0].val == 0x0100U && on[0].nbytes == 2U);
    assert(on[1].reg == 0x0101U && on[1].val == 0x0000U && on[1].nbytes == 1U);
    assert(off[0].reg == 0x0100U && off[0].val == 0x0003U && off[0].nbytes == 2U);
    for (uint32_t i = 0U; i < mode_n; i++) assert(mode[i].delay_us == 0U);
    assert(on_n == 2U && off_n == 1U);

    QcomCamOps ops = {0};
    FakeSensorBus b;
    memset(&b, 0, sizeof(b));
    ops.ctx = &b;
    ops.rd32 = sb_rd;
    ops.wr32 = sb_wr;
    ops.udelay = sb_udelay;
    ops.msleep = sb_msleep;

    /* 1. Front S5K3P9 start: init (delay after index 3) + mode + stream-on. */
    uint32_t ok = 123U, ferr = 123U;
    assert(qcom_cam_sensor_start_stream(&ops, QCOM_CAM_FRONT, &ok, &ferr) == 0U);
    assert(ferr == 0U && ok == init_n + mode_n + on_n);
    assert(b.wr_cnt == init_n + mode_n + on_n);
    assert(b.attempts == b.wr_cnt);
    assert(b.udelay_total == 3000U && b.udelay_calls == 1U && b.msleep_total == 0U);
    assert(b.wrs[init_delay_idx].reg == 0x6010U && b.wrs[init_delay_idx].udelay_after == 3000U);
    for (uint32_t i = 0U; i < b.wr_cnt; i++) {
        assert(b.wrs[i].region == QCOM_CAM_REG_CCI0 && b.wrs[i].master == 0U &&
               b.wrs[i].addr7 == 0x10U);
        if (i != (uint32_t)init_delay_idx) assert(b.wrs[i].udelay_after == 0U);
    }
    const WrRec *last1 = &b.wrs[b.wr_cnt - 2U];
    const WrRec *last0 = &b.wrs[b.wr_cnt - 1U];
    assert(last1->reg == 0x0100U && last1->val == 0x0100U && last1->nbytes == 2U);
    assert(last0->reg == 0x0101U && last0->val == 0x0000U && last0->nbytes == 1U);

    /* 2. S5K3P9 AE register mapping (xigua apply_sensor_ae clamps). */
    memset(&b, 0, sizeof(b));
    assert(qcom_cam_sensor_set_exposure(&ops, QCOM_CAM_FRONT, 0U) == 0U);
    assert(b.wrs[0].reg == 0x0202U && b.wrs[0].val == 16U && b.wrs[0].nbytes == 2U);
    assert(qcom_cam_sensor_set_exposure(&ops, QCOM_CAM_FRONT, 100U) == 0U);
    assert(b.wrs[1].reg == 0x0202U && b.wrs[1].val == 100U && b.wrs[1].nbytes == 2U);
    assert(qcom_cam_sensor_set_exposure(&ops, QCOM_CAM_FRONT, 0x12345U) == 0U);
    assert(b.wrs[2].reg == 0x0202U && b.wrs[2].val == 2990U && b.wrs[2].nbytes == 2U);
    assert(b.wr_cnt == 3U);

    assert(qcom_cam_sensor_set_gain(&ops, QCOM_CAM_FRONT, 0U) == 0U);
    assert(b.wrs[3].reg == 0x0204U && b.wrs[3].val == 0x0020U && b.wrs[3].nbytes == 2U);
    assert(qcom_cam_sensor_set_gain(&ops, QCOM_CAM_FRONT, 0x0100U) == 0U);
    assert(b.wrs[4].reg == 0x0204U && b.wrs[4].val == 0x0100U && b.wrs[4].nbytes == 2U);
    assert(qcom_cam_sensor_set_gain(&ops, QCOM_CAM_FRONT, 0xFFFFU) == 0U);
    assert(b.wrs[5].reg == 0x0204U && b.wrs[5].val == 0x0200U && b.wrs[5].nbytes == 2U);
    assert(b.wr_cnt == 6U);

    /* 3. Stop stream: front writes S5K3P9 stream-off, rear never writes old tables. */
    memset(&b, 0, sizeof(b));
    qcom_cam_sensor_stop_stream(&ops, QCOM_CAM_FRONT);
    assert(b.wr_cnt == 1U);
    assert(b.wrs[0].reg == 0x0100U && b.wrs[0].val == 0x0003U && b.wrs[0].nbytes == 2U);
    assert(b.wrs[0].master == 0U && b.wrs[0].addr7 == 0x10U);

    memset(&b, 0, sizeof(b));
    qcom_cam_sensor_stop_stream(&ops, QCOM_CAM_REAR_MAIN);
    assert(b.attempts == 0U && b.wr_cnt == 0U);

    /* 4. Rear OV64B40 stays gated: no S5KJN1/OV32D40 writes at all. */
    memset(&b, 0, sizeof(b));
    ok = 99U; ferr = 99U;
    assert(qcom_cam_sensor_start_stream(&ops, QCOM_CAM_REAR_MAIN, &ok, &ferr) == 0xDEAD1001U);
    assert(ok == 0U && ferr == 0U && b.attempts == 0U && b.wr_cnt == 0U);
    assert(qcom_cam_sensor_set_exposure(&ops, QCOM_CAM_REAR_MAIN, 100U) == 0xDEAD1001U);
    assert(qcom_cam_sensor_set_gain(&ops, QCOM_CAM_REAR_MAIN, 0x100U) == 0xDEAD1001U);
    assert(b.attempts == 0U && b.wr_cnt == 0U);

    /* 5. Unrecoverable NACK aborts the init table without reaching mode/stream-on. */
    memset(&b, 0, sizeof(b));
    b.fail_at = 6U;       /* 6th decoded write (index 5) */
    b.fail_remaining = 2U; /* initial attempt + one retry */
    ok = 0U; ferr = 0U;
    uint32_t rc = qcom_cam_sensor_start_stream(&ops, QCOM_CAM_FRONT, &ok, &ferr);
    assert(rc != 0U && rc == ferr && rc != 0xDEAD1001U);
    assert(ok == 5U && b.wr_cnt == 5U);
    assert(b.attempts == 7U); /* 5 successes + 2 failed attempts */
    /* sensor 0x6010 delay 3000us + 2 failed CCI attempts * (halt 100us + reset 100us). */
    assert(b.udelay_total == 3400U && b.udelay_calls == 5U);
    assert(b.wrs[init_delay_idx].udelay_after == 3000U);
    assert(find_wr(&b, 0x0100U) == NULL);
    assert(find_wr(&b, 0x034CU) == NULL);

    /* 6. Unrecoverable NACK before 0x6010 must not sleep or reach stream-on. */
    memset(&b, 0, sizeof(b));
    b.fail_at = 2U;
    b.fail_remaining = 2U;
    ok = 0U; ferr = 0U;
    rc = qcom_cam_sensor_start_stream(&ops, QCOM_CAM_FRONT, &ok, &ferr);
    assert(rc != 0U && rc == ferr && rc != 0xDEAD1001U);
    assert(ok == 1U && b.wr_cnt == 1U && b.attempts == 3U);
    /* Only CCI error cleanup ran: 2 failed attempts * (100us halt + 100us reset). */
    assert(b.udelay_total == 400U && b.udelay_calls == 4U);
    assert(find_wr(&b, 0x6010U) == NULL && find_wr(&b, 0x0100U) == NULL);

    printf("PASS cam_marble_sensor_host\n");
    return 0;
}
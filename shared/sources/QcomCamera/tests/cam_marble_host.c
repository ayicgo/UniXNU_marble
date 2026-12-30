/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Static/host regression for marble (SM7475) camera hardware wiring and guards. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "QcomCamHw.h"
#include "QcomCamCci.h"
#include "QcomCamSensor.h"
#include "QcomCamPipeline.h"

typedef struct {
    uint32_t region, off, val;
} WriteRec;

typedef struct {
    WriteRec wr[32768];
    uint32_t wr_count;
    uint32_t rsc_irq_status;
    uint32_t rsc_irq_countdown[3];
    uint32_t rsc_addr[3], rsc_data[3];
    uint32_t rsc_irqen_writes;
    uint32_t bcm_cnt;
    uint32_t rpmh_tx_cnt;
    uint32_t gcc_ahb_val;
    int pll0_locked, pll2_locked;
} Fake;

static void rec_wr(Fake *f, uint32_t region, uint32_t off, uint32_t val)
{
    if (region == QCOM_CAM_REG_APPS_RSC) {
        if (off == 0x0D00U) f->rsc_irqen_writes++;
        if (off == 0x0D08U) f->rsc_irq_status &= ~val;
        for (uint32_t t = 0; t < 3U; t++) {
            const uint32_t base = 0x0D00U + 672U * t;
            if (off == base + 0x34U) f->rsc_addr[t] = val;
            if (off == base + 0x38U) f->rsc_data[t] = val;
            if (off == base + 0x14U && (val & (1U << 24))) {
                f->rpmh_tx_cnt++;
                f->rsc_irq_countdown[t] = 3U;
                if (f->rsc_addr[t] == 0x30000U + 9U * 0x100U && f->bcm_cnt < 3U) f->bcm_cnt++;
                else if (f->rsc_addr[t] == 0x30000U + 10U * 0x100U && f->bcm_cnt < 3U) f->bcm_cnt++;
                else if (f->rsc_addr[t] == 0x30000U + 11U * 0x100U && f->bcm_cnt < 3U) f->bcm_cnt++;
            }
        }
    }
    if (f->wr_count < (uint32_t)(sizeof(f->wr) / sizeof(f->wr[0]))) {
        f->wr[f->wr_count].region = region;
        f->wr[f->wr_count].off = off;
        f->wr[f->wr_count].val = val;
        f->wr_count++;
    }
}

static uint32_t fake_rd(void *ctx, uint32_t region, uint32_t off)
{
    Fake *f = (Fake *)ctx;
    if (region == QCOM_CAM_REG_APPS_RSC) {
        if (off == 0U) return 0x00020000U; /* marble DRV2 major 2 (v2.7 layout) */
        if (off == 0x0D04U) {
            for (uint32_t t = 0; t < 3U; t++) {
                if (f->rsc_irq_countdown[t] && --f->rsc_irq_countdown[t] == 0U)
                    f->rsc_irq_status |= (1U << t);
            }
            return f->rsc_irq_status;
        }
        for (uint32_t t = 0; t < 3U; t++) {
            const uint32_t base = 0x0D00U + 672U * t;
            if (off == base + 0x18U) return 1U;
            /* Stale CMD_STATUS is intentional: completion must come from fresh IRQ. */
            if (off == base + 0x3CU) return 0x00010101U;
        }
        return 0U;
    }
    if (region == QCOM_CAM_REG_GCC) {
        if (off == SM8550_GCC_CAM_BCR) return 1U;
        if (off == SM8550_GCC_CAM_AHB_CBCR) return f->gcc_ahb_val ? f->gcc_ahb_val : 0x80000002U;
        return 1U;
    }
    if (region == QCOM_CAM_REG_CAMCC) {
        if (off == CAMCC_TITAN_TOP_GDSCR + 4U) return (1U << 16);
        if (off == CAMCC_PLL0_BASE + CAMCC_PLL_MODE) {
            return f->pll0_locked ? ((1U << 31) | 0x05U) : 0U;
        }
        if (off == CAMCC_PLL2_BASE + CAMCC_PLL_MODE) {
            return f->pll2_locked ? ((1U << 31) | 0x07U) : 0U;
        }
        return 1U;
    }
    if (region == QCOM_CAM_REG_CCI0 || region == QCOM_CAM_REG_CCI1) {
        if (off == CCI2_IRQ_STATUS_0) {
            return CCI2_IRQ_RST_DONE_ACK | CCI2_IRQ_M0_RD_DONE | CCI2_IRQ_M0_Q0_REPORT |
                   CCI2_IRQ_M1_RD_DONE | CCI2_IRQ_M1_Q0_REPORT;
        }
        if (off == CCI2_HW_VERSION) return 0x00020000U;
        return 0U;
    }
    (void)f;
    return 0U;
}

static void fake_wr(void *ctx, uint32_t region, uint32_t off, uint32_t val)
{
    Fake *f = (Fake *)ctx;
    rec_wr(f, region, off, val);
    if (region == QCOM_CAM_REG_GCC && off == SM8550_GCC_CAM_AHB_CBCR) {
        f->gcc_ahb_val = val & ~0x80000000U;
    }
    if (region == QCOM_CAM_REG_CAMCC) {
        if (off == CAMCC_PLL0_BASE + CAMCC_PLL_OPMODE && val == 1U) f->pll0_locked = 1;
        if (off == CAMCC_PLL2_BASE + CAMCC_PLL_MODE && val == 0x6U) f->pll2_locked = 1;
    }
}

static void fake_udelay(void *ctx, uint32_t us) { (void)ctx; (void)us; }
static void fake_msleep(void *ctx, uint32_t ms) { (void)ctx; (void)ms; }

static const WriteRec *find_wr(const Fake *f, uint32_t region, uint32_t off)
{
    for (uint32_t i = 0; i < f->wr_count; i++) {
        if (f->wr[i].region == region && f->wr[i].off == off) return &f->wr[i];
    }
    return NULL;
}

static uint32_t count_wr(const Fake *f, uint32_t region, uint32_t off)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < f->wr_count; i++) {
        if (f->wr[i].region == region && f->wr[i].off == off) n++;
    }
    return n;
}

static void put_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v & 0xFFU); p[1] = (uint8_t)(v >> 8); }
static void put_le32(uint8_t *p, uint32_t v) { put_le16(p, (uint16_t)v); put_le16(p + 2, (uint16_t)(v >> 16)); }

static void build_fake_cmd_db(uint8_t *db, uint32_t sz)
{
    memset(db, 0, sz);
    put_le32(db + 4U, 0x0C0330DBU);
    const char *names[] = {
        "xo.lvl", "mxc.lvl", "mmcx.lvl",
        /* marble_live.dts /soc/rsc@17a00000 resources */
        "smpb12", "bobc1", "smpc1", "ldoh4", "ldob5", "ldoc10",
        "CN0", "MM0", "MM1",
    };
    const uint32_t n = (uint32_t)(sizeof(names) / sizeof(names[0]));
    put_le16(db + 8U + 0U, 1U);
    put_le16(db + 8U + 2U, 0U);
    put_le16(db + 8U + 4U, 0x400U);
    put_le16(db + 8U + 6U, (uint16_t)n);
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *ent = db + 144U + 24U * i;
        memcpy(ent, names[i], strlen(names[i]));
        put_le32(ent + 16U, 0x30000U + 0x100U * i);
        if (i < 3U) {
            put_le16(ent + 20U, 6U);
            put_le16(ent + 22U, (uint16_t)(8U * i));
            uint8_t *d = db + 144U + 0x400U + 8U * i;
            put_le16(d + 0U, 0x40U);
            put_le16(d + 2U, 0x80U);
            put_le16(d + 4U, 256U);
        }
    }
}

int main(void)
{
    /* 1. Compile-time register map must match marble DTS + camcc-sm8450/sm8475. */
    assert(SM8550_CAM_PA_CSID_LITE0 == 0x0ACC6000ULL);
    assert(SM8550_CAM_PA_CSID_LITE1 == 0x0ACCA000ULL);
    assert(SM8550_CAM_PA_VFE_LITE0  == 0x0ACC6000ULL);
    assert(SM8550_CAM_PA_VFE_LITE1  == 0x0ACCA000ULL);
    assert(SM8550_CAM_SZ_CSID_LITE  == 0x00000A00U);
    assert(SM8550_CAM_SZ_VFE_LITE   == 0x00002800U);
    assert(SM8550_CAM_PA_CSIPHY2    == 0x0ACE8000ULL);
    assert(SM8550_CAM_SPI_CSID_LITE0 == 468U);
    assert(SM8550_CAM_SPI_CSID_LITE1 == 359U);
    assert(SM8550_CAM_SPI_VFE_LITE0  == 469U);
    assert(SM8550_CAM_SPI_VFE_LITE1  == 360U);
    assert(SM8550_CAM_SPI_CSIPHY2    == 479U);
    assert(SM8550_CAM_SPI_CSIPHY3    == 448U);
    assert(SM8550_GCC_CAM_BCR       == 0x36000U);
    assert(SM8550_GCC_CAM_NRT_AHB_CBCR == 0x36008U);
    assert(SM8550_GCC_CAM_HF_AXI_CBCR  == 0x36010U);
    assert(SM8550_GCC_CAM_XO_CBCR      == 0x36020U);
    assert(CAMCC_MCLK5_RCGR == 0x1508CU && CAMCC_MCLK5_CBCR == 0x150A4U);
    assert(CAMCC_CSI2PHYTIMER_RCGR == 0x15124U && CAMCC_CSI2PHYTIMER_CBCR == 0x1513CU);
    assert(CAMCC_CSIPHY2_CBCR == 0x15140U);

    /* 2. Sensor topology (marble_live.dts). */
    const QcomCamSensorDesc *rear = qcom_cam_sensor_desc(QCOM_CAM_REAR_MAIN);
    const QcomCamSensorDesc *front = qcom_cam_sensor_desc(QCOM_CAM_FRONT);
    assert(rear && front);
    assert(rear->cci_idx == 0U && rear->cci_region == QCOM_CAM_REG_CCI0 && rear->cci_master == 1);
    assert(rear->i2c_addr7 == 0x10U && rear->csiphy_id == 2 && rear->csiphy_region == QCOM_CAM_REG_CSIPHY2);
    assert(rear->reset_gpio == 126U);
    assert(rear->csi_lanes == 3U && rear->lane_assign == 0x0210U && rear->phy_type == 1U);
    assert(rear->raw_width == 1920U && rear->raw_height == 1080U && rear->raw_stride == 2400U);
    assert(rear->chip_id_reg == 0x300AU && rear->chip_id_reg_bytes == 2U &&
           rear->chip_id_val_bytes == 3U && rear->expected_chip_id == 0x566442U);
    assert(rear->csid_spi == 468U && rear->vfe_spi == 469U && rear->csiphy_spi == 479U);
    assert(front->cci_idx == 0U && front->cci_region == QCOM_CAM_REG_CCI0 && front->cci_master == 0);
    assert(front->i2c_addr7 == 0x10U && front->csiphy_id == 3 && front->csiphy_region == QCOM_CAM_REG_CSIPHY3);
    assert(front->reset_gpio == 127U);
    assert(front->chip_id_reg == 0U && front->chip_id_reg_bytes == 2U &&
           front->chip_id_val_bytes == 2U && front->expected_chip_id == 0x3109U);
    assert(front->csid_spi == 359U && front->vfe_spi == 360U && front->csiphy_spi == 448U);
    assert(front->raw_width == 2304U && front->raw_height == 1728U && front->raw_stride == 2880U);
    uint8_t rid[3] = {0x56, 0x64, 0x42};
    assert(qcom_cam_sensor_validate_id(QCOM_CAM_REAR_MAIN, rid, 3U) == 0);
    uint8_t fid[2] = {0x31, 0x09};
    assert(qcom_cam_sensor_validate_id(QCOM_CAM_FRONT, fid, 2U) == 0);
    assert(qcom_cam_sensor_validate_id(QCOM_CAM_REAR_MAIN, rid, 2U) == -1);

    QcomCamOps ops = {0};
    Fake fake = {0};
    ops.ctx = &fake;
    ops.rd32 = fake_rd;
    ops.wr32 = fake_wr;
    ops.udelay = fake_udelay;
    ops.msleep = fake_msleep;

    /* Rear OV64B40 official init(1810)+mode5(186)+stream-on(0x0100=1), exposure
     * 0x3500..2 and gain 0x3508/9 all go out over CCI0 M1 addr 0x10. */
    uint32_t ok = 0U, err = 1U;
    assert(qcom_cam_sensor_start_stream(&ops, QCOM_CAM_REAR_MAIN, &ok, &err) == 0U);
    assert(ok == 1996U && err == 0U);
    uint32_t cc = fake.wr_count;
    assert(qcom_cam_sensor_set_exposure(&ops, QCOM_CAM_REAR_MAIN, 2404U) == 0U);
    assert(fake.wr_count > cc);
    cc = fake.wr_count;
    assert(qcom_cam_sensor_set_gain(&ops, QCOM_CAM_REAR_MAIN, 0x0800U) == 0U);
    assert(fake.wr_count > cc);
    cc = fake.wr_count;
    qcom_cam_sensor_stop_stream(&ops, QCOM_CAM_REAR_MAIN);
    assert(fake.wr_count > cc);

    /* 3. CCI init sets SCL stretch bit and 37.5 MHz fast timing. */
    assert(qcom_cam_cci_reset_init(&ops, QCOM_CAM_REG_CCI0, 1, QCOM_CAM_CCI_FAST) == 1);
    const WriteRec *m0 = find_wr(&fake, QCOM_CAM_REG_CCI0, CCI2_MISC_CTL(0));
    const WriteRec *m1 = find_wr(&fake, QCOM_CAM_REG_CCI0, CCI2_MISC_CTL(1));
    assert(m0 && m1 && m0->val == 0x63U && m1->val == 0x63U); /* marble DTS: SCL stretch disabled */
    memset(&fake, 0, sizeof(fake));

    /* 4. Hardware power-up uses marble GCC/CAMCC/MCLK5/CSIPHY2 and marble TLMM pins. */
    uint8_t db[4096];
    build_fake_cmd_db(db, sizeof(db));
    QcomCamBringupState st;
    int pu = qcom_cam_hw_power_up(&ops, db, sizeof(db), 0U, &st);
    if (pu != 0) fprintf(stderr, "power_up rc=%d err=%d rpmh_mask=0x%x gcc_ahb=0x%x\n", pu, st.error, st.rpmh_mask, st.gcc_ahb);
    assert(pu == 0);
    assert(st.rpmh_mask == 0x000701FFU); /* xo+mxc+mmcx, 6 marble rails, 3 BCMs */
    assert(fake.bcm_cnt == 3U);
    assert(fake.rpmh_tx_cnt == 3U + 6U * 3U + 3U);
    assert(fake.rsc_irqen_writes == 0U);
    for (uint32_t t = 0; t < 3U; t++) assert(fake.rsc_irq_countdown[t] == 0U);
    assert(find_wr(&fake, QCOM_CAM_REG_GCC, 0x36000U) != NULL);
    assert(count_wr(&fake, QCOM_CAM_REG_GCC, 0x26000U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, 0x131B8U) == 0U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK5_CBCR) != NULL);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSI2PHYTIMER_CBCR) != NULL);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSIPHY2_CBCR) != NULL);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK4_CBCR) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSI4PHYTIMER_CBCR) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSIPHY4_CBCR) == 0U);
    const WriteRec *mclk2 = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_RCGR + 4U);
    const WriteRec *mclk5 = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK5_RCGR + 4U);
    const uint32_t hwctl = 1U << 20; /* HW_CLK_CTRL_MODE (camcc-waipio.c) */
    const uint32_t mclk_cfg = (0U << 8) | 1U | hwctl; /* 19.2 MHz TCXO (marble DTS 0x124f800) */
    assert(mclk2 && mclk2->val == mclk_cfg);
    assert(mclk5 && mclk5->val == mclk_cfg);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_RCGR + 8U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_RCGR + 12U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_RCGR + 16U) == 0U);
    const WriteRec *fast_ahb = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_FAST_AHB_RCGR + 4U);
    const WriteRec *ife_lite = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_IFE_LITE_RCGR + 4U);
    const WriteRec *ife_csid = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_IFE_LITE_CSID_RCGR + 4U);
    const WriteRec *csi2 = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSI2PHYTIMER_RCGR + 4U);
    const WriteRec *csi3 = find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_CSI3PHYTIMER_RCGR + 4U);
    assert(fast_ahb && fast_ahb->val == ((1U << 8) | 7U | hwctl)); /* PLL0_MAIN/4 */
    assert(ife_lite && ife_lite->val == ((3U << 8) | 1U | hwctl)); /* PLL0_ODD/1 */
    assert(ife_csid && ife_csid->val == ((3U << 8) | 1U | hwctl)); /* PLL0_ODD/1 */
    assert(csi2 && csi2->val == ((3U << 8) | 1U | hwctl));         /* PLL0_ODD/1 */
    assert(csi3 && csi3->val == ((3U << 8) | 1U | hwctl));         /* PLL0_ODD/1 */
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK4_RCGR + 4U) == 0U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_PLL2_BASE + CAMCC_RIV_USER_CTL)->val == 0x1U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_PLL2_BASE + CAMCC_RIV_USER_CTL_U)->val == 0x0U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_PLL2_BASE + CAMCC_RIV_CONFIG_CTL)->val == 0x10000030U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_PLL2_BASE + CAMCC_RIV_CONFIG_CTL_U)->val == 0x80890263U);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_PLL2_BASE + CAMCC_RIV_CONFIG_CTL_U1)->val == 0x217U);

    /* TLMM: MCLK2/GPIO102, MCLK5/GPIO105, CCI0 110..113; resets 126/127. */
    const WriteRec *tl102 = find_wr(&fake, QCOM_CAM_REG_TLMM, 102U * 0x1000U);
    const WriteRec *tl105 = find_wr(&fake, QCOM_CAM_REG_TLMM, 105U * 0x1000U);
    assert(tl102 && (tl102->val & 0xFU) == 0x4U); /* func1 */
    assert(tl105 && (tl105->val & 0xFU) == 0x4U);
    for (uint32_t g = 110U; g <= 113U; g++) {
        const WriteRec *w = find_wr(&fake, QCOM_CAM_REG_TLMM, g * 0x1000U);
        assert(w && (w->val & 0x3U) == 3U && ((w->val >> 2) & 0xFU) == 1U && (w->val & (1U << 13)) != 0U);
        const uint32_t drv = (w->val >> 6) & 0x7U;
        assert(drv == ((g <= 111U) ? 0U : 1U)); /* DTS: M0 2 mA, M1 4 mA */
    }
    assert(count_wr(&fake, QCOM_CAM_REG_TLMM, 104U * 0x1000U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_TLMM, 118U * 0x1000U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_TLMM, 120U * 0x1000U) == 0U);
    assert(count_wr(&fake, QCOM_CAM_REG_TLMM, 208U * 0x1000U) == 0U);
    const WriteRec *rst126 = find_wr(&fake, QCOM_CAM_REG_TLMM, 126U * 0x1000U);
    const WriteRec *rst127 = find_wr(&fake, QCOM_CAM_REG_TLMM, 127U * 0x1000U);
    assert(rst126 && rst127);

    /* Safe power-down gates MCLK2+MCLK5, never MCLK4. */
    memset(&fake, 0, sizeof(fake));
    qcom_cam_hw_power_down_safe(&ops);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_CBCR) != NULL);
    assert(find_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK5_CBCR) != NULL);
    assert(count_wr(&fake, QCOM_CAM_REG_CAMCC, CAMCC_MCLK4_CBCR) == 0U);
    assert(find_wr(&fake, QCOM_CAM_REG_TLMM, 126U * 0x1000U + 4U)->val == 0U);

    /* 5. Marble pipeline start: CSIPHY2 C-PHY 3-phase, CSID0 lane_type=CPHY,
     * VFE_LITE0 32-bit IOVA WM start, then OV64B40 stream-on. */
    QcomCamPipeline pipe;
    qcom_cam_pipeline_init(&pipe, &ops);
    pipe.powered_up = 1U;
    pipe.sensors_awake = 1U;
    static uint8_t buf0[12U * 1024U * 1024U], buf1[12U * 1024U * 1024U];
    Fake pipe_fake = {0};
    pipe.ops.ctx = &pipe_fake;
    assert(qcom_cam_pipeline_attach_dma(&pipe, 0U, buf0, 0x10000000ULL, buf1, 0x11000000ULL,
                                        (uint32_t)sizeof(buf0), 1) == 0);
    memset(&pipe_fake, 0, sizeof(pipe_fake));
    assert(qcom_cam_pipeline_start(&pipe, 0U) == 0);
    assert(pipe.streams[0].streaming == 1U);
    assert(pipe_fake.wr_count > 0U);
    int saw_lane = 0, saw_cphy_exit = 0, saw_rx_cfg0 = 0, saw_vfe_addr = 0;
    for (uint32_t i = 0; i < pipe_fake.wr_count; i++) {
        const WriteRec *w = &pipe_fake.wr[i];
        if (w->region == QCOM_CAM_REG_CSIPHY2 && w->off == 0x1014U && w->val == 0x2AU) saw_lane = 1;
        if (w->region == QCOM_CAM_REG_CSIPHY2 && w->off == 0x1000U && w->val == 0x0EU) saw_cphy_exit = 1;
        if (w->region == QCOM_CAM_REG_CSID_LITE0 && w->off == CSID780_RX_CFG0 &&
            w->val == (2U | (0x0210U << 4) | (3U << 20) | (1U << 24))) saw_rx_cfg0 = 1;
        if (w->region == QCOM_CAM_REG_VFE_LITE0 && w->off == VFE680_BUS_WM_IMAGE_ADDR(0U) &&
            w->val == 0x10000000U) saw_vfe_addr = 1;
    }
    assert(saw_lane && saw_cphy_exit && saw_rx_cfg0 && saw_vfe_addr);

    printf("PASS cam_marble_host\n");
    return 0;
}
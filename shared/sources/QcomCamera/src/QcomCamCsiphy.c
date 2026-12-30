/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamCsiphy.c - SM8550 CSIPHY 3PH Gen2 (1.0) sequence and 100-entry lane register table.
 *
 * Aligns 1:1 with Linux drivers/media/platform/qcom/camss/camss-csiphy-3ph-1-0.c.
 */
#include "QcomCamCsiphy.h"

/* Xiaomi marble CSIPHY v2.1.3-m16t D-PHY table (csiphy_2ph_v2_1_3_reg_m16t,
 * 5 lane rows x 23 entries, DNP/SKEW_CAL skipped, skew_cal_enable = 0).
 * Row order preserves QCOM's lane_pos 0..4 programming order. */
static const QcomCamCsiphyReg kCsiphyM16tDphyRegs[87] QCOM_CAM_RO_DATA = {
    { 0x0094U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x00A0U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0090U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0098U, 0x08U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0094U, 0x07U, 1U, CSIPHY_PARAM_DEFAULT }, { 0x0030U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0000U, 0x92U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0038U, 0xFEU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x002CU, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0034U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x001CU, 0x0AU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0014U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x003CU, 0xB8U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0004U, 0x0DU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0020U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0008U, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER },
    { 0x0010U, 0x62U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E94U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0EA0U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E90U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0E98U, 0x08U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E94U, 0x07U, 1U, CSIPHY_PARAM_DEFAULT }, { 0x0E30U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E28U, 0x04U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0E00U, 0x80U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E0CU, 0xFFU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E38U, 0x1FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E2CU, 0x01U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0E34U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E1CU, 0x0AU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E14U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E3CU, 0xB8U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0E04U, 0x0DU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E20U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0E08U, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0E10U, 0x62U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0494U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x04A0U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0490U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0498U, 0x08U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0494U, 0x07U, 1U, CSIPHY_PARAM_DEFAULT }, { 0x0430U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0400U, 0x92U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0438U, 0xFEU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x042CU, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0434U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x041CU, 0x0AU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0414U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x043CU, 0xB8U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0404U, 0x0DU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0420U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0408U, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER },
    { 0x0410U, 0x62U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0894U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x08A0U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0890U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0898U, 0x08U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0894U, 0x07U, 1U, CSIPHY_PARAM_DEFAULT }, { 0x0830U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0800U, 0x92U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0838U, 0xFEU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x082CU, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0834U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x081CU, 0x0AU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0814U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x083CU, 0xB8U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0804U, 0x0DU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0820U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0808U, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0810U, 0x62U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C94U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0CA0U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0C90U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C98U, 0x08U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C94U, 0x07U, 1U, CSIPHY_PARAM_DEFAULT }, { 0x0C30U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0C00U, 0x92U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C38U, 0xFEU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C2CU, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C34U, 0x0FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0C1CU, 0x0AU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C14U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C3CU, 0xB8U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C04U, 0x0DU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0C20U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0C08U, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0C10U, 0x62U, 0U, CSIPHY_PARAM_DEFAULT },
};

/* QCOM csiphy_3ph_v2_1_3_reg + datarate_213_1p2Gsps (marble CSIPHY2 is
 * qcom,csiphy-v2.1.3-m16t; OV64B40 mode5 runs C-PHY 3-trio 3.072 Gbps/trio). */
static const QcomCamCsiphyReg kCsiphyV213CphyRegs[84] QCOM_CAM_RO_DATA = {
    { 0x0268U, 0xF1U, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0294U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x02F4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x02F8U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x02FCU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x02F0U, 0x00U, 2U, CSIPHY_PARAM_DEFAULT },
    { 0x02F0U, 0xEFU, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0204U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x020CU, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0208U, 0x00U, 0U, CSIPHY_PARAM_SETTLE_CNT_HIGHER },
    { 0x0210U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x02E4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x02E8U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x02ECU, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0218U, 0x3EU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x021CU, 0x41U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0220U, 0x41U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0224U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0228U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x022CU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0264U, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0284U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0244U, 0xB2U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0310U, 0x35U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x02BCU, 0xD0U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0254U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0240U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0260U, 0xA8U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0668U, 0xF1U, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0694U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x06F4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x06F8U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x06FCU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x06F0U, 0x00U, 2U, CSIPHY_PARAM_DEFAULT },
    { 0x06F0U, 0xEFU, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0604U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x060CU, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0608U, 0x00U, 0U, CSIPHY_PARAM_SETTLE_CNT_HIGHER },
    { 0x0610U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x06E4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x06E8U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x06ECU, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0618U, 0x3EU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x061CU, 0x41U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0620U, 0x41U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0624U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0628U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x062CU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0664U, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0684U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0644U, 0xB2U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0710U, 0x35U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x06BCU, 0xD0U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0654U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0640U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0660U, 0xA8U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A68U, 0xF1U, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0A94U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0AF4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0AF8U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0AFCU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0AF0U, 0x00U, 2U, CSIPHY_PARAM_DEFAULT },
    { 0x0AF0U, 0xEFU, 100U, CSIPHY_PARAM_DEFAULT }, { 0x0A04U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A0CU, 0x10U, 0U, CSIPHY_PARAM_SETTLE_CNT_LOWER }, { 0x0A08U, 0x00U, 0U, CSIPHY_PARAM_SETTLE_CNT_HIGHER },
    { 0x0A10U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0AE4U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0AE8U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0AECU, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A18U, 0x3EU, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A1CU, 0x41U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A20U, 0x41U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A24U, 0x7FU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A28U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A2CU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A64U, 0x01U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A84U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A44U, 0xB2U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0B10U, 0x35U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0ABCU, 0xD0U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A54U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A40U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A60U, 0xA8U, 100U, CSIPHY_PARAM_DEFAULT },
};

/* Xiaomi marble CSIPHY v2.1.3-m16t C-PHY data-rate table, bandwidth 3.42 Gbps
 * (1500 Msps x 2.28 bits/symbol), per-trio tables from
 * data_rate_delta_table_2_1_3_xiaomi_m16t. OV64B40 1080p120 RAW10 is
 * 9.216 Gbps aggregate = 3.072 Gbps/trio, selecting the 3.42 G table.
 * QCOM allows different per-lane values (lane1 0x0674=0x07) and skips DNP. */
static const QcomCamCsiphyReg kCsiphyM16tRate3420Lane0[8] QCOM_CAM_RO_DATA = {
    { 0x0270U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0274U, 0x03U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0278U, 0x45U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0288U, 0x20U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x028CU, 0x30U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x026CU, 0x3DU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0290U, 0x02U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0214U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT },
};
static const QcomCamCsiphyReg kCsiphyM16tRate3420Lane1[8] QCOM_CAM_RO_DATA = {
    { 0x0670U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0674U, 0x07U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0678U, 0x45U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0688U, 0x20U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x068CU, 0x30U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x066CU, 0x3DU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0690U, 0x02U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0614U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT },
};
static const QcomCamCsiphyReg kCsiphyM16tRate3420Lane2[9] QCOM_CAM_RO_DATA = {
    { 0x0A70U, 0x00U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A74U, 0x07U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A78U, 0x45U, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A88U, 0x20U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A8CU, 0x30U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A6CU, 0x3DU, 0U, CSIPHY_PARAM_DEFAULT },
    { 0x0A90U, 0x02U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x0A14U, 0x09U, 0U, CSIPHY_PARAM_DEFAULT }, { 0x108CU, 0x00U, 0U, CSIPHY_PARAM_DEFAULT },
};
static const uint8_t kCsiphyM16tRate3420Count[3] QCOM_CAM_RO_DATA = { 8U, 8U, 9U };

const QcomCamCsiphyReg *qcom_cam_csiphy_sm8550_regs(uint32_t *out_count)
{
    if (out_count) *out_count = 87U;
    return kCsiphyM16tDphyRegs;
}

uint8_t qcom_cam_csiphy_settle_cnt(uint64_t link_freq_hz, uint64_t timer_clk_hz)
{
    if (link_freq_hz == 0ULL || timer_clk_hz == 0ULL) return 0U;
    const uint64_t ui_ps = (1000000000000ULL / link_freq_hz) / 2ULL;
    const uint64_t t_hs_settle_ps = 85000ULL + 6ULL * ui_ps;
    const uint64_t timer_period_ps = 1000000000000ULL / timer_clk_hz;
    if (timer_period_ps == 0ULL) return 0U;
    const uint64_t raw = t_hs_settle_ps / timer_period_ps;
    return (raw > 6ULL) ? (uint8_t)(raw - 6ULL) : 0U;
}

uint8_t qcom_cam_csiphy_lane_mask(uint8_t lane_cnt, const uint8_t *lane_pos)
{
    uint8_t val = (1U << 7); /* CSIPHY_3PH_CMN_CSI_COMMON_CTRL5_CLK_ENABLE */
    if (!lane_pos || lane_cnt == 0U || lane_cnt > 4U) {
        return (uint8_t)(val | 0x55U); /* default 4 lanes at pos 0..3 -> 0xD5 */
    }
    for (uint8_t i = 0; i < lane_cnt; i++) {
        val |= (uint8_t)(1U << ((lane_pos[i] & 3U) * 2U));
    }
    return val;
}

/* C-PHY lane enable uses CPHY_LANE_0/1/2 = bits 1/3/5 (no D-PHY clock-lane bit). */
uint8_t qcom_cam_csiphy_cphy_lane_mask(uint8_t lane_cnt, const uint8_t *lane_pos)
{
    if (!lane_pos || lane_cnt == 0U || lane_cnt > 3U) {
        return 0x2AU; /* default trios at positions 0,1,2 */
    }
    uint8_t val = 0U;
    for (uint8_t i = 0; i < lane_cnt; i++) {
        const uint8_t pos = (uint8_t)(lane_pos[i] & 3U);
        if (pos < 3U) val |= (uint8_t)(1U << (pos * 2U + 1U));
    }
    return val;
}

/* m16t D-PHY start sequence aligned with cam_csiphy_core.c:
 * reset enter (lane_enable=0, 0x1000=1) -> common/lane en -> 87-entry
 * per-lane D-PHY table -> IRQ masks -> reset exit 0x02. */
void qcom_cam_csiphy_enable(const QcomCamOps *ops, uint32_t region,
                            uint8_t lane_cnt, const uint8_t *lane_pos,
                            uint64_t link_freq_hz, uint64_t timer_clk_hz)
{
    if (!ops) return;
    const uint8_t settle = qcom_cam_csiphy_settle_cnt(link_freq_hz, timer_clk_hz);
    const uint8_t lmask  = qcom_cam_csiphy_lane_mask(lane_cnt, lane_pos);

    ops->wr32(ops->ctx, region, 0x1014U, 0x00U);
    ops->wr32(ops->ctx, region, 0x1000U, 0x01U);
    if (ops->udelay) ops->udelay(ops->ctx, 1U);

    /* csiphy_common_reg_2_1_3 */
    ops->wr32(ops->ctx, region, 0x1014U, lmask);
    ops->wr32(ops->ctx, region, 0x1084U, 0x00U);
    ops->wr32(ops->ctx, region, 0x1018U, 0x01U);
    ops->wr32(ops->ctx, region, 0x101CU, 0x7AU);

    for (uint32_t i = 0; i < 87U; i++) {
        const QcomCamCsiphyReg *r = &kCsiphyM16tDphyRegs[i];
        uint32_t val = r->val;
        if (r->type == CSIPHY_PARAM_SETTLE_CNT_LOWER) {
            val = (uint32_t)settle;
        } else if (r->type == CSIPHY_PARAM_SETTLE_CNT_HIGHER) {
            val = ((uint32_t)settle >> 8) & 0xFFU;
        }
        ops->wr32(ops->ctx, region, r->addr, val);
        if (r->delay_us && ops->udelay) ops->udelay(ops->ctx, r->delay_us);
    }

    /* csiphy_irq_reg_2_1_3 */
    ops->wr32(ops->ctx, region, 0x102CU, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1030U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1034U, 0xFBU);
    ops->wr32(ops->ctx, region, 0x1038U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x103CU, 0x7FU);
    ops->wr32(ops->ctx, region, 0x1040U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1044U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1048U, 0xEFU);
    ops->wr32(ops->ctx, region, 0x104CU, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1050U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1054U, 0xFFU);
    if (ops->udelay) ops->udelay(ops->ctx, 100U);

    ops->wr32(ops->ctx, region, 0x1000U, 0x02U);
}

/* QCOM csiphy-v2.1.3 3-phase (C-PHY) path for marble m16t:
 * reset enter (lane_enable=0) -> common/lane en -> per-lane m16t 3.42G
 * data-rate table -> 84-entry 3-phase base table -> IRQ masks -> reset exit
 * 0x0E (delayed 0xBE8 us). */
static void qcom_cam_csiphy_enable_cphy(const QcomCamOps *ops, uint32_t region,
                                        uint8_t lane_cnt, const uint8_t *lane_pos,
                                        uint64_t link_freq_hz, uint64_t timer_clk_hz)
{
    if (!ops) return;
    const uint8_t settle = qcom_cam_csiphy_settle_cnt(link_freq_hz, timer_clk_hz);
    const uint8_t lmask  = qcom_cam_csiphy_cphy_lane_mask(lane_cnt, lane_pos);

    ops->wr32(ops->ctx, region, 0x1014U, 0x00U);
    ops->wr32(ops->ctx, region, 0x1000U, 0x01U);
    if (ops->udelay) ops->udelay(ops->ctx, 1U);

    /* csiphy_common_reg_2_1_3 */
    ops->wr32(ops->ctx, region, 0x1014U, lmask);
    ops->wr32(ops->ctx, region, 0x1084U, 0x00U);
    ops->wr32(ops->ctx, region, 0x1018U, 0x01U);
    ops->wr32(ops->ctx, region, 0x101CU, 0x7AU);

    /* cam_csiphy_cphy_data_rate_config: iterate lane_assign nibbles in order */
    for (uint8_t l = 0; l < lane_cnt && l < 3U; l++) {
        const uint8_t lane = lane_pos ? (lane_pos[l] & 3U) : l;
        if (lane >= 3U) continue;
        const QcomCamCsiphyReg *rate = (lane == 0U) ? kCsiphyM16tRate3420Lane0
                                      : (lane == 1U) ? kCsiphyM16tRate3420Lane1
                                                     : kCsiphyM16tRate3420Lane2;
        for (uint32_t i = 0; i < kCsiphyM16tRate3420Count[lane]; i++) {
            const QcomCamCsiphyReg *r = &rate[i];
            ops->wr32(ops->ctx, region, r->addr, r->val);
            if (r->delay_us && ops->udelay) ops->udelay(ops->ctx, r->delay_us);
        }
    }

    /* csiphy_3ph_v2_1_3_reg: per-trio C-PHY base configuration */
    for (uint32_t i = 0; i < 84U; i++) {
        const QcomCamCsiphyReg *r = &kCsiphyV213CphyRegs[i];
        uint32_t val = r->val;
        if (r->type == CSIPHY_PARAM_SETTLE_CNT_LOWER) {
            val = (uint32_t)settle;
        } else if (r->type == CSIPHY_PARAM_SETTLE_CNT_HIGHER) {
            val = ((uint32_t)settle >> 8) & 0xFFU;
        }
        ops->wr32(ops->ctx, region, r->addr, val);
        if (r->delay_us && ops->udelay) ops->udelay(ops->ctx, r->delay_us);
    }

    /* csiphy_irq_reg_2_1_3 */
    ops->wr32(ops->ctx, region, 0x102CU, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1030U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1034U, 0xFBU);
    ops->wr32(ops->ctx, region, 0x1038U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x103CU, 0x7FU);
    ops->wr32(ops->ctx, region, 0x1040U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1044U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1048U, 0xEFU);
    ops->wr32(ops->ctx, region, 0x104CU, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1050U, 0xFFU);
    ops->wr32(ops->ctx, region, 0x1054U, 0xFFU);
    if (ops->udelay) ops->udelay(ops->ctx, 100U);

    ops->wr32(ops->ctx, region, 0x1000U, 0x0EU);
    if (ops->udelay) ops->udelay(ops->ctx, 3048U);
}

void qcom_cam_csiphy_enable_type(const QcomCamOps *ops, uint32_t region,
                                 uint8_t lane_cnt, const uint8_t *lane_pos,
                                 uint64_t link_freq_hz, uint64_t timer_clk_hz,
                                 uint8_t is_cphy)
{
    if (is_cphy) {
        qcom_cam_csiphy_enable_cphy(ops, region, lane_cnt, lane_pos,
                                    link_freq_hz, timer_clk_hz);
    } else {
        qcom_cam_csiphy_enable(ops, region, lane_cnt, lane_pos,
                               link_freq_hz, timer_clk_hz);
    }
}

void qcom_cam_csiphy_disable(const QcomCamOps *ops, uint32_t region)
{
    if (!ops) return;
    ops->wr32(ops->ctx, region, CSIPHY_SM8550_CMN_CTRL(5U), 0U);
    ops->wr32(ops->ctx, region, CSIPHY_SM8550_CMN_CTRL(6U), 0U);
}

/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamCsid.c - SM8550 Titan 780 CSID_LITE (Gen3) CSI-2 decoder.
 *
 * Aligns 1:1 with Linux drivers/media/platform/qcom/camss/camss-csid-gen3.c.
 */
#include "QcomCamCsid.h"

int qcom_cam_csid_reset(const QcomCamOps *ops, uint32_t region, uint8_t rdi,
                        volatile int32_t *external_rst_done, uint32_t *out_version)
{
    if (!ops) return -1;
    if (out_version) *out_version = ops->rd32(ops->ctx, region, CSID780_HW_VERSION);

    const uint32_t bd_bit = CSID780_LITE_BUF_DONE_RDI(rdi);
    const uint32_t top_mask = CSID780_TOP_IRQ_RESET_DONE | CSID780_TOP_IRQ_BUF_DONE;
    ops->wr32(ops->ctx, region, CSID780_TOP_IRQ_CLEAR, top_mask);
    ops->wr32(ops->ctx, region, CSID780_RX_IRQ_CLEAR, 0xFFFFFFFFU);
    ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_CLEAR(rdi), 0x7FFFFFFFU);
    ops->wr32(ops->ctx, region, CSID780_IRQ_CMD, CSID780_IRQ_CMD_CLEAR);
    ops->wr32(ops->ctx, region, CSID780_TOP_IRQ_MASK, top_mask);
    ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_CLEAR, bd_bit);
    ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_MASK, bd_bit);
    ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_MASK(rdi), CSID780_RDI_IRQ_RUP_DONE);

    /* lite680 clear regs: RST_CFG complete CSID + immediate; RST_CMD is either
     * HW_RST(1) or IRQ_RST(4), never the OR of both. */
    ops->wr32(ops->ctx, region, CSID780_RST_CFG, CSID780_RST_LOCATION | CSID780_RST_MODE);
    ops->wr32(ops->ctx, region, CSID780_RST_CMD, CSID780_SELECT_HW_RST);

    int ok = 0;
    for (uint32_t t = 0; t < 200U; t++) {
        if (external_rst_done && __atomic_load_n(external_rst_done, __ATOMIC_ACQUIRE)) {
            ok = 1;
            break;
        }
        if (ops->rd32(ops->ctx, region, CSID780_TOP_IRQ_STATUS) & CSID780_TOP_IRQ_RESET_DONE) {
            ops->wr32(ops->ctx, region, CSID780_TOP_IRQ_CLEAR, CSID780_TOP_IRQ_RESET_DONE);
            ops->wr32(ops->ctx, region, CSID780_IRQ_CMD, CSID780_IRQ_CMD_CLEAR);
            ok = 1;
            break;
        }
        if (ops->udelay) ops->udelay(ops->ctx, 50U);
    }

    /* Re-arm masks after reset */
    ops->wr32(ops->ctx, region, CSID780_TOP_IRQ_MASK, top_mask);
    ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_CLEAR, bd_bit);
    ops->wr32(ops->ctx, region, CSID780_IRQ_CMD, CSID780_IRQ_CMD_CLEAR);
    ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_MASK, bd_bit);
    return ok ? 0 : -1;
}

void qcom_cam_csid_configure_stream(const QcomCamOps *ops, uint32_t region,
                                    const QcomCamCsidConfig *cfg, int enable)
{
    if (!ops || !cfg) return;
    const uint8_t rdi   = cfg->rdi;
    const uint8_t dt_id = (uint8_t)(rdi & 0x03U);
    const uint8_t lanes = (cfg->lane_cnt > 0U && cfg->lane_cnt <= 4U) ? cfg->lane_cnt : 4U;

    /* 1. Configure RDI stream (vendor cam_ife_csid_hw_ver2.c for lite680):
     * lite680 RDI has no unpack-MSB; CSID passes packed MIPI RAW10 to VFE
     * (decode_fmt=2, packing_fmt=1), timestamps in cfg1 bit4. */
    uint32_t rdi_cfg0 = (2U << 12) | /* decode_fmt = CAM_IFE_CSID_PLAIN_FMT? RAW10 decode */
                        ((uint32_t)cfg->data_type << 16) |
                        ((uint32_t)(cfg->vc & 0x1FU) << 22) |
                        ((uint32_t)dt_id << 27);
    const uint32_t rdi_cfg1 = (1U << 15) | /* packing_fmt = 1 (MIPI packed) */
                              (1U << 4);  /* timestamp_en */
    ops->wr32(ops->ctx, region, CSID780_RDI_CFG0(rdi), rdi_cfg0);
    ops->wr32(ops->ctx, region, CSID780_RDI_CFG1(rdi), rdi_cfg1);
    ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_CLEAR(rdi), 0x7FFFFFFFU);
    ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_SUB_PER(rdi), 0U);
    ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_SUB_PAT(rdi), 1U);
    ops->wr32(ops->ctx, region, CSID780_RDI_CTRL(rdi), 0U);

    /* 2. Configure CSI2 RX */
    if (cfg->lane_type == CSID780_LANE_TYPE_CPHY && cfg->lane_cnt > 3U) {
        return; /* C-PHY supports at most 3 trios on CSIPHY v2.1.3 */
    }
    const uint32_t rx_cfg0 = (uint32_t)(lanes - 1U) |
                             ((uint32_t)cfg->lane_assign << 4) |
                             ((uint32_t)(cfg->csiphy_id + CSID780_PHY_SEL_BASE_IDX) << 20) |
                             ((uint32_t)(cfg->lane_type & 1U) << CSID780_RX_CFG0_LANE_TYPE_SHIFT);
    ops->wr32(ops->ctx, region, CSID780_RX_CFG0, rx_cfg0);
    uint32_t rx_cfg1 = CSID780_RX_CFG1_ECC_EN | CSID780_RX_CFG1_MISR_EN;
    if (cfg->vc > 3U) rx_cfg1 |= CSID780_RX_CFG1_VC_MODE;
    ops->wr32(ops->ctx, region, CSID780_RX_CFG1, rx_cfg1);
    uint32_t capture_ctrl = CSID780_CAP_LONG_PKT_EN |
                            ((uint32_t)(cfg->data_type & 0x3FU) << CSID780_CAP_LONG_PKT_DT_SHIFT) |
                            ((uint32_t)(cfg->vc & 0xFU) << CSID780_CAP_LONG_PKT_VC_SHIFT);
    if (cfg->lane_type == CSID780_LANE_TYPE_CPHY) {
        capture_ctrl |= CSID780_CAP_CPHY_PKT_EN |
                        ((uint32_t)(cfg->data_type & 0x3FU) << CSID780_CAP_CPHY_PKT_DT_SHIFT) |
                        ((uint32_t)(cfg->vc & 0x3U) << CSID780_CAP_CPHY_PKT_VC_SHIFT);
    }
    ops->wr32(ops->ctx, region, CSID780_RX_CAPTURE_CTRL, capture_ctrl);
    ops->wr32(ops->ctx, region, CSID780_RX_IRQ_CLEAR, 0xFFFFFFFFU);
    ops->wr32(ops->ctx, region, CSID780_RX_IRQ_MASK,
              0x019FA800U | 0x00001000U | 0x00200000U);

    /* 3. Enable RDI path and start */
    if (enable) {
        rdi_cfg0 |= CSID780_RDI_CFG0_EN;
        ops->wr32(ops->ctx, region, CSID780_RDI_CFG0(rdi), rdi_cfg0);
        ops->wr32(ops->ctx, region, CSID780_ERR_RECOVERY_CFG0, CSID780_ERR_RECOVERY_CFG0_VAL);
    }
    ops->wr32(ops->ctx, region, CSID780_RDI_CTRL(rdi), enable ? CSID780_RDI_CTRL_START : 0U);
}

void qcom_cam_csid_stop(const QcomCamOps *ops, uint32_t region, uint8_t rdi)
{
    if (!ops) return;
    ops->wr32(ops->ctx, region, CSID780_RDI_CTRL(rdi), 0U);
    ops->wr32(ops->ctx, region, CSID780_RDI_CFG0(rdi), 0U);
    ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_MASK, 0U);
}

void qcom_cam_csid_rup_aup(const QcomCamOps *ops, uint32_t region, uint8_t rdi)
{
    if (!ops) return;
    ops->wr32(ops->ctx, region, CSID780_RUP_AUP_CMD, CSID780_RUP_AUP_RDI(rdi));
}

int qcom_cam_csid_handle_irq(const QcomCamOps *ops, uint32_t region, uint8_t rdi,
                             QcomCamCsidIrqEvent *ev)
{
    if (!ops || !ev) return 0;
    for (size_t i = 0; i < sizeof(*ev); i++) ((uint8_t *)ev)[i] = 0;

    ev->top_status = ops->rd32(ops->ctx, region, CSID780_TOP_IRQ_STATUS);
    if (ev->top_status) ops->wr32(ops->ctx, region, CSID780_TOP_IRQ_CLEAR, ev->top_status);

    ev->rx_status = ops->rd32(ops->ctx, region, CSID780_RX_IRQ_STATUS);
    if (ev->rx_status) ops->wr32(ops->ctx, region, CSID780_RX_IRQ_CLEAR, ev->rx_status);

    ev->buf_done_status = ops->rd32(ops->ctx, region, CSID780_BUF_DONE_IRQ_STATUS);
    if (ev->buf_done_status) ops->wr32(ops->ctx, region, CSID780_BUF_DONE_IRQ_CLEAR, ev->buf_done_status);

    ev->rdi_status = ops->rd32(ops->ctx, region, CSID780_RDI_IRQ_STATUS(rdi));
    if (ev->rdi_status) ops->wr32(ops->ctx, region, CSID780_RDI_IRQ_CLEAR(rdi), ev->rdi_status);

    if ((ev->top_status | ev->rx_status | ev->buf_done_status | ev->rdi_status) == 0U) {
        return 0;
    }

    ops->wr32(ops->ctx, region, CSID780_IRQ_CMD, CSID780_IRQ_CMD_CLEAR);
    ev->handled    = 1;
    ev->reset_done = (ev->top_status & CSID780_TOP_IRQ_RESET_DONE) ? 1 : 0;
    ev->rup_done   = (ev->rdi_status & CSID780_RDI_IRQ_RUP_DONE) ? 1 : 0;
    ev->buf_done   = (ev->buf_done_status & CSID780_LITE_BUF_DONE_RDI(rdi)) ? 1 : 0;
    return 1;
}

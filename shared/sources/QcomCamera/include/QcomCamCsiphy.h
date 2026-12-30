/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamCsiphy.h - Qualcomm CSIPHY v2.1.3-m16t (marble) receiver driver.
 *
 * D-PHY/C-PHY tables aligned with Xiaomi marble m16t camera-kernel tables.
 */
#ifndef QCOM_CAM_CSIPHY_H
#define QCOM_CAM_CSIPHY_H

#include "QcomCamHw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CSIPHY_SM8550_CMN_OFF         0x1000U
#define CSIPHY_SM8550_CMN_CTRL(n)     (CSIPHY_SM8550_CMN_OFF + 4U * (n))
#define CSIPHY_SM8550_DEFAULT_TIMER   400000000ULL /* 400 MHz CSIxPHYTIMER */
#define CSIPHY_SM8550_DEFAULT_SETTLE  0x1DU        /* 850 MHz link_freq @ 400 MHz timer */

typedef enum QcomCamCsiphyParamType {
    CSIPHY_PARAM_DEFAULT           = 0,
    CSIPHY_PARAM_SETTLE_CNT_LOWER  = 1,
    CSIPHY_PARAM_SETTLE_CNT_HIGHER = 2,
} QcomCamCsiphyParamType;

typedef struct QcomCamCsiphyReg {
    uint16_t addr;
    uint8_t  val;
    uint8_t  delay_us;
    uint8_t  type;
} QcomCamCsiphyReg;

/* Exact Linux csiphy_settle_cnt_calc(link_freq_hz, timer_clk_hz) */
uint8_t qcom_cam_csiphy_settle_cnt(uint64_t link_freq_hz, uint64_t timer_clk_hz);

/* Compute CSIPHY_3PH_CMN_CSI_COMMON_CTRL5 lane + clock enable mask (D-PHY) */
uint8_t qcom_cam_csiphy_lane_mask(uint8_t lane_cnt, const uint8_t *lane_pos);
/* Compute CSIPHY lane enable mask for C-PHY 3-phase (CPHY_LANE_0/1/2 bits) */
uint8_t qcom_cam_csiphy_cphy_lane_mask(uint8_t lane_cnt, const uint8_t *lane_pos);

/* Enable/disable CSIPHY using the SM8550 D-PHY or QCOM v2.1.3 C-PHY path */
void qcom_cam_csiphy_enable(const QcomCamOps *ops, uint32_t region,
                            uint8_t lane_cnt, const uint8_t *lane_pos,
                            uint64_t link_freq_hz, uint64_t timer_clk_hz);
void qcom_cam_csiphy_enable_type(const QcomCamOps *ops, uint32_t region,
                                 uint8_t lane_cnt, const uint8_t *lane_pos,
                                 uint64_t link_freq_hz, uint64_t timer_clk_hz,
                                 uint8_t is_cphy);
void qcom_cam_csiphy_disable(const QcomCamOps *ops, uint32_t region);

/* Expose table for verification tests */
const QcomCamCsiphyReg *qcom_cam_csiphy_sm8550_regs(uint32_t *out_count);

#ifdef __cplusplus
}
#endif

#endif /* QCOM_CAM_CSIPHY_H */

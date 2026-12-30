/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamVfe.h - Qualcomm SM7475 Titan 680 VFE_LITE (bus ver3 / top ver4) WM engine.
 *
 * Register layout follows vendor cam_vfe_lite68x.h + cam_vfe_bus_ver3.c:
 *   top 0x1000/0x2800, bus common/RDI0..3 0x1200/0x1400.., RDI0 WM = 0x1400.
 */
#ifndef QCOM_CAM_VFE_H
#define QCOM_CAM_VFE_H

#include "QcomCamHw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VFE680_LITE_TOP_BASE          0x1000U
#define VFE680_TOP_DEBUG_CFG          0x1074U
#define VFE680_TOP_DEBUG_CFG_EN       0x3U
#define VFE680_LITE_BUS_BASE          0x1200U
#define VFE680_BUS_CGC_OVERRIDE       (VFE680_LITE_BUS_BASE + 0x008U)
#define VFE680_WM_CGC_OVERRIDE_ALL    0x07FFFFFFU
#define VFE680_BUS_TEST_BUS_CTRL      (VFE680_LITE_BUS_BASE + 0x0DCU)
#define VFE680_BUS_IRQ_CLEAR0         (VFE680_LITE_BUS_BASE + 0x020U)
#define VFE680_BUS_IRQ_CLEAR1         (VFE680_LITE_BUS_BASE + 0x024U)
#define VFE680_BUS_IRQ_CMD            (VFE680_LITE_BUS_BASE + 0x030U)
#define VFE680_BUS_IRQ_CMD_CLEAR      0x1U

#define VFE680_WM_BASE(n)             (0x1400U + 0x100U * (n))
#define VFE680_BUS_WM_CFG(n)          (VFE680_WM_BASE(n) + 0x00U)
#define VFE680_WM_CFG_EN              (1U << 0)   /* line-based mode (wm_mode bits 16:17 = 0) */
#define VFE680_BUS_WM_IMAGE_ADDR(n)   (VFE680_WM_BASE(n) + 0x04U)
#define VFE680_BUS_WM_FRAME_INCR(n)   (VFE680_WM_BASE(n) + 0x08U)
#define VFE680_BUS_WM_IMAGE_CFG_0(n)  (VFE680_WM_BASE(n) + 0x0CU)
#define VFE680_BUS_WM_IMAGE_CFG_1(n)  (VFE680_WM_BASE(n) + 0x10U)
#define VFE680_BUS_WM_IMAGE_CFG_2(n)  (VFE680_WM_BASE(n) + 0x14U)
#define VFE680_BUS_WM_PACKER_CFG(n)   (VFE680_WM_BASE(n) + 0x18U)
#define VFE680_BUS_WM_IRQ_SUB_PER(n)  (VFE680_WM_BASE(n) + 0x30U)
#define VFE680_BUS_WM_IRQ_SUB_PAT(n)  (VFE680_WM_BASE(n) + 0x34U)
#define VFE680_BUS_WM_FRAMEDROP_PER(n) (VFE680_WM_BASE(n) + 0x38U)
#define VFE680_BUS_WM_FRAMEDROP_PAT(n) (VFE680_WM_BASE(n) + 0x3CU)
#define VFE680_BUS_WM_MMU_PREF_CFG(n) (VFE680_WM_BASE(n) + 0x60U)
#define VFE680_BUS_WM_MMU_PREF_MAX(n) (VFE680_WM_BASE(n) + 0x64U)
#define VFE680_BUS_WM_DEBUG_STATUS_CFG(n) (VFE680_WM_BASE(n) + 0x80U)

#define VFE680_MAX_PA                 0x0000000100000000ULL /* 32-bit full IOVA (non-expanded lite68x) */

/* Return 0 on success, negative on invalid alignment/address (>32-bit or not 256B-aligned) */
int  qcom_cam_vfe_wm_start(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm,
                           uint64_t initial_pa, uint32_t stride, uint32_t width, uint32_t height);
int  qcom_cam_vfe_wm_update(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm, uint64_t pa);
void qcom_cam_vfe_wm_stop(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm);

/* Ensure APPS SMMU (0x15000000) maps CAMSS SIDs 0x800 and 0x820 as unmasked
 * identity pass-through entries sharing the top reserved bypass context bank.
 * Returns 0 on success (with *out_cb set to context bank index or sentinel >= 0xFFFFFFFD),
 * < 0 on invalid geometry, address-width violation, readback mismatch, or conflict. */
#define QCOM_CAM_SMMU_GLOBAL_BYPASS   0xFFFFFFFEU
#define QCOM_CAM_SMMU_ALREADY_MAPPED  0xFFFFFFFDU
int  qcom_cam_smmu_ensure_bypass_range(const QcomCamOps *ops, uint64_t dma_pa,
                                       uint64_t dma_bytes, uint32_t *out_cb);
int  qcom_cam_smmu_ensure_bypass(const QcomCamOps *ops, uint32_t *out_cb);

#ifdef __cplusplus
}
#endif

#endif /* QCOM_CAM_VFE_H */

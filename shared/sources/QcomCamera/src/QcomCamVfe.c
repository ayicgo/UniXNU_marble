/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamVfe.c - SM7475 Titan 680 VFE_LITE (bus ver3 / top ver4) WM DMA & APPS SMMU bypass.
 *
 * Register map from MiCode vendor_qcom_opensource_camera-kernel uke-v-oss:
 *   cam_vfe_lite68x.h / cam_vfe_bus_ver3.c / cam_vfe_top_ver4.c.
 * CSID lite680 RDI path is configured without csid_out_unpack_msb, i.e. it emits
 * packed MIPI RAW10 (stride bytes/line) and VFE writes PLAIN_128 line-based.
 */
#include "QcomCamVfe.h"

int qcom_cam_vfe_wm_start(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm,
                          uint64_t initial_pa, uint32_t stride, uint32_t width, uint32_t height)
{
    if (!ops || stride == 0U || width == 0U || height == 0U) return -1;
    const uint32_t aligned_stride = (stride + 15U) & ~15U;
    const uint64_t frame_bytes    = (uint64_t)aligned_stride * (uint64_t)height;
    if (initial_pa == 0ULL || (initial_pa & 0xFFULL) != 0ULL ||
        initial_pa + frame_bytes > VFE680_MAX_PA) {
        return -2;
    }
    /* Line-based RDI RAW10 (no WM pack): width field is 16-byte units per line. */
    const uint32_t width_units = ((width * 5U / 4U) + 15U) / 16U;
    const uint32_t image_cfg0  = (height << 16) | (width_units & 0xFFFFU);

    /* VFE top ver4: route RDI0..3 mux to the bus; clear stale bus IRQ state. */
    ops->wr32(ops->ctx, vfe_region, VFE680_TOP_DEBUG_CFG, VFE680_TOP_DEBUG_CFG_EN);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_CGC_OVERRIDE, VFE680_WM_CGC_OVERRIDE_ALL);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_TEST_BUS_CTRL, 0U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_IRQ_CLEAR0, 0xFFFFFFFFU);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_IRQ_CLEAR1, 0xFFFFFFFFU);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_IRQ_CMD, VFE680_BUS_IRQ_CMD_CLEAR);

    /* Program the WM while disabled, then enable line-based streaming. */
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_CFG(wm), 0U);
    /* lite68x (Titan 680) non-expanded mode: image_addr/frame_incr hold the
     * full 32-bit SMMU IOVA (no >>8, no addr_cfg register). */
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IMAGE_ADDR(wm), (uint32_t)initial_pa);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_FRAME_INCR(wm), (uint32_t)frame_bytes);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IMAGE_CFG_0(wm), image_cfg0);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IMAGE_CFG_1(wm), 0U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IMAGE_CFG_2(wm), aligned_stride);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_PACKER_CFG(wm), 0U); /* PLAIN_128, no WM pack */
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_FRAMEDROP_PER(wm), 0U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_FRAMEDROP_PAT(wm), 1U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IRQ_SUB_PER(wm), 0U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IRQ_SUB_PAT(wm), 1U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_MMU_PREF_CFG(wm), 1U);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_MMU_PREF_MAX(wm), 0xFFFFFFFFU);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_DEBUG_STATUS_CFG(wm), 11U << 8);
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_CFG(wm), VFE680_WM_CFG_EN);
    return 0;
}

int qcom_cam_vfe_wm_update(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm, uint64_t pa)
{
    if (!ops || pa == 0ULL || (pa & 0xFFULL) != 0ULL || pa >= VFE680_MAX_PA) return -1;
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_IMAGE_ADDR(wm), (uint32_t)pa);
    return 0;
}

void qcom_cam_vfe_wm_stop(const QcomCamOps *ops, uint32_t vfe_region, uint8_t wm)
{
    if (!ops) return;
    ops->wr32(ops->ctx, vfe_region, VFE680_BUS_WM_CFG(wm), 0U);
}

static uint32_t smmu_addr_bits(uint32_t code)
{
    switch (code) {
    case 0U: return 32U;
    case 1U: return 36U;
    case 2U: return 40U;
    case 3U: return 42U;
    case 4U: return 44U;
    case 5U: return 48U;
    default: return 0U;
    }
}

int qcom_cam_smmu_ensure_bypass_range(const QcomCamOps *ops, uint64_t dma_pa,
                                      uint64_t dma_bytes, uint32_t *out_cb)
{
    if (!ops) return -1;
    int locked = 0;
    if (ops->smmu_lock) {
        if (!ops->smmu_lock(ops->ctx)) return -2;
        locked = 1;
    }

    int rc = -3;
    const uint32_t scr0  = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x000U);
    /* ARM SMMUv2 SCR0.CLIENTPD (bit 0): 1 = global bypass, 0 = translation enabled. */
    if ((scr0 & 1U) != 0U) {
        if (out_cb) *out_cb = QCOM_CAM_SMMU_GLOBAL_BYPASS;
        rc = 0;
        goto out;
    }

    const uint32_t sidr0 = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x020U);
    const uint32_t sidr1 = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x024U);
    const uint32_t sidr2 = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x028U);
    if ((sidr0 & (1U << 30)) == 0U || (sidr2 & (1U << 12)) == 0U) goto out;

    if (dma_bytes != 0ULL) {
        for (uint32_t shift = 0U; shift <= 8U; shift += 4U) {
            const uint32_t bits = smmu_addr_bits((sidr2 >> shift) & 0xFU);
            if (bits == 0U) goto out;
            if (bits < 64U) {
                const uint64_t limit = 1ULL << bits;
                if (dma_pa >= limit || dma_bytes > limit - dma_pa) goto out;
            }
        }
    }

    const uint32_t num_page = 1U << (((sidr1 >> 28) & 7U) + 1U);
    const uint32_t num_cb   = sidr1 & 0xFFU;
    uint32_t num_smr        = sidr0 & 0xFFU;
    if ((sidr1 >> 31) != 0U || num_smr == 0U || num_page > 128U ||
        num_cb < 2U || num_cb > 128U || (num_page + num_cb) * 0x1000U > SM8550_CAM_SZ_APPS_SMMU) {
        goto out;
    }
    if (num_smr > 128U) num_smr = 128U;

    const uint32_t pg_size = 0x1000U;
    const uint32_t cb_base = num_page * pg_size;
    /* Shared pass-through context bank is always num_cb - 1 (matches board SMMU contract). */
    const uint32_t cb_idx  = num_cb - 1U;
    const uint32_t cb_off  = cb_base + cb_idx * pg_size;

#ifdef QCOM_CAM_SOC_SM7475
    /* marble_live.dts msm_cam_smmu_ife: 8 IFE/IFE-lite stream IDs (mask 0x460). */
    const uint32_t sids[8] = {
        0x0800U, 0x0820U, 0x0840U, 0x0860U,
        0x0C00U, 0x0C20U, 0x0C40U, 0x0C60U,
    };
    const uint32_t sid_count = 8U;
    uint32_t slots[8]  = {
        0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU,
        0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU,
    };
    int      reused[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
#else
    const uint32_t sids[2] = {
        SM8550_CAM_SMMU_SID,
        SM8550_CAM_SMMU_SID | SM8550_CAM_SMMU_MASK,
    };
    const uint32_t sid_count = (sids[0] == sids[1]) ? 1U : 2U;

    uint32_t slots[2]  = { 0xFFFFFFFFU, 0xFFFFFFFFU };
    int      reused[2] = { 0, 0 };
#endif
    uint32_t sharing   = 0U;

    /* Scan top-down to match board SMR allocation (keeps low firmware/peripheral slots untouched). */
    for (uint32_t n = num_smr; n > 0U; n--) {
        const uint32_t i    = n - 1U;
        const uint32_t smr  = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0800U + 4U * i);
        const uint32_t s2cr = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0C00U + 4U * i);
        if ((smr & 0x80000000U) == 0U) {
            if (smr == 0U && (s2cr == 0x00020000U || s2cr == 0U)) {
                for (uint32_t k = 0U; k < sid_count; k++) {
                    int dup = 0;
                    for (uint32_t prev = 0U; prev < k; prev++) {
                        if (slots[prev] == i) { dup = 1; break; }
                    }
                    if (!reused[k] && slots[k] == 0xFFFFFFFFU && !dup) {
                        slots[k] = i;
                        break;
                    }
                }
            }
            continue;
        }

        const uint32_t id       = smr & 0x7FFFU;
        const uint32_t mask     = (smr >> 16) & 0x7FFFU;
        const uint32_t s2type   = (s2cr >> 16) & 3U;
        const uint32_t cb       = s2cr & 0xFFU;
        const int      our_bank = (s2type == 0U && cb == cb_idx);
        int matched_any = 0;

        for (uint32_t k = 0U; k < sid_count; k++) {
            if (((sids[k] ^ id) & 0x7FFFU & ~mask) != 0U) continue;
            matched_any = 1;
            const uint32_t sctlr = (s2type == 0U && cb < num_cb)
                                       ? ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, cb_base + cb * pg_size)
                                       : 0xFFFFFFFFU;
            if (s2type == 1U || (s2type == 0U && (sctlr & 1U) == 0U)) {
                if (reused[k]) { rc = -4; goto out; } /* duplicate matching entry */
                reused[k] = 1;
                slots[k]  = i;
            } else {
                rc = -4; /* conflicting translating mapping for camera SID */
                goto out;
            }
        }
        if (!matched_any && our_bank) sharing++;
    }

    uint32_t need_write = 0U;
    uint32_t any_reused = 0U;
    for (uint32_t k = 0U; k < sid_count; k++) {
        if (reused[k]) any_reused = 1U;
        else {
            need_write = 1U;
            if (slots[k] == 0xFFFFFFFFU) { rc = -5; goto out; }
        }
    }

    /* Reuse unmapped-only-free check: if both SIDs already exist as bypass, leave hardware untouched. */
    if (!need_write) {
        if (out_cb) *out_cb = QCOM_CAM_SMMU_ALREADY_MAPPED;
        rc = 0;
        goto out;
    }

    const uint32_t sctlr = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, cb_off);
    const uint32_t cbar  = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 4U * cb_idx);
    const uint32_t cba2r = ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 0x800U + 4U * cb_idx);
    const int bank_ready = (sctlr == 0U && cbar == 0x00010000U && (cba2r & ~1U) == 0U && (cba2r & 1U) != 0U);
    if ((sctlr & 1U) != 0U || ((sharing != 0U || any_reused != 0U) && !bank_ready)) {
        rc = -6;
        goto out;
    }

    if (!bank_ready) {
        ops->wr32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, cb_off, 0U);
        ops->wr32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 0x800U + 4U * cb_idx, 1U);
        ops->wr32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 4U * cb_idx, 0x00010000U);
    }
    if (ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, cb_off) != 0U ||
        ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 0x800U + 4U * cb_idx) != 1U ||
        ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, pg_size + 4U * cb_idx) != 0x00010000U) {
        rc = -7;
        goto out;
    }

    /* Program unmasked exact-SID entries (S2CR before SMR, no TLBSYNC). */
    for (uint32_t k = 0U; k < sid_count; k++) {
        if (reused[k]) continue;
        const uint32_t slot    = slots[k];
        const uint32_t smr_val = 0x80000000U | (sids[k] & 0x7FFFU);
        ops->wr32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0C00U + 4U * slot, cb_idx);
        if (ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0C00U + 4U * slot) != cb_idx) {
            rc = -8;
            goto out;
        }
        ops->wr32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0800U + 4U * slot, smr_val);
        if (ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0800U + 4U * slot) != smr_val ||
            ops->rd32(ops->ctx, QCOM_CAM_REG_APPS_SMMU, 0x0C00U + 4U * slot) != cb_idx) {
            rc = -9;
            goto out;
        }
    }

    if (out_cb) *out_cb = cb_idx;
    rc = 0;

out:
    if (locked && ops->smmu_unlock) ops->smmu_unlock(ops->ctx);
    return rc;
}

int qcom_cam_smmu_ensure_bypass(const QcomCamOps *ops, uint32_t *out_cb)
{
    return qcom_cam_smmu_ensure_bypass_range(ops, 0ULL, 0ULL, out_cb);
}

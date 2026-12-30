/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "QcomCamCsiphy.h"

typedef struct {
    uint32_t addr[256];
    uint32_t val[256];
    uint32_t count;
    uint32_t delays;
} FakePhy;

static uint32_t phy_rd(void *ctx, uint32_t region, uint32_t off) { (void)ctx; (void)region; (void)off; return 0U; }
static void phy_wr(void *ctx, uint32_t region, uint32_t off, uint32_t val)
{
    (void)region;
    FakePhy *p = (FakePhy *)ctx;
    assert(p->count < 256U);
    p->addr[p->count] = off;
    p->val[p->count]  = val;
    p->count++;
}
static void phy_ud(void *ctx, uint32_t us) { ((FakePhy *)ctx)->delays += us; }

static uint32_t find_first(const FakePhy *p, uint32_t addr, uint32_t *out_val)
{
    for (uint32_t i = 0; i < p->count; i++) {
        if (p->addr[i] == addr) {
            if (out_val) *out_val = p->val[i];
            return i;
        }
    }
    return 0xFFFFFFFFU;
}

static uint32_t find_last(const FakePhy *p, uint32_t addr, uint32_t *out_val)
{
    for (uint32_t i = p->count; i > 0; i--) {
        if (p->addr[i - 1] == addr) {
            if (out_val) *out_val = p->val[i - 1];
            return i - 1U;
        }
    }
    return 0xFFFFFFFFU;
}

int main(void)
{
    /* 1. Verify exact Linux settle_cnt formula */
    assert(qcom_cam_csiphy_settle_cnt(850000000ULL, 400000000ULL) == CSIPHY_SM8550_DEFAULT_SETTLE);
    assert(qcom_cam_csiphy_settle_cnt(0ULL, 400000000ULL) == 0U);
    assert(qcom_cam_csiphy_settle_cnt(850000000ULL, 0ULL) == 0U);

    /* 2. Verify lane mask calculation for D-PHY and C-PHY */
    const uint8_t four_lanes[4] = { 0, 1, 2, 3 };
    const uint8_t one_lane[1]   = { 0 };
    const uint8_t three_trios[3] = { 0, 1, 2 };
    const uint8_t two_trios[2]   = { 0, 1 };
    assert(qcom_cam_csiphy_lane_mask(4U, four_lanes) == 0xD5U);
    assert(qcom_cam_csiphy_lane_mask(1U, one_lane) == 0x81U);
    assert(qcom_cam_csiphy_cphy_lane_mask(3U, three_trios) == 0x2AU);
    assert(qcom_cam_csiphy_cphy_lane_mask(2U, two_trios) == 0x0AU);

    /* 3. D-PHY m16t per-lane table (87 written entries) with dynamic settle */
    uint32_t nregs = 0U;
    const QcomCamCsiphyReg *tbl = qcom_cam_csiphy_sm8550_regs(&nregs);
    assert(tbl && nregs == 87U);

    FakePhy fp;
    memset(&fp, 0, sizeof(fp));
    const QcomCamOps ops = { &fp, phy_rd, phy_wr, phy_ud, NULL, NULL, NULL, NULL, NULL };
    qcom_cam_csiphy_enable(&ops, QCOM_CAM_REG_CSIPHY3, 4U, four_lanes, 850000000ULL, 400000000ULL);
    /* 2 reset-enter + 4 common + 87 table + 11 IRQ + 1 reset exit = 105 writes */
    assert(fp.count == 105U);
    uint32_t v = 0U;
    assert(fp.addr[0] == 0x1014U && fp.val[0] == 0x00U);
    assert(fp.addr[1] == 0x1000U && fp.val[1] == 0x01U);
    assert(fp.addr[2] == 0x1014U && fp.val[2] == 0xD5U);
    assert(fp.addr[3] == 0x1084U && fp.val[3] == 0x00U);
    assert(fp.addr[4] == 0x1018U && fp.val[4] == 0x01U);
    assert(fp.addr[5] == 0x101CU && fp.val[5] == 0x7AU);
    assert(find_first(&fp, 0x0000U, &v) == 12U && v == 0x92U); /* m16t row0 */
    assert(find_first(&fp, 0x0004U, &v) == 19U && v == 0x0DU);
    assert(find_first(&fp, 0x0E00U, &v) == 30U && v == 0x80U); /* clock lane row */
    assert(find_last(&fp, 0x1000U, &v) == fp.count - 1U && v == 0x02U);
    /* 5 lane settle entries of 1us + reset 1us + IRQ 100us */
    assert(fp.delays == 106U);
    uint32_t settle_hits = 0U;
    for (uint32_t i = 0; i < 87U; i++) {
        if (tbl[i].type == CSIPHY_PARAM_SETTLE_CNT_LOWER) {
            assert(fp.val[6U + i] == 0x1DU);
            settle_hits++;
        }
    }
    assert(settle_hits == 5U);

    qcom_cam_csiphy_disable(&ops, QCOM_CAM_REG_CSIPHY3);
    assert(fp.val[fp.count - 2U] == 0U && fp.val[fp.count - 1U] == 0U);

    /* 4. C-PHY 3PH path (m16t 3.42G per-lane rate + 84-entry base) */
    memset(&fp, 0, sizeof(fp));
    qcom_cam_csiphy_enable_type(&ops, QCOM_CAM_REG_CSIPHY2, 3U, three_trios,
                                3072000000ULL, 400000000ULL, 1U);
    /* 2 reset + 4 common/lane + 25 per-lane rate + 84 base + 11 IRQ + 1 exit = 127 */
    assert(fp.count == 127U);
    assert(fp.addr[0] == 0x1014U && fp.val[0] == 0x00U);
    assert(fp.addr[1] == 0x1000U && fp.val[1] == 0x01U);
    assert(fp.addr[2] == 0x1014U && fp.val[2] == 0x2AU);
    assert(fp.addr[3] == 0x1084U && fp.val[3] == 0x00U);
    assert(fp.addr[4] == 0x1018U && fp.val[4] == 0x01U);
    assert(fp.addr[5] == 0x101CU && fp.val[5] == 0x7AU);
    /* lane0 3.42G table, lane1 tuned 0x0674=0x07, lane2 final 0x108C=0 */
    assert(fp.addr[6] == 0x0270U && fp.val[6] == 0x00U);
    assert(fp.addr[8] == 0x0278U && fp.val[8] == 0x45U);
    assert(fp.addr[15] == 0x0674U && fp.val[15] == 0x07U);
    assert(fp.addr[24] == 0x0A78U && fp.val[24] == 0x45U);
    assert(fp.addr[30] == 0x108CU && fp.val[30] == 0x00U);
    assert(find_first(&fp, 0x0268U, &v) == 31U && v == 0xF1U); /* csiphy_3ph base */
    assert(find_first(&fp, 0x020CU, &v) == 39U && v == 0x1CU); /* settle low = 28 ticks */
    assert(find_first(&fp, 0x0208U, &v) == 40U && v == 0x00U); /* settle high */
    assert(find_last(&fp, 0x1000U, &v) == fp.count - 1U && v == 0x0EU);
    assert(fp.delays == 3855U); /* 1 + 706 base table + 100 IRQ + 3048 reset exit */
    qcom_cam_csiphy_disable(&ops, QCOM_CAM_REG_CSIPHY2);

    printf("PASS cam_csiphy_host\n");
    return 0;
}
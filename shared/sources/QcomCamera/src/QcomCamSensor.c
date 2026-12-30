/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCamSensor.c - Sensor descriptors, probe, table programming, stream and exposure/gain control.
 *
 * SM7475 marble descriptors:
 *   - Rear wide : OmniVision OV64B40 (CCI0 M1 @0x10, CSIPHY2 3-lane -> CSID_LITE0 -> VFE_LITE0)
 *   - Front     : Samsung S5K3P9 (CCI0 M0 @0x10, CSIPHY3 4-lane -> CSID_LITE1 -> VFE_LITE1)
 * Generic sheng descriptors (S5KJN1 / OV32D40 / OV02B1B) remain for non-SM7475 builds.
 */
#include "QcomCamSensor.h"
#include "QcomCamSensorTables.h"
#ifdef QCOM_CAM_SOC_SM7475
#include "QcomCamSensorOv64b40Tables.h"
#endif

static const QcomCamSensorDesc kShengSensors[QCOM_CAM_SENSOR_COUNT] = {
    {
        .id                = QCOM_CAM_REAR_MAIN,
#ifdef QCOM_CAM_SOC_SM7475
        .name              = "OmniVision OV64B40 (Rear 64MP)",
        .facing            = 1,
        .cci_idx           = 0,
        .cci_region        = QCOM_CAM_REG_CCI0,
        .cci_master        = 1,             /* marble DTS cam_cci0 master 1 (pins112/113) */
        .i2c_addr7         = 0x10U,         /* verified on marble: M1 0x10 returns 0x566442 */
        .csiphy_id         = 2,
        .csiphy_region     = QCOM_CAM_REG_CSIPHY2,
#else
        .name              = "Samsung S5KJN1 (Rear 50MP)",
        .facing            = 1,
        .cci_idx           = 0,
        .cci_region        = QCOM_CAM_REG_CCI0,
        .cci_master        = 1,
        .i2c_addr7         = 0x10U,
        .csiphy_id         = 3,
        .csiphy_region     = QCOM_CAM_REG_CSIPHY3,
#endif
        .csid_region       = QCOM_CAM_REG_CSID_LITE0,
        .vfe_region        = QCOM_CAM_REG_VFE_LITE0,
#ifdef QCOM_CAM_SOC_SM7475
        /* Official marble OV64B40 blob laneAssign=0x0210 maps 3 C-PHY trios
         * (0,1,2), not 3-lane D-PHY: CSID lane_type=CPHY, CSIPHY 3-phase path. */
        .csi_lanes         = 3,
        .lane_pos          = { 0, 1, 2, 0 },
        .lane_assign       = 0x0210U,
        .phy_type          = 1U, /* C-PHY */
#else
        .csi_lanes         = 4,
        .lane_pos          = { 0, 1, 2, 3 },
        .lane_assign       = 0x3210U,
#endif
        .reset_gpio        = CAM_GPIO_RST_REAR,
        .mclk_hz           = 19200000U, /* marble_live.dts clock-rates=<0x124f800> */
        .link_freq_hz      = 3072000000ULL, /* C-PHY 3-trio 3.072 Gbps/trio (9.216 Gbps total, mode5) */
#ifdef QCOM_CAM_SOC_SM7475
        .raw_width         = OV64B40_RAW_WIDTH,
        .raw_height        = OV64B40_RAW_HEIGHT,
        .raw_stride        = OV64B40_RAW_STRIDE,
        .raw_bytes         = OV64B40_RAW_BYTES,
        .bayer_fmt         = QCOM_CAM_BAYER_BGGR,
#else
        .raw_width         = S5KJN1_RAW_WIDTH,
        .raw_height        = S5KJN1_RAW_HEIGHT,
        .raw_stride        = S5KJN1_RAW_STRIDE,
        .raw_bytes         = S5KJN1_RAW_BYTES,
        .bayer_fmt         = QCOM_CAM_BAYER_GRBG,
#endif
#ifdef QCOM_CAM_SOC_SM7475
        .chip_id_reg       = 0x300AU,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 3U,
        .expected_chip_id  = 0x566442U,
#else
        .chip_id_reg       = 0x0000U,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 2U,
        .expected_chip_id  = 0x38E1U,
#endif
        .csid_spi          = SM8550_CAM_SPI_CSID_LITE0,
        .vfe_spi           = SM8550_CAM_SPI_VFE_LITE0,
#ifdef QCOM_CAM_SOC_SM7475
        .csiphy_spi        = SM8550_CAM_SPI_CSIPHY2,
#else
        .csiphy_spi        = SM8550_CAM_SPI_CSIPHY3,
#endif
    },
    {
        .id                = QCOM_CAM_FRONT,
#ifdef QCOM_CAM_SOC_SM7475
        .name              = "Samsung S5K3P9 (Front 16MP)",
        .facing            = 0,
        .cci_idx           = 0,             /* marble DTS: front on cam_cci0 master 0 */
        .cci_region        = QCOM_CAM_REG_CCI0,
        .cci_master        = 0,
        .i2c_addr7         = 0x10U,
        .csiphy_id         = 3,
        .csiphy_region     = QCOM_CAM_REG_CSIPHY3,
#else
        .name              = "OmniVision OV32D40 (Front 32MP)",
        .facing            = 0,
        .cci_idx           = 1,
        .cci_region        = QCOM_CAM_REG_CCI1,
        .cci_master        = 1,
        .i2c_addr7         = 0x10U,
        .csiphy_id         = 4,
        .csiphy_region     = QCOM_CAM_REG_CSIPHY4,
#endif
        .csid_region       = QCOM_CAM_REG_CSID_LITE1,
        .vfe_region        = QCOM_CAM_REG_VFE_LITE1,
        .csi_lanes         = 4,
        .lane_pos          = { 0, 1, 2, 3 },
        .lane_assign       = 0x3210U,
        .reset_gpio        = CAM_GPIO_RST_FRONT,
        .mclk_hz           = 24000000U,
        .link_freq_hz      = 842400000ULL,
#ifdef QCOM_CAM_SOC_SM7475
        .raw_width         = S5K3P9_RAW_WIDTH,
        .raw_height        = S5K3P9_RAW_HEIGHT,
        .raw_stride        = S5K3P9_RAW_STRIDE,
        .raw_bytes         = S5K3P9_RAW_BYTES,
#else
        .raw_width         = OV32D40_RAW_WIDTH,
        .raw_height        = OV32D40_RAW_HEIGHT,
        .raw_stride        = OV32D40_RAW_STRIDE,
        .raw_bytes         = OV32D40_RAW_BYTES,
#endif
#ifdef QCOM_CAM_SOC_SM7475
        /* S5K3P9 stream-on sets 0x0101=0x00 -> native GRBG (red at x=1,y=0), same as
         * xigua front profile (sheng SM8550 24A446). */
        .bayer_fmt         = QCOM_CAM_BAYER_GRBG,
#else
        .bayer_fmt         = QCOM_CAM_BAYER_BGGR,
#endif
#ifdef QCOM_CAM_SOC_SM7475
        .chip_id_reg       = 0x0000U,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 2U,
        .expected_chip_id  = 0x3109U,
#else
        .chip_id_reg       = 0x300AU,
        .chip_id_reg_bytes = 2U,
        .chip_id_val_bytes = 3U,
        .expected_chip_id  = 0x563244U,
#endif
        .csid_spi          = SM8550_CAM_SPI_CSID_LITE1,
        .vfe_spi           = SM8550_CAM_SPI_VFE_LITE1,
#ifdef QCOM_CAM_SOC_SM7475
        .csiphy_spi        = SM8550_CAM_SPI_CSIPHY3,
#else
        .csiphy_spi        = SM8550_CAM_SPI_CSIPHY4,
#endif
    },
    {
        .id                = QCOM_CAM_REAR_DEPTH,
        .name              = "OmniVision OV02B1B (Rear 2MP Depth)",
        .facing            = 1,
        .cci_idx           = 1,
        .cci_region        = QCOM_CAM_REG_CCI1,
        .cci_master        = 0,
        .i2c_addr7         = 0x3CU,
        .csiphy_id         = 1,
        .csiphy_region     = QCOM_CAM_REG_CSIPHY3, /* unused until depth CSI path attached */
        .csid_region       = QCOM_CAM_REG_CSID_LITE0,
        .vfe_region        = QCOM_CAM_REG_VFE_LITE0,
        .csi_lanes         = 1,
        .lane_pos          = { 0, 0, 0, 0 },
        .lane_assign       = 0x0000U,
        .reset_gpio        = SHENG_CAM_GPIO_RST_DEPTH,
        .mclk_hz           = 24000000U,
        .link_freq_hz      = 332800000ULL,
        .raw_width         = OV02B1B_RAW_WIDTH,
        .raw_height        = OV02B1B_RAW_HEIGHT,
        .raw_stride        = OV02B1B_RAW_STRIDE,
        .raw_bytes         = OV02B1B_RAW_BYTES,
        .bayer_fmt         = QCOM_CAM_BAYER_BGGR,
        .chip_id_reg       = 0x0002U,
        .chip_id_reg_bytes = 1U,
        .chip_id_val_bytes = 2U,
        .expected_chip_id  = 0x002BU,
        .csid_spi          = 0U,
        .vfe_spi           = 0U,
#ifdef QCOM_CAM_SOC_SM7475
        .csiphy_spi        = 0U, /* rear depth not populated/probed on marble */
#else
        .csiphy_spi        = SM8550_CAM_SPI_CSIPHY1,
#endif
    },
};

const QcomCamSensorDesc *qcom_cam_sensor_desc(QcomCamSensorId id)
{
    if ((unsigned)id >= (unsigned)QCOM_CAM_SENSOR_COUNT) return NULL;
    return &kShengSensors[id];
}

const QcomCamSensorReg *qcom_cam_s5kjn1_init_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5kjn1InitRegs) / sizeof(kS5kjn1InitRegs[0]));
    return kS5kjn1InitRegs;
}

const QcomCamSensorReg *qcom_cam_s5kjn1_mode_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5kjn1Mode4080x2296Regs) / sizeof(kS5kjn1Mode4080x2296Regs[0]));
    return kS5kjn1Mode4080x2296Regs;
}

const QcomCamSensorReg *qcom_cam_ov32d40_init_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv32d40InitRegs) / sizeof(kOv32d40InitRegs[0]));
    return kOv32d40InitRegs;
}

const QcomCamSensorReg *qcom_cam_ov32d40_mode_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv32d40Mode3264x1836Regs) / sizeof(kOv32d40Mode3264x1836Regs[0]));
    return kOv32d40Mode3264x1836Regs;
}

#ifdef QCOM_CAM_SOC_SM7475
const QcomCamSensorReg *qcom_cam_ov64b40_init_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv64b40InitRegs) / sizeof(kOv64b40InitRegs[0]));
    return kOv64b40InitRegs;
}

const QcomCamSensorReg *qcom_cam_ov64b40_mode_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv64b40Mode1920x1080Regs) / sizeof(kOv64b40Mode1920x1080Regs[0]));
    return kOv64b40Mode1920x1080Regs;
}

const QcomCamSensorReg *qcom_cam_ov64b40_stream_on_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv64b40StreamOnRegs) / sizeof(kOv64b40StreamOnRegs[0]));
    return kOv64b40StreamOnRegs;
}

const QcomCamSensorReg *qcom_cam_ov64b40_stream_off_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kOv64b40StreamOffRegs) / sizeof(kOv64b40StreamOffRegs[0]));
    return kOv64b40StreamOffRegs;
}

const QcomCamSensorReg *qcom_cam_s5k3p9_init_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5k3p9InitRegs) / sizeof(kS5k3p9InitRegs[0]));
    return kS5k3p9InitRegs;
}

const QcomCamSensorReg *qcom_cam_s5k3p9_mode_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5k3p9Mode2304x1728Regs) / sizeof(kS5k3p9Mode2304x1728Regs[0]));
    return kS5k3p9Mode2304x1728Regs;
}

const QcomCamSensorReg *qcom_cam_s5k3p9_stream_on_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5k3p9StreamOnRegs) / sizeof(kS5k3p9StreamOnRegs[0]));
    return kS5k3p9StreamOnRegs;
}

const QcomCamSensorReg *qcom_cam_s5k3p9_stream_off_regs(uint32_t *out_count)
{
    if (out_count) *out_count = (uint32_t)(sizeof(kS5k3p9StreamOffRegs) / sizeof(kS5k3p9StreamOffRegs[0]));
    return kS5k3p9StreamOffRegs;
}
#endif

uint32_t qcom_cam_parse_be_id(const uint8_t *bytes, uint8_t count)
{
    if (!bytes || count == 0U || count > 4U) return 0U;
    uint32_t v = 0U;
    for (uint8_t i = 0; i < count; i++) {
        v = (v << 8) | (uint32_t)bytes[i];
    }
    return v;
}

int qcom_cam_sensor_validate_id(QcomCamSensorId id, const uint8_t *raw_id, uint8_t len)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!d || !raw_id || len != d->chip_id_val_bytes) return -1;
    return (qcom_cam_parse_be_id(raw_id, len) == d->expected_chip_id) ? 0 : -2;
}

uint32_t qcom_cam_sensor_probe(const QcomCamOps *ops, QcomCamSensorId id, uint32_t *out_id)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!ops || !d) return CCI2_ERR_BAD_ARG;

    uint8_t idbuf[4] = {0};
    const uint32_t err = qcom_cam_cci_read_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                               d->chip_id_reg, d->chip_id_reg_bytes,
                                               idbuf, d->chip_id_val_bytes);
    if (err != 0U) return err;

    const uint32_t got = qcom_cam_parse_be_id(idbuf, d->chip_id_val_bytes);
    if (out_id) *out_id = got;
    return (got == d->expected_chip_id) ? 0U : 0xDEAD1000U;
}

static void sensor_delay_us(const QcomCamOps *ops, uint32_t us)
{
    if (!ops || us == 0U) return;
    if (ops->udelay) ops->udelay(ops->ctx, us);
    else if (ops->msleep) ops->msleep(ops->ctx, (us + 999U) / 1000U);
}

uint32_t qcom_cam_sensor_write_table(const QcomCamOps *ops, const QcomCamSensorDesc *d,
                                     const QcomCamSensorReg *tbl, uint32_t count, uint32_t *out_ok)
{
    if (!ops || !d || !tbl) return CCI2_ERR_BAD_ARG;
    uint32_t first_err = 0U;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                              tbl[i].reg, tbl[i].val, tbl[i].nbytes);
        if (err != 0U) {
            if (first_err == 0U) first_err = err;
            /* Retry once after master halt/reset performed by CCI layer */
            err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                         tbl[i].reg, tbl[i].val, tbl[i].nbytes);
        }
        if (err != 0U) {
            /* Do not keep driving the bus after an unrecoverable NACK/timeout. */
            break;
        }
        if (out_ok) (*out_ok)++;
        if (tbl[i].delay_us != 0U) sensor_delay_us(ops, tbl[i].delay_us);
    }
    return first_err;
}

uint32_t qcom_cam_sensor_set_exposure(const QcomCamOps *ops, QcomCamSensorId id, uint32_t lines)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!ops || !d) return CCI2_ERR_BAD_ARG;
#ifdef QCOM_CAM_SOC_SM7475
    if (id == QCOM_CAM_REAR_MAIN) {
        /* OV64B40 20-bit coarse integration time in 0x3500..0x3502 (mode5 VTS=2500). */
        uint32_t cit = lines;
        if (cit < 4U) cit = 4U;
        else if (cit > 2484U) cit = 2484U;
        uint32_t err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                              0x3500U, (uint16_t)((cit >> 16) & 0xFFU), 1U);
        if (err) return err;
        err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                     0x3501U, (uint16_t)((cit >> 8) & 0xFFU), 1U);
        if (err) return err;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x3502U, (uint16_t)(cit & 0xFFU), 1U);
    }
    if (id == QCOM_CAM_FRONT) {
        /* S5K3P9 AE mapping from xigua apply_sensor_ae (sheng SM8550 24A446):
         * CIT 16..2990 lines in 0x0202 (2-byte); analog gain x256 -> reg 0x20..0x200. */
        uint32_t cit = lines;
        if (cit < 16U) cit = 16U;
        else if (cit > 2990U) cit = 2990U;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x0202U, (uint16_t)cit, 2U);
    }
    return CCI2_ERR_BAD_ARG;
#endif

    if (id == QCOM_CAM_REAR_MAIN) {
        const uint16_t clamped = (lines > 0xFFFFU) ? 0xFFFFU : (uint16_t)lines;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x0202U, clamped, 2U);
    }
    if (id == QCOM_CAM_FRONT) {
        /* OV32D40 24-bit coarse integration time in 0x3500..0x3502 */
        const uint32_t clamped = (lines > 0xFFFFFFU) ? 0xFFFFFFU : lines;
        uint32_t err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                              0x3500U, (uint16_t)((clamped >> 16) & 0xFFU), 1U);
        if (err) return err;
        err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                     0x3501U, (uint16_t)((clamped >> 8) & 0xFFU), 1U);
        if (err) return err;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x3502U, (uint16_t)(clamped & 0xFFU), 1U);
    }
    return CCI2_ERR_BAD_ARG;
}

uint32_t qcom_cam_sensor_set_gain(const QcomCamOps *ops, QcomCamSensorId id, uint16_t gain_reg)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!ops || !d) return CCI2_ERR_BAD_ARG;
#ifdef QCOM_CAM_SOC_SM7475
    if (id == QCOM_CAM_REAR_MAIN) {
        /* OV64B40 gain 0x3508/0x3509 (vendor default 0x0800 in init table). */
        const uint32_t err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                                    0x3508U, (uint16_t)((gain_reg >> 8) & 0xFFU), 1U);
        if (err) return err;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x3509U, (uint16_t)(gain_reg & 0xFFU), 1U);
    }
    if (id == QCOM_CAM_FRONT) {
        /* S5K3P9 analog gain register: 0x20 = 1x (256/8), 0x200 = 16x (4096/8). */
        uint16_t reg = gain_reg;
        if (reg < 0x0020U) reg = 0x0020U;
        else if (reg > 0x0200U) reg = 0x0200U;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x0204U, reg, 2U);
    }
    return CCI2_ERR_BAD_ARG;
#endif

    if (id == QCOM_CAM_REAR_MAIN) {
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x0204U, gain_reg, 2U);
    }
    if (id == QCOM_CAM_FRONT) {
        const uint32_t err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                                    0x3508U, (uint16_t)((gain_reg >> 8) & 0xFFU), 1U);
        if (err) return err;
        return qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                      0x3509U, (uint16_t)(gain_reg & 0xFFU), 1U);
    }
    return CCI2_ERR_BAD_ARG;
}

static void sensor_msleep(const QcomCamOps *ops, uint32_t ms)
{
    if (ops->msleep) ops->msleep(ops->ctx, ms);
    else if (ops->udelay) ops->udelay(ops->ctx, ms * 1000U);
}

uint32_t qcom_cam_sensor_start_stream(const QcomCamOps *ops, QcomCamSensorId id,
                                      uint32_t *out_ok, uint32_t *out_first_err)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!ops || !d) return CCI2_ERR_BAD_ARG;
    if (out_ok) *out_ok = 0U;
    if (out_first_err) *out_first_err = 0U;
#ifdef QCOM_CAM_SOC_SM7475
    if (id == QCOM_CAM_REAR_MAIN) {
        /* OV64B40: official marble init table (starts with 0x0103=1 soft reset + 5 ms),
         * mode 5 1920x1080 table, vendor default exposure/gain, then 0x0100=1 stream-on. */
        uint32_t ok = 0U, first_err = 0U;
        first_err = qcom_cam_sensor_write_table(ops, d, kOv64b40InitRegs,
                        (uint32_t)(sizeof(kOv64b40InitRegs) / sizeof(kOv64b40InitRegs[0])), &ok);
        if (first_err == 0U) {
            first_err = qcom_cam_sensor_write_table(ops, d, kOv64b40Mode1920x1080Regs,
                            (uint32_t)(sizeof(kOv64b40Mode1920x1080Regs) / sizeof(kOv64b40Mode1920x1080Regs[0])), &ok);
        }
        if (first_err == 0U) {
            (void)qcom_cam_sensor_set_exposure(ops, id, 2404U);
            (void)qcom_cam_sensor_set_gain(ops, id, 0x0800U);
            first_err = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                               0x0100U, 0x0001U, 1U);
        }
        if (out_ok) *out_ok = ok;
        if (out_first_err) *out_first_err = first_err;
        return first_err;
    }
    if (id == QCOM_CAM_FRONT) {
        /* Front S5K3P9: init (with 0x6010=1 + 3000us delay), 2304x1728 mode,
         * then stream-on (0x0100=0x0100 -> 0x0100=0x01, 0x0101=0x00). */
        uint32_t err = qcom_cam_sensor_write_table(ops, d, kS5k3p9InitRegs,
                        (uint32_t)(sizeof(kS5k3p9InitRegs) / sizeof(kS5k3p9InitRegs[0])), out_ok);
        if (err == 0U) {
            err = qcom_cam_sensor_write_table(ops, d, kS5k3p9Mode2304x1728Regs,
                        (uint32_t)(sizeof(kS5k3p9Mode2304x1728Regs) / sizeof(kS5k3p9Mode2304x1728Regs[0])), out_ok);
        }
        if (err == 0U) {
            err = qcom_cam_sensor_write_table(ops, d, kS5k3p9StreamOnRegs,
                        (uint32_t)(sizeof(kS5k3p9StreamOnRegs) / sizeof(kS5k3p9StreamOnRegs[0])), out_ok);
        }
        if (out_first_err) *out_first_err = err;
        return err;
    }
    return CCI2_ERR_BAD_ARG;
#endif

    uint32_t first_err = 0U;
    if (id == QCOM_CAM_REAR_MAIN) {
        /* S5KJN1 stream-on sequence */
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x6028U, 0x4000U, 2U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x6010U, 0x0001U, 2U);
        sensor_msleep(ops, 6U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x6226U, 0x0001U, 2U);
        sensor_msleep(ops, 11U);

        first_err = qcom_cam_sensor_write_table(ops, d, kS5kjn1InitRegs,
                        (uint32_t)(sizeof(kS5kjn1InitRegs) / sizeof(kS5kjn1InitRegs[0])), out_ok);
        const uint32_t e2 = qcom_cam_sensor_write_table(ops, d, kS5kjn1Mode4080x2296Regs,
                        (uint32_t)(sizeof(kS5kjn1Mode4080x2296Regs) / sizeof(kS5kjn1Mode4080x2296Regs[0])), out_ok);
        if (first_err == 0U) first_err = e2;

        (void)qcom_cam_sensor_set_exposure(ops, id, 1024U);
        (void)qcom_cam_sensor_set_gain(ops, id, 1024U);
        const uint32_t es = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                                   0x0100U, 0x0001U, 1U);
        if (first_err == 0U) first_err = es;
    } else if (id == QCOM_CAM_FRONT) {
        /* OV32D40 stream-on sequence */
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x1001U, 0x0004U, 1U);
        sensor_msleep(ops, 2U);

        first_err = qcom_cam_sensor_write_table(ops, d, kOv32d40InitRegs,
                        (uint32_t)(sizeof(kOv32d40InitRegs) / sizeof(kOv32d40InitRegs[0])), out_ok);
        const uint32_t e2 = qcom_cam_sensor_write_table(ops, d, kOv32d40Mode3264x1836Regs,
                        (uint32_t)(sizeof(kOv32d40Mode3264x1836Regs) / sizeof(kOv32d40Mode3264x1836Regs[0])), out_ok);
        if (first_err == 0U) first_err = e2;

        (void)qcom_cam_sensor_set_exposure(ops, id, 1024U);
        (void)qcom_cam_sensor_set_gain(ops, id, 7936U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3716U, 0x0000U, 1U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3717U, 0x0000U, 1U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3729U, 0x007CU, 1U);
        const uint32_t es = qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7,
                                                   0x0100U, 0x0001U, 1U);
        if (first_err == 0U) first_err = es;
    } else {
        return CCI2_ERR_BAD_ARG;
    }

    if (out_first_err) *out_first_err = first_err;
    return first_err;
}

void qcom_cam_sensor_stop_stream(const QcomCamOps *ops, QcomCamSensorId id)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(id);
    if (!ops || !d) return;

#ifdef QCOM_CAM_SOC_SM7475
    if (id == QCOM_CAM_FRONT) {
        uint32_t ok = 0U;
        (void)qcom_cam_sensor_write_table(ops, d, kS5k3p9StreamOffRegs,
                    (uint32_t)(sizeof(kS5k3p9StreamOffRegs) / sizeof(kS5k3p9StreamOffRegs[0])), &ok);
    } else if (id == QCOM_CAM_REAR_MAIN) {
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x0100U, 0x0000U, 1U);
    }
    return;
#endif

    if (id == QCOM_CAM_REAR_MAIN) {
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x0100U, 0x0000U, 1U);
    } else if (id == QCOM_CAM_FRONT) {
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3716U, 0x0008U, 1U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3717U, 0x0020U, 1U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x3729U, 0x007EU, 1U);
        (void)qcom_cam_cci_write_reg(ops, d->cci_region, d->cci_master, d->i2c_addr7, 0x0100U, 0x0000U, 1U);
    }
}

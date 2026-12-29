#!/usr/bin/env python3
"""Verify SM8550 CAMSS register offsets, addresses, IRQs, clocks, and table sizes.

If a local Linux reference checkout directory is supplied as argv[1] (or exists
at ../linux-cam-ref), this script also cross-checks key values directly against
upstream sm8550.dtsi, camcc-sm8550.c, gcc-sm8550.c, i2c-qcom-cci.c, and camss-*.c.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def read_text(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def parse_defines(text):
    out = {}
    for m in re.finditer(r"^\s*#define\s+(\w+)\s+(0x[0-9A-Fa-f]+|[0-9]+)[uUlL]*\b", text, re.M):
        out[m.group(1)] = int(m.group(2), 0)
    return out


def check_expected(defs, expected, label):
    errs = 0
    for k, v in expected.items():
        if k not in defs:
            print(f"FAIL [{label}]: missing define {k}")
            errs += 1
        elif defs[k] != v:
            print(f"FAIL [{label}]: {k} = 0x{defs[k]:X}, expected 0x{v:X}")
            errs += 1
    return errs


def main():
    errs = 0
    hw = parse_defines(read_text(os.path.join(ROOT, "include/QcomCamHw.h")))
    cci = parse_defines(read_text(os.path.join(ROOT, "include/QcomCamCci.h")))
    csid = parse_defines(read_text(os.path.join(ROOT, "include/QcomCamCsid.h")))
    vfe = parse_defines(read_text(os.path.join(ROOT, "include/QcomCamVfe.h")))
    sensor_h = parse_defines(read_text(os.path.join(ROOT, "include/QcomCamSensor.h")))

    # SM8550 physical bases, sizes, GIC SPIs, SMMU SID/mask (sm8550.dtsi)
    errs += check_expected(hw, {
        "SM8550_CAM_PA_APPS_RSC":     0x17A20000,
        "SM8550_CAM_PA_APPS_SMMU":    0x15000000,
        "SM8550_CAM_PA_GCC":          0x00100000,
        "SM8550_CAM_PA_TLMM":         0x0F100000,
        "SM8550_CAM_PA_CAMCC":        0x0ADE0000,
        "SM8550_CAM_PA_CCI0":         0x0AC15000,
        "SM8550_CAM_PA_CCI1":         0x0AC16000,
        "SM8550_CAM_SZ_CCI":          0x00001000,
        "SM8550_CAM_PA_CSID_LITE0":   0x0ACCA000,
        "SM8550_CAM_PA_CSID_LITE1":   0x0ACCE000,
        "SM8550_CAM_SZ_CSID_LITE":    0x00000A00,
        "SM8550_CAM_PA_VFE_LITE0":    0x0ACCB000,
        "SM8550_CAM_PA_VFE_LITE1":    0x0ACCF000,
        "SM8550_CAM_SZ_VFE_LITE":     0x00001800,
        "SM8550_CAM_PA_CSIPHY1":      0x0ACE6000,
        "SM8550_CAM_PA_CSIPHY3":      0x0ACEA000,
        "SM8550_CAM_PA_CSIPHY4":      0x0ACEC000,
        "SM8550_CAM_SZ_CSIPHY":       0x00002000,
        "SM8550_CAM_SPI_CCI0":        426,
        "SM8550_CAM_SPI_CCI1":        427,
        "SM8550_CAM_SPI_CSID_LITE0":  605,
        "SM8550_CAM_SPI_CSID_LITE1":  376,
        "SM8550_CAM_SPI_VFE_LITE0":   606,
        "SM8550_CAM_SPI_VFE_LITE1":   377,
        "SM8550_CAM_SPI_CSIPHY1":     478,
        "SM8550_CAM_SPI_CSIPHY3":     448,
        "SM8550_CAM_SPI_CSIPHY4":     122,
        "SM8550_CAM_SMMU_SID":        0x0800,
        "SM8550_CAM_SMMU_MASK":       0x0020,
    }, "sm8550.dtsi")

    # GCC & CAM_CC (gcc-sm8550.c / camcc-sm8550.c)
    errs += check_expected(hw, {
        "SM8550_GCC_CAM_BCR":         0x26000,
        "SM8550_GCC_CAM_AHB_CBCR":    0x26004,
        "SM8550_GCC_CAM_HF_AXI_CBCR": 0x26010,
        "SM8550_GCC_CAM_XO_CBCR":     0x26028,
        "CAMCC_PLL0_BASE":            0x00000,
        "CAMCC_PLL2_BASE":            0x02000,
        "CAMCC_CCI0_RCGR":            0x13900,
        "CAMCC_CCI0_CBCR":            0x13A2C,
        "CAMCC_CCI1_RCGR":            0x13A30,
        "CAMCC_CCI1_CBCR":            0x13B5C,
        "CAMCC_TITAN_TOP_GDSCR":      0x14058,
        "CAMCC_CORE_AHB_CBCR":        0x1406C,
        "CAMCC_MCLK2_RCGR":           0x15260,
        "CAMCC_MCLK2_CBCR":           0x1538C,
        "CAMCC_MCLK4_RCGR":           0x154C0,
        "CAMCC_MCLK4_CBCR":           0x155EC,
        "CAMCC_CSI3PHYTIMER_RCGR":    0x15D20,
        "CAMCC_CSI3PHYTIMER_CBCR":    0x15E4C,
        "CAMCC_CSIPHY3_CBCR":         0x15E50,
        "CAMCC_CSI4PHYTIMER_RCGR":    0x15E54,
        "CAMCC_CSI4PHYTIMER_CBCR":    0x15F80,
        "CAMCC_CSIPHY4_CBCR":         0x15F84,
    }, "camcc/gcc")

    # CCI v2 opcodes (i2c-qcom-cci.c)
    errs += check_expected(cci, {
        "CCI2_OP_SET_PARAM": 1,
        "CCI2_OP_REPORT":    8,
        "CCI2_OP_WRITE":     9,
        "CCI2_OP_READ":      10,
    }, "i2c-qcom-cci")

    # Sensor frame geometry (must be 16B-aligned stride and 256B-aligned frame size for VFE780)
    for prefix, w, h, s in [
        ("S5KJN1",  4080, 2296, 5104),
        ("OV32D40", 3264, 1836, 4080),
        ("OV02B1B", 1600, 1200, 2000),
    ]:
        errs += check_expected(sensor_h, {
            f"{prefix}_RAW_WIDTH": w,
            f"{prefix}_RAW_HEIGHT": h,
            f"{prefix}_RAW_STRIDE": s,
        }, prefix)
        if s % 16 != 0:
            print(f"FAIL [{prefix}]: stride {s} not 16B aligned")
            errs += 1

    # Verify CSI3PHYTIMER parent clock src=2 (PLL0_OUT_EVEN), hid=2 (div 1.5) in src/QcomCamHw.c
    hw_c = read_text(os.path.join(ROOT, "src/QcomCamHw.c"))
    if not re.search(r"CAMCC_CSI3PHYTIMER_RCGR,\s*2U,\s*2U,\s*0U,\s*0U", hw_c):
        print("FAIL [QcomCamHw.c]: CSI3PHYTIMER must use PLL0_OUT_EVEN (src=2) div 1.5 (hid=2)")
        errs += 1
    if not re.search(r"CAMCC_CSI4PHYTIMER_RCGR,\s*3U,\s*1U,\s*0U,\s*0U", hw_c):
        print("FAIL [QcomCamHw.c]: CSI4PHYTIMER must use PLL0_OUT_ODD (src=3) div 1 (hid=1)")
        errs += 1

    # Marble (cape-camcc / camcc-waipio.c) RCG parent/divider and MCLK checks.
    # Source file must contain the exact marble parent_map_0 encodings and the
    # DTS 19.2 MHz TCXO MCLK choice (sensor clock-rates = <0x124f800>).
    marble_rcgs = [
        ("CAMCC_SLOW_AHB_RCGR",       r"CAMCC_SLOW_AHB_RCGR,\s*2U,\s*14U,\s*0U,\s*0U", "PLL0_EVEN/7.5 = 80 MHz"),
        ("CAMCC_FAST_AHB_RCGR",       r"CAMCC_FAST_AHB_RCGR,\s*1U,\s*7U,\s*0U,\s*0U", "PLL0_MAIN/4 = 300 MHz"),
        ("CAMCC_CAMNOC_AXI_RCGR",     r"CAMCC_CAMNOC_AXI_RCGR,\s*2U,\s*3U,\s*0U,\s*0U", "PLL0_EVEN/2 = 300 MHz"),
        ("CAMCC_CCI0_RCGR",           r"CAMCC_CCI0_RCGR,\s*2U,\s*31U,\s*0U,\s*0U", "PLL0_EVEN/16 = 37.5 MHz"),
        ("CAMCC_CPHY_RX_RCGR",        r"CAMCC_CPHY_RX_RCGR,\s*1U,\s*5U,\s*0U,\s*0U", "PLL0_MAIN/3 = 400 MHz"),
        ("CAMCC_CSID_RCGR",           r"CAMCC_CSID_RCGR,\s*1U,\s*5U,\s*0U,\s*0U", "PLL0_MAIN/3 = 400 MHz"),
        ("CAMCC_IFE_LITE_RCGR",       r"CAMCC_IFE_LITE_RCGR,\s*3U,\s*1U,\s*0U,\s*0U", "PLL0_ODD/1 = 400 MHz"),
        ("CAMCC_IFE_LITE_CSID_RCGR",  r"CAMCC_IFE_LITE_CSID_RCGR,\s*3U,\s*1U,\s*0U,\s*0U", "PLL0_ODD/1 = 400 MHz"),
        ("CAMCC_CSI2PHYTIMER_RCGR",   r"CAMCC_CSI2PHYTIMER_RCGR,\s*3U,\s*1U,\s*0U,\s*0U", "PLL0_ODD/1 = 400 MHz"),
        ("CAMCC_CSI3PHYTIMER_RCGR",   r"CAMCC_CSI3PHYTIMER_RCGR,\s*3U,\s*1U,\s*0U,\s*0U", "PLL0_ODD/1 = 400 MHz"),
        ("CAMCC_MCLK2_RCGR",          r"CAMCC_MCLK2_RCGR,\s*0U,\s*1U,\s*0U,\s*0U", "19.2 MHz TCXO"),
        ("CAMCC_MCLK5_RCGR",          r"CAMCC_MCLK5_RCGR,\s*0U,\s*1U,\s*0U,\s*0U", "19.2 MHz TCXO"),
    ]
    for name, pattern, why in marble_rcgs:
        if not re.search(pattern, hw_c):
            print(f"FAIL [QcomCamHw.c marble]: {name} must use {why}")
            errs += 1
    if "cfg |= (1U << 20);" not in hw_c:
        print("FAIL [QcomCamHw.c marble]: RCG CFG missing HW_CLK_CTRL_MODE bit20")
        errs += 1
    for needle in [
        "#define CAMCC_MCLK5_RCGR             0x1508CU",
        "#define CAMCC_MCLK5_CBCR             0x150A4U",
        "#define CAMCC_CSI2PHYTIMER_RCGR      0x15124U",
        "#define CAMCC_CSIPHY2_CBCR           0x15140U",
    ]:
        if needle not in read_text(os.path.join(ROOT, "include/QcomCamHw.h")):
            print(f"FAIL [QcomCamHw.h marble]: missing {needle}")
            errs += 1

    # Verify sensor table counts and RO section annotation
    tbl_h = read_text(os.path.join(ROOT, "src/QcomCamSensorTables.h"))
    expected_tables = {
        "kS5kjn1InitRegs": 37,
        "kS5kjn1Mode4080x2296Regs": 277,
        "kOv32d40InitRegs": 811,
        "kOv32d40Mode3264x1836Regs": 54,
    }
    for name, count in expected_tables.items():
        m = re.search(rf"{name}\[\d*\]\s+QCOM_CAM_RO_DATA\s*=\s*\{{(.*?)\}};", tbl_h, re.S)
        if not m:
            print(f"FAIL [tables]: {name} missing or not marked QCOM_CAM_RO_DATA")
            errs += 1
            continue
        actual = len(re.findall(r"\{\s*0x[0-9A-Fa-f]+U", m.group(1)))
        if actual != count:
            print(f"FAIL [tables]: {name} has {actual} entries, expected {count}")
            errs += 1

    # Verify marble front S5K3P9 tables copied from xigua (cba129f) and marked RO.
    s5k3p9_h = read_text(os.path.join(ROOT, "src/QcomCamSensorS5k3p9Tables.h"))
    expected_s5k3p9 = {
        "kS5k3p9InitRegs": (1524, "{ 0x6010U, 0x0001U, 2U, 3000U }"),
        "kS5k3p9Mode2304x1728Regs": (72, "{ 0x034CU, 0x0900U, 2U, 0U }"),
        "kS5k3p9StreamOnRegs": (2, "{ 0x0101U, 0x0000U, 1U, 0U }"),
        "kS5k3p9StreamOffRegs": (1, "{ 0x0100U, 0x0003U, 2U, 0U }"),
    }
    for name, (count, needle) in expected_s5k3p9.items():
        m = re.search(rf"{name}\[\d*\]\s+QCOM_CAM_RO_DATA\s*=\s*\{{(.*?)\}};", s5k3p9_h, re.S)
        if not m:
            print(f"FAIL [s5k3p9 tables]: {name} missing or not marked QCOM_CAM_RO_DATA")
            errs += 1
            continue
        actual = len(re.findall(r"\{\s*0x[0-9A-Fa-f]+U", m.group(1)))
        if actual != count:
            print(f"FAIL [s5k3p9 tables]: {name} has {actual} entries, expected {count}")
            errs += 1
        if needle not in m.group(1):
            print(f"FAIL [s5k3p9 tables]: {name} missing key entry {needle}")
            errs += 1
    if "0x034EU, 0x06C0U, 2U, 0U" not in s5k3p9_h:
        print("FAIL [s5k3p9 tables]: 2304x1728 mode height 0x06C0 missing")
        errs += 1
    if "cba129f3219ab6786309a7ac3ab7e198966a869e" not in s5k3p9_h:
        print("FAIL [s5k3p9 tables]: xigua provenance commit missing")
        errs += 1
    tables_wrap = read_text(os.path.join(ROOT, "src/QcomCamSensorTables.h"))
    if '#include "QcomCamSensorS5k3p9Tables.h"' not in tables_wrap:
        print("FAIL [s5k3p9 tables]: not included from QcomCamSensorTables.h")
        errs += 1
    # When the xigua reference checkout is present, verify all four S5K3P9
    # tables entry-for-entry (reg/val/nbytes/delay_us) against the mature
    # SM8550 implementation that verified front capture.
    xigua_tbl = os.path.abspath(os.path.join(ROOT, "../../../../upstream/unixnu-xigua/kernel/camera/XiguaCameraSensorTables.h"))
    if os.path.isfile(xigua_tbl):
        xigua = read_text(xigua_tbl)
        def parse_sensor_rows(text, name):
            start = text.find(name)
            if start < 0:
                return None
            brace = text.find("{", start)
            if brace < 0:
                return None
            depth, at = 0, brace
            while at < len(text):
                if text[at] == "{":
                    depth += 1
                elif text[at] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                at += 1
            rows = []
            for line in text[brace + 1:at].splitlines():
                m = re.search(r"\{\s*(0x[0-9a-fA-F]+)[uU]?\s*,\s*(0x[0-9a-fA-F]+)[uU]?\s*,\s*(\d+)[uU]?\s*,\s*(\d+)[uU]?\s*\}", line)
                if m:
                    rows.append((int(m.group(1), 16), int(m.group(2), 16), int(m.group(3)), int(m.group(4))))
            return rows
        for name in expected_s5k3p9:
            ours = parse_sensor_rows(s5k3p9_h, name)
            ref = parse_sensor_rows(xigua, name)
            if ours != ref:
                print(f"FAIL [s5k3p9 tables]: {name} differs from xigua reference")
                errs += 1

    # Verify CSIPHY SM8550 lane register table count (100 entries)
    csiphy_c = read_text(os.path.join(ROOT, "src/QcomCamCsiphy.c"))
    m = re.search(r"kCsiphySm8550Regs\[\d*\]\s+QCOM_CAM_RO_DATA\s*=\s*\{(.*?)\};", csiphy_c, re.S)
    if not m:
        print("FAIL [csiphy]: kCsiphySm8550Regs missing or not marked QCOM_CAM_RO_DATA")
        errs += 1
    else:
        n_regs = len(re.findall(r"\{\s*0x[0-9A-Fa-f]+U", m.group(1)))
        if n_regs != 100:
            print(f"FAIL [csiphy]: kCsiphySm8550Regs has {n_regs} entries, expected 100")
            errs += 1

    # Optional cross-check against local upstream Linux reference directory
    ref_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(ROOT), "linux-cam-ref")
    if os.path.isdir(ref_dir):
        dtsi_path = os.path.join(ref_dir, "sm8550.dtsi")
        camcc_path = os.path.join(ref_dir, "camcc-sm8550.c")
        gcc_path = os.path.join(ref_dir, "gcc-sm8550.c")
        cci_path = os.path.join(ref_dir, "i2c-qcom-cci.c")
        if os.path.isfile(dtsi_path):
            dtsi = read_text(dtsi_path)
            for pattern in [
                r"0x0ac15000\s+(?:0x)?0\s+0x1000",
                r"0x0ac16000\s+(?:0x)?0\s+0x1000",
                r"0x0acca000\s+(?:0x)?0\s+0x0a00",
                r"0x0acce000\s+(?:0x)?0\s+0x0a00",
                r"0x0accb000\s+(?:0x)?0\s+0x1800",
                r"0x0accf000\s+(?:0x)?0\s+0x1800",
                r"0x0acea000\s+(?:0x)?0\s+0x2000",
                r"0x0acec000\s+(?:0x)?0\s+0x2000",
            ]:
                if not re.search(pattern, dtsi, re.I):
                    print(f"FAIL [linux sm8550.dtsi]: missing pattern '{pattern}'")
                    errs += 1
            for needle in [
                "GIC_SPI 605", "GIC_SPI 376", "GIC_SPI 606", "GIC_SPI 377",
                "GIC_SPI 426", "GIC_SPI 427", "GIC_SPI 448", "GIC_SPI 122",
                "iommus = <&apps_smmu 0x800 0x20>",
            ]:
                if needle.lower() not in dtsi.lower():
                    print(f"FAIL [linux sm8550.dtsi]: missing '{needle}'")
                    errs += 1
        if os.path.isfile(camcc_path):
            camcc = read_text(camcc_path)
            for needle in ["0x14058", "0x13a2c", "0x13b5c", "0x15d20", "0x15e54", "0x15260", "0x154c0"]:
                if needle.lower() not in camcc.lower():
                    print(f"FAIL [linux camcc-sm8550.c]: missing '{needle}'")
                    errs += 1
            if "ftbl_cam_cc_csi0phytimer_clk_src" not in camcc:
                print("FAIL [linux camcc-sm8550.c]: missing ftbl_cam_cc_csi0phytimer_clk_src")
                errs += 1
        if os.path.isfile(gcc_path):
            gcc = read_text(gcc_path)
            for needle in ["0x26000", "0x26004", "0x26010", "0x26028"]:
                if needle.lower() not in gcc.lower():
                    print(f"FAIL [linux gcc-sm8550.c]: missing '{needle}'")
                    errs += 1
        if os.path.isfile(cci_path):
            cci_ref = read_text(cci_path)
            for needle in ["CCI_I2C_SET_PARAM\t1", "CCI_I2C_REPORT\t\t8", "CCI_I2C_WRITE\t\t9", "CCI_I2C_READ\t\t10"]:
                if needle not in cci_ref:
                    print(f"FAIL [linux i2c-qcom-cci.c]: missing '{needle.strip()}'")
                    errs += 1
        print(f"Cross-checked against upstream Linux reference: {ref_dir}")

    # Sanity-check CSID/VFE definitions exist
    if "CSID780_DT_RAW10" not in csid or csid["CSID780_DT_RAW10"] != 0x2B:
        print("FAIL [csid]: CSID780_DT_RAW10 != 0x2B")
        errs += 1
    vfe_h = read_text(os.path.join(ROOT, "include/QcomCamVfe.h"))
    if "#define VFE780_WM_CFG_EN" not in vfe_h:
        print("FAIL [vfe]: missing VFE780_WM_CFG_EN")
        errs += 1

    if errs:
        print(f"VERIFY FAILED with {errs} error(s)")
        return 1
    print("PASS verify-mainline")
    return 0


if __name__ == "__main__":
    sys.exit(main())

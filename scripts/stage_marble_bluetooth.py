#!/usr/bin/env python3
"""Build and stage iOS 27.3.1 (24C101) Bluetooth userspace and WCN6855 firmware into runtime files."""
import json
import plistlib
import subprocess
from pathlib import Path

from native_ios27_24c101 import NativeImage
from target import DEVICE, IOS_TARGET, WORKSPACE

BT_FW_CACHE = WORKSPACE / 'cache/marble-bt-firmware'


def _sign_16k(binary, identifier, entitlements_plist=None):
    cmd = ['codesign', '--force', '--sign', '-', '--identifier', identifier, '--pagesize', '16384']
    if entitlements_plist is not None:
        cmd += ['--entitlements', str(entitlements_plist)]
    cmd.append(str(binary))
    subprocess.run(cmd, check=True)
    subprocess.run(['codesign', '--verify', '--strict', str(binary)], check=True)
    info = subprocess.check_output(['codesign', '-dvvv', str(binary)], stderr=subprocess.STDOUT, text=True)
    cdhash = None
    signed_identifier = None
    for line in info.splitlines():
        if line.startswith('CDHash='):
            cdhash = line.partition('=')[2].strip()
        elif line.startswith('Identifier='):
            signed_identifier = line.partition('=')[2].strip()
    if signed_identifier != identifier:
        raise ValueError(f'Signature identifier differs for {binary}: {signed_identifier!r}')
    if not cdhash:
        raise ValueError(f'Missing CDHash for {binary}')
    return cdhash


def stage_bluetooth(work_dir, os_root, files):
    bt_dir = work_dir / 'bluetooth'
    bt_dir.mkdir(parents=True, exist_ok=True)
    cdhashes = []

    # 1. Build BlueTool
    bluetool_src = DEVICE / 'shared/sources/QcaBluetooth/userland/BlueTool.c'
    bluetool_bin = bt_dir / 'BlueTool'
    subprocess.run(
        ['xcrun', '--sdk', 'iphoneos', 'clang', '-target', IOS_TARGET,
         '-fblocks', '-Os', '-Wall', '-Wextra', '-Werror', str(bluetool_src), '-o', str(bluetool_bin)],
        check=True,
    )
    bt_ent = bt_dir / 'BlueTool.entitlements.plist'
    orig_bt_ent = plistlib.loads(subprocess.check_output(
        ['codesign', '-d', '--entitlements', ':-', str(os_root / 'usr/sbin/BlueTool')],
        stderr=subprocess.DEVNULL,
    ))
    bt_ent.write_bytes(plistlib.dumps(orig_bt_ent))
    cdhashes.append(_sign_16k(bluetool_bin, 'com.apple.BlueTool', bt_ent))

    # 2. Patch 24C101 bluetoothd
    daemon_bin = bt_dir / 'bluetoothd'
    img = NativeImage(os_root / 'usr/sbin/bluetoothd')
    img.vendor_routing().volatile_root_keys().h4_shutdown().capability_adapter()
    daemon_bin.write_bytes(img.data)
    daemon_bin.chmod(0o755)
    daemon_ent = bt_dir / 'bluetoothd.entitlements.plist'
    orig_daemon_ent = plistlib.loads(subprocess.check_output(
        ['codesign', '-d', '--entitlements', ':-', str(os_root / 'usr/sbin/bluetoothd')],
        stderr=subprocess.DEVNULL,
    ))
    daemon_ent.write_bytes(plistlib.dumps(orig_daemon_ent))
    cdhashes.append(_sign_16k(daemon_bin, 'com.apple.bluetoothd', daemon_ent))
    # Match upstream build-userland.py: signing must preserve the native
    # 24C101 UUID/arm64e ABI, entitlements and exactly one appended LC_LOAD_DYLIB.
    from native_ios27_24c101 import _inspect, ORIGINAL_UUID, NATIVE_DYLIB, layout_header
    signed_daemon = _inspect.Image(daemon_bin)
    if signed_daemon.uuid != ORIGINAL_UUID or signed_daemon.subtype != 0x80000002:
        raise ValueError('signed bluetoothd UUID or arm64e subtype differs')
    if signed_daemon.data.count(NATIVE_DYLIB + b'\0') != 1:
        raise ValueError('signed bluetoothd capability dylib load command differs')
    signed_ent = plistlib.loads(subprocess.check_output(
        ['codesign', '-d', '--entitlements', ':-', str(daemon_bin)],
        stderr=subprocess.DEVNULL,
    ))
    if signed_ent != orig_daemon_ent:
        raise ValueError('signed bluetoothd entitlements differ from native 24C101')

    # 3. Build QcaBTType0.dylib from shared/sources/QcaBluetooth/userland/Type0.c
    (bt_dir / "qbt_ios27_layout.h").write_text(layout_header())
    type0_src = DEVICE / "shared/sources/QcaBluetooth/userland/Type0.c"
    type0_bin = bt_dir / "QcaBTType0.dylib"
    # 24C101 bluetoothd LC_UUID; the constructor aborts on any other image.
    qbt_uuid = "{0x07,0x04,0x48,0x90,0x3e,0xd8,0x3d,0x2c,0x8b,0xb1,0xaf,0x91,0x9b,0x8c,0x75,0x8b}"
    subprocess.run(
        ["xcrun", "--sdk", "iphoneos", "clang", "-target", IOS_TARGET,
         "-dynamiclib", "-O2", "-Wall", "-Wextra", "-Werror",
         "-fvisibility=hidden", "-fstack-protector-strong",
         "-DQBT_NATIVE_UUID=" + qbt_uuid,
         "-install_name", "/usr/lib/QcaBTType0.dylib",
         "-I", str(bt_dir), str(type0_src), "-o", str(type0_bin)],
        check=True,
    )
    cdhashes.append(_sign_16k(type0_bin, 'org.unixnu.QcaBTType0'))

    # 4. Stage into runtime addon paths expected by MarbleMetal.c
    files['bluetooth-bin/BlueTool'] = (0o755, bluetool_bin.read_bytes())
    files['bluetooth-bin/bluetoothd'] = (0o755, daemon_bin.read_bytes())
    files['bluetooth-bin/QcaBluetooth.runtime'] = (0o644, json.dumps({
        'build': '24C101', 'adapter_ready': True, 'patches': len(img.patches),
        'entries': img.entries,
    }).encode())
    files['bluetooth-lib/QcaBTType0.dylib'] = (0o755, type0_bin.read_bytes())

    # 5. Stage WCN6855 firmware into firmware/qca/
    if not BT_FW_CACHE.is_dir():
        raise FileNotFoundError(f'Missing Bluetooth firmware cache: {BT_FW_CACHE}')
    fw_files = sorted(p for p in BT_FW_CACHE.iterdir() if p.is_file())
    if not fw_files:
        raise ValueError(f'Empty Bluetooth firmware cache: {BT_FW_CACHE}')
    for fw in fw_files:
        files['firmware/qca/' + fw.name] = (0o644, fw.read_bytes())

    return cdhashes

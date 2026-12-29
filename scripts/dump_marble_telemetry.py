#!/usr/bin/env python3
"""Read the live retained-kernel telemetry counters through the RootStage USB service.

Unlike capture_resident.py (whose full mode also uploads the firmware console/screen and
fails with 'no staged data' after the kernel is running), this only uses kernel memory
reads, so it works at any point while RootStage2 is up.
"""
import argparse
import json
import struct
from pathlib import Path
import sys

from capture_resident import RetainedKernel, kernel_symbols
from root_control import RootUsb


def read_u32(memory, symbols, name, count):
    if name not in symbols:
        return None
    return list(struct.unpack('<%dI' % count, memory.read(symbols[name], 4 * count)))


def read_u64(memory, symbols, name, count):
    if name not in symbols:
        return None
    return list(struct.unpack('<%dQ' % count, memory.read(symbols[name], 8 * count)))


def cstr(raw):
    return raw.split(b'\0', 1)[0].decode(errors='replace')


def dump_bt(memory, symbols):
    out = {}
    stats = read_u64(memory, symbols, '_native_bluetooth_stats', 32)
    out['stats'] = stats
    out['processes'] = read_u32(memory, symbols, '_native_bluetooth_processes', 8)
    out['acl'] = read_u64(memory, symbols, '_native_bluetooth_acl_stats', 4)
    for key, name, count in (('link_events', '_native_bluetooth_link_events', 128),
                             ('connection_events', '_native_bluetooth_connection_events', 64)):
        flat = read_u64(memory, symbols, name, count * 8)
        rows = []
        if flat is not None:
            for i in range(count):
                row = flat[i * 8:(i + 1) * 8]
                if any(row):
                    rows.append({
                        'seq': hex(row[0]), 'ns': row[1], 'dir': row[2], 'code': hex(row[3]),
                        'handle': hex(row[4]), 'status': hex(row[5]), 'flags': hex(row[6]),
                        'length': row[7]})
        out[key] = rows
    return out


def dump_cam(memory, symbols):
    stats = read_u32(memory, symbols, '_native_camera_stats', 16)
    out = {'camera_stats': stats,
           'uvc_stats': read_u32(memory, symbols, '_native_uvc_stats', 8)}
    # QcomCamera syncStats layout:
    # [0]=state [1]=rpmh_mask [2..4]=rear probed/chip/err [5..7]=front probed/chip/err
    # [8..9]=csiphy3/ifelite cbcr (SM7475) [10..11]=rear/front hw_frames
    # [12..13]=PM8008 first_err/ok [14]=smmu_cb [15]=cci0_ver
    return out


def dump_adreno(memory, symbols):
    out = {}
    if '_native_adreno_open_log_count' in symbols:
        out['open_log_count'] = struct.unpack('<I', memory.read(
            symbols['_native_adreno_open_log_count'], 4))[0]
        raw = memory.read(symbols['_native_adreno_open_log'], 8 * 40)
        opens = []
        for i in range(8):
            rec = raw[i * 40:(i + 1) * 40]
            name = cstr(rec[:20])
            if name:
                pid, typ, macf, res, attach, foreign = struct.unpack_from('<6I', rec, 20)
                opens.append(dict(name=name, type=hex(typ), macf=macf, res=hex(res),
                                  attach=attach, foreign=foreign))
        out['open_log'] = opens
    if '_native_adreno_client_log' in symbols:
        raw = memory.read(symbols['_native_adreno_client_log'], 8 * 44)
        clients = []
        for i in range(8):
            rec = raw[i * 44:(i + 1) * 44]
            name = cstr(rec[:20])
            if not name:
                continue
            opens, refused, closes, slot, peak, last = struct.unpack_from('<6I', rec, 20)
            clients.append(dict(name=name, opens=opens, refused=refused, closes=closes,
                                slot=slot, peak_mib=peak, last_refusal=hex(last)))
        out['client_log'] = clients
    if '_native_adreno_metal_diag' in symbols:
        raw = memory.read(symbols['_native_adreno_metal_diag'], 522)
        vals = struct.unpack_from('<55I', raw, 0)
        keys = ('opens busy bad closes reports property_reads foreign_opens foreign_type '
                'name_reads calls last_selector last_status ext_entries ext_selector ext_status '
                'ext_in ext_out tunnel_calls probes').split()
        diag = {k: v for k, v in zip(keys, vals[:19])}
        diag.update({
            'sel_bits': list(vals[19:27]), 'mb_maps': vals[27], 'mb_calls': vals[28],
            'marks_total': vals[29], 'marks': list(vals[30:46]),
            'chk_macf': vals[46], 'chk_res': hex(vals[47]), 'chk_type': hex(vals[48]),
            'type_pass_lo': hex(vals[49]), 'type_pass_hi': hex(vals[50]),
            'attach_status': vals[51], 'inflight': vals[52],
            'inflight_calls': vals[53], 'forced_unmaps': vals[54]})
        off = 220
        diag['opener'] = [cstr(raw[off + i * 17:off + (i + 1) * 17]) for i in range(3)]
        off += 51
        diag['reader'] = [cstr(raw[off + i * 17:off + (i + 1) * 17]) for i in range(3)]
        off += 51
        diag['name_reader'] = cstr(raw[off:off + 17])
        off += 17
        diag['starter'] = [cstr(raw[off + i * 17:off + (i + 1) * 17]) for i in range(3)]
        off += 51
        diag['report'] = cstr(raw[off:off + 64])
        off += 64
        diag['report2'] = cstr(raw[off:off + 64])
        out['metal_diag'] = diag
    if '_native_adreno_mount_fail' in symbols:
        out['mount_fail'] = read_u32(memory, symbols, '_native_adreno_mount_fail', 4)
    if '_native_adreno_view_diag' in symbols:
        out['view_diag'] = read_u32(memory, symbols, '_native_adreno_view_diag', 6)
    if '_native_adreno_metal_rows' in symbols:
        raw = memory.read(symbols['_native_adreno_metal_rows'], 48 * 96)
        rows = {}
        for i in range(48):
            row = cstr(raw[i * 96:(i + 1) * 96])
            if row:
                rows[str(i)] = row
        out['metal_rows'] = rows
    return out


def dump_display(memory, symbols):
    return {
        'backlight_stats': read_u32(memory, symbols, '_marble_backlight_stats', 8),
        'backlight_request': read_u32(memory, symbols, '_marble_backlight_request', 4),
        'display_pm': read_u32(memory, symbols, '_marble_display_pm', 3),
        'display_clients': read_u32(memory, symbols, '_marble_display_clients', 1),
        'display_stage': read_u32(memory, symbols, '_marble_display_stage', 1),
        'display_vsync': read_u32(memory, symbols, '_marble_display_vsync', 2),
        'display_frames': read_u32(memory, symbols, '_marble_display_frames', 1),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', required=True, type=Path)
    parser.add_argument('--section', choices=['all', 'bt', 'cam', 'adreno', 'display'], default='all')
    args = parser.parse_args()
    channel = RootUsb()
    try:
        symbols = kernel_symbols(args.kernel.resolve())
        memory = RetainedKernel(channel, symbols)
        result = {}
        if args.section in ('all', 'bt'):
            result['bt'] = dump_bt(memory, symbols)
        if args.section in ('all', 'cam'):
            result['cam'] = dump_cam(memory, symbols)
        if args.section in ('all', 'adreno'):
            result['adreno'] = dump_adreno(memory, symbols)
        if args.section in ('all', 'display'):
            result['display'] = dump_display(memory, symbols)
        print(json.dumps(result, indent=2))
    finally:
        channel.close()


if __name__ == '__main__':
    sys.exit(main())

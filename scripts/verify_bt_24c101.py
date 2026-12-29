#!/usr/bin/env python3
"""Static verification of the 24C101 bluetoothd native capability adapter."""
import argparse
import hashlib
import plistlib
import re
import struct
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_ios27_24c101 import (NativeImage, NATIVE_STATE, NATIVE_STATE_BYTES,
    MODEL_VTABLE, MODEL_CAPABILITIES, CAP_OFFSETS, FEATURE_CALLBACKS, NATIVE_BINDINGS,
    BASE, CAVE, CAVE_END, DESCRIPTORS, ORIGINAL_SHA256, ORIGINAL_UUID, PACIBSP, RET,
    ADV_START, ADV_MODE, ADV_CAPACITY, NATIVE_DYLIB, _inspect, layout_header,
    adrp, add, memory, mov_w, branch)


def words(img, va, count):
    return [img.word(va + 4 * i) for i in range(count)]


def expect_words(img, name, va, expected):
    actual = words(img, va, len(expected))
    assert actual == expected, f'{name}@{va:#x}: {[hex(w) for w in actual]} != {[hex(w) for w in expected]}'


def adrp_page(pc, word):
    assert word & 0x9f000000 == 0x90000000, f'not ADRP at {pc:#x}: {word:#x}'
    imm = ((word >> 29) & 3) | ((word >> 5) & 0x7ffff) << 2
    if imm & (1 << 20):
        imm -= 1 << 21
    return (pc & ~0xfff) + (imm << 12)


def strb_target(pc, adrp_word, store_word):
    assert store_word & 0xff000000 == 0x39000000, f'not STRB at {pc + 4:#x}: {store_word:#x}'
    assert (store_word >> 5) & 31 == 8, f'store base is not x8 at {pc + 4:#x}'
    return adrp_page(pc, adrp_word) + ((store_word >> 10) & 0xfff)


def str_target(pc, adrp_word, store_word):
    assert store_word & 0xffc00000 == 0xb9000000, f'not STR at {pc + 4:#x}: {store_word:#x}'
    assert (store_word >> 5) & 31 == 8, f'store base is not x8 at {pc + 4:#x}'
    return adrp_page(pc, adrp_word) + (((store_word >> 10) & 0xfff) << 2)



def parse_load_commands(data):
    ncmds, sizeofcmds = struct.unpack_from('<II', data, 16)
    at = 32
    commands = []
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', data, at)
        assert size >= 8 and at + size <= len(data), f'bad load command at {at:#x}'
        commands.append((cmd, size, at))
        at += size
    assert at == 32 + sizeofcmds, 'load command table size mismatch'
    return ncmds, sizeofcmds, commands


def command_names(data, allow_cmds):
    names = []
    for cmd, size, at in parse_load_commands(data)[2]:
        if cmd not in allow_cmds:
            continue
        nameoff = struct.unpack_from('<I', data, at + 8)[0]
        assert 8 <= nameoff < size, f'bad load command name offset at {at:#x}'
        names.append(data[at + nameoff:at + size].split(b'\0', 1)[0])
    return names


def check_signature(path, identifier):
    subprocess.run(['codesign', '--verify', '--strict', str(path)], check=True,
                   stdout=subprocess.DEVNULL)
    detail = subprocess.check_output(['codesign', '-dvvv', str(path)],
                                     stderr=subprocess.STDOUT, text=True)
    ident = re.search(r'^Identifier=(.+)$', detail, re.M)
    cdhash = re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M)
    assert ident and ident.group(1) == identifier, f'{path.name}: identifier differs: {detail[:400]}'
    assert cdhash, f'{path.name}: missing CDHash'
    return cdhash.group(1)


def entitlements(path):
    raw = subprocess.check_output(['codesign', '-d', '--entitlements', ':-', str(path)],
                                  stderr=subprocess.DEVNULL)
    return plistlib.loads(raw)


def verify_runtime(runtime_dir, original_bluetoothd, img, report):
    runtime_dir = Path(runtime_dir)
    daemon = runtime_dir / 'bluetoothd'
    dylib = runtime_dir / 'QcaBTType0.dylib'
    bluetool = runtime_dir / 'BlueTool'
    header = runtime_dir / 'qbt_ios27_layout.h'
    for path in (daemon, dylib, bluetool, header):
        assert path.is_file(), f'missing runtime artifact: {path}'

    check_signature(daemon, 'com.apple.bluetoothd')
    check_signature(dylib, 'org.unixnu.QcaBTType0')
    check_signature(bluetool, 'com.apple.BlueTool')

    # Signed bluetoothd must preserve native identity, entitlements, and the
    # single appended LC_LOAD_DYLIB /usr/lib/QcaBTType0.dylib.
    signed = _inspect.Image(daemon)
    assert signed.uuid == ORIGINAL_UUID, f'signed bluetoothd UUID differs: {signed.uuid}'
    assert signed.subtype == 0x80000002, f'signed bluetoothd subtype differs: {signed.subtype:#x}'
    assert signed.data.count(NATIVE_DYLIB + b'\0') == 1, 'signed bluetoothd dylib load count differs'
    load_dylibs = command_names(signed.data, {0xc})
    assert load_dylibs.count(NATIVE_DYLIB) == 1, 'signed bluetoothd LC_LOAD_DYLIB differs'
    ncmds, sizeofcmds = struct.unpack_from('<II', signed.data, 16)
    assert (ncmds, sizeofcmds) == (133, 0x3898), f'signed load command header differs: {(ncmds, hex(sizeofcmds))}'
    assert entitlements(original_bluetoothd) == entitlements(daemon), \
        'signed bluetoothd entitlements differ from native 24C101'
    # Every original section and the emitted CAVE tail must be byte-identical
    # to the verified in-memory patch train (signing only adds/replaces
    # signature metadata outside these ranges).
    for section in img.sections:
        off, size = section['offset'], section['size']
        sec_type = section['flags'] & 0xff
        if not size or section['segment'] == '__LINKEDIT' or sec_type in (1, 12):
            continue  # skip signature metadata and S_ZEROFILL/S_GB_ZEROFILL
        if off + size <= len(img.data):
            assert signed.data[off:off + size] == bytes(img.data[off:off + size]), \
                f'signed bluetoothd section changed: {section["segment"]},{section["name"]}'
    cave_len = img.cursor - CAVE
    assert signed.data[signed.offset(CAVE):signed.offset(CAVE) + cave_len] == \
        bytes(img.data[img.offset(CAVE):img.offset(CAVE) + cave_len]), 'signed CAVE tail differs'

    # Signed dylib must carry the expected install name and 24C101 UUID bytes.
    assert command_names(dylib.read_bytes(), {0xd}) == [NATIVE_DYLIB], 'QcaBTType0 LC_ID_DYLIB differs'
    uuid_bytes = bytes.fromhex(ORIGINAL_UUID.replace('-', ''))
    assert uuid_bytes in dylib.read_bytes(), 'QcaBTType0 missing locked 24C101 UUID'
    assert header.read_text() == layout_header(), 'staged qbt_ios27_layout.h differs from generator'

    # Optional runtime metadata (written into the packed addon by stage_bluetooth).
    meta = runtime_dir / 'QcaBluetooth.runtime'
    if meta.is_file():
        import json
        info = json.loads(meta.read_text())
        assert info.get('build') == '24C101' and info.get('adapter_ready') is True
        assert info.get('patches') == len(report['patches'])
        assert info.get('entries') == report['entries']


def main():
    repo = Path(__file__).resolve().parents[1]
    default = repo.parents[1] / 'outputs/UniXNU_marble/inputs/system/os/usr/sbin/bluetoothd'
    ap = argparse.ArgumentParser()
    ap.add_argument('bluetoothd', nargs='?', default=str(default))
    ap.add_argument('--runtime', type=Path,
                    default=repo.parents[1] / 'outputs/UniXNU_marble/build/runtime/bluetooth',
                    help='staged signed Bluetooth runtime directory')
    ap.add_argument('--skip-runtime', action='store_true',
                    help='verify only the in-memory patch train, not staged artifacts')
    args = ap.parse_args()

    img = NativeImage(Path(args.bluetoothd))
    assert len(img.fixups) == 42948, f'unexpected chained fixup count {len(img.fixups)}'

    # 1. NATIVE_STATE is virtual zero-fill in writable __DATA, overlaps no
    # section and contains no dyld fixup.
    segment = next(s for s in img.segments if s[0] == '__DATA')
    seg_name, seg_va, seg_size, seg_off, seg_file = segment
    assert seg_va + seg_file <= NATIVE_STATE, 'NATIVE_STATE must be zero-fill __DATA'
    assert NATIVE_STATE + NATIVE_STATE_BYTES <= seg_va + seg_size, 'NATIVE_STATE exceeds __DATA'
    for section in img.sections:
        start, size = section['address'], section['size']
        assert not (max(NATIVE_STATE, start) < min(NATIVE_STATE + NATIVE_STATE_BYTES, start + size)), \
            f'NATIVE_STATE overlaps section {section}'
    assert not any(NATIVE_STATE <= a < NATIVE_STATE + NATIVE_STATE_BYTES for a in img.fixups), \
        'NATIVE_STATE unexpectedly contains a fixup'

    # 2. Model capability slots are authenticated IA rebases and map to the
    # expected native chip-id policy getters in the original image.
    expected_slots = {
        'ext_adv': 0x1004b210c, 'periodic_adv': 0x1004b2160, 'periodic_sync': 0x1004b21a0,
        'past_sender': 0x1004b21b4, 'past_recipient': 0x1004b21c8, 'ext_scan': 0x1004b2cb4,
        'enhanced_connection': 0x1004b2d0c, 'spec_adv': 0x1004b2d80, 'coded_phy': 0x1004b2bf4,
        'phy_2m': 0x1004b2c6c, 'adv_sets': 0x1004d290c,
    }
    slots = img.capability_slots()
    assert set(slots) == set(MODEL_CAPABILITIES) == set(expected_slots)
    for name, target in expected_slots.items():
        assert int(slots[name]['target'], 16) == target, f'{name}: slot target differs'

    # 3. Feature callbacks: exact prologue, tail sequence, step strings, and the
    # status/pointer parameter register used by each callback.
    strings = {0: b'initCmdReadLeLocalSupportedFeaturesCB', 1: b'initCmdReadLeAllLocalSupportedFeaturesCB'}
    for cb in FEATURE_CALLBACKS:
        kind, entry, tail = cb['kind'], cb['entry'], cb['tail']
        assert img.word(entry) == PACIBSP, f'feature{kind}: missing PACIBSP'
        assert img.word(entry + 4) == cb['displaced'], f'feature{kind}: displaced instruction differs'
        step = cb['step']
        expected = [adrp(tail, 1, 0x100a1e000), add(1, 1, step & 4095), mov_w(0, 0),
                    branch(tail + 12, NATIVE_BINDINGS['ADVANCE'], True)]
        expect_words(img, f'feature{kind} tail', tail, expected)
        assert img.data[img.offset(step):img.offset(step) + len(strings[kind]) + 1] == strings[kind] + b'\0'
    # kind0 has cbz x1 on the success path; kind1 has cbz x2. The adapter copies
    # those registers into state->parameters and copies w0 into state->status.
    assert img.word(0x10032fee8) == 0xb4000461, 'feature0 success-path x1 guard differs'
    assert img.word(0x10032fd54) == 0xb4000822, 'feature1 success-path x2 guard differs'
    # Both callbacks store the incoming LE features pointer through #0x26 from
    # 0x100cc2800, which is exactly NATIVE_BINDINGS['LE_FEATURES'].
    expect_words(img, 'feature0 LE_FEATURES store', 0x10032fef0,
                 [adrp(0x10032fef0, 19, 0x100cc2800), add(19, 19, 0x800), 0xf8026268])
    expect_words(img, 'feature1 LE_FEATURES store', 0x10032fd74,
                 [adrp(0x10032fd74, 22, 0x100cc2800), add(22, 22, 0x800), 0xf80262c9])

    # 3b. The 64-byte HCI Read Local Supported Commands bitmap is copied to
    # SUPPORT_TABLE at 0x100331ee4..f0, and descriptor support checks at
    # 0x1000655a0 and 0x10032e67c read the same base.  This bitmap is live
    # runtime state (zero in the file), so a wrong address silently makes every
    # advertising/scanning capability query return false.
    support_va = NATIVE_BINDINGS['SUPPORT_TABLE']
    assert support_va == 0x100cc2948
    expect_words(img, 'supported-commands response copy', 0x100331ee4,
                 [adrp(0x100331ee4, 23, support_va), add(23, 23, support_va & 0xfff),
                  0xad010ee2, 0xad0006e0])
    expect_words(img, 'descriptor support lookup 1', 0x1000655a0,
                 [adrp(0x1000655a0, 10, support_va), add(10, 10, support_va & 0xfff),
                  0x38696949, 0x6a08013f])
    expect_words(img, 'descriptor support lookup 2', 0x10032e67c,
                 [adrp(0x10032e67c, 10, support_va), add(10, 10, support_va & 0xfff),
                  0x38696949, 0x6a08013f])

    # 4. Verified function entries and leaf capability setters.  Exact words
    # pin both the ABI-relevant instructions and the byte destinations.
    for name, displaced in (('ADVANCE', 0xd10103ff), ('CHAIN_FAIL', 0xa9be4ff4), ('SUBMIT', 0xd10203ff)):
        va = NATIVE_BINDINGS[name]
        assert words(img, va, 2) == [PACIBSP, displaced], f'{name} entry or prologue differs'

    setter_words = {
        'SET_EXT_ADV': ([0x900045c8, 0x39040100, 0x34000080, 0x900045c8,
                         0x52800029, 0x3902e509, 0xd65f03c0], (0x100c46100, 0x100c460b9)),
        'SET_SPEC_ADV': ([0x900045c8, 0x3902e500, 0xd65f03c0], (0x100c460b9,)),
        'SET_ADV_HANDLES': ([0xf0004588, 0x3906c100, 0xd65f03c0], (0x100c411b0,)),
        'SET_ENH_CONNECTION': ([0x90004548, 0x393de900, 0xd65f03c0], (0x100c46f7a,)),
        # 0x1003b4808/0x100c4cca6 is ScanEnhancements (Apple VSC flag, fed by
        # controller slot 0xaf0); 0x1003b47ac/0x100c4cca7 is the standard HCI
        # extended scan selector used by Type0 to choose 0x2041/0x2042.
        'SET_EXT_SCAN': ([0x900044c8, 0x39329900, 0xd65f03c0], (0x100c4cca6,)),
        'SET_EXT_SCAN_HCI': ([0x900044c8, 0x39329d00, 0xd65f03c0], (0x100c4cca7,)),
        'SET_CODED_SCAN': ([0x900044c8, 0x39328500, 0xd65f03c0], (0x100c4cca1,)),
        'SET_PERIODIC_ADV': ([0xd00045a8, 0x3938c100, 0xd65f03c0], (0x100c46e30,)),
        'SET_PERIODIC_SYNC': ([0x90004d08, 0x3902c100, 0xd65f03c0], (0x100c3b0b0,)),
    }
    for name, (expected, targets) in setter_words.items():
        va = NATIVE_BINDINGS[name]
        expect_words(img, name, va, expected)
        if name == 'SET_EXT_ADV':
            assert strb_target(va, expected[0], expected[1]) == targets[0]
            assert strb_target(va + 12, expected[3], expected[5]) == targets[1]
        else:
            assert strb_target(va, expected[0], expected[1]) == targets[0]

    # 5. Native advertising capacity command: index 0xd1 is the descriptor for
    # HCI opcode 0x203b (LE Read Number of Supported Advertising Sets), and
    # ADV_START uses model+0xa0 and broadcaster+0x90 for the enabled mode.
    assert NATIVE_BINDINGS['ID_ADV_SETS'] == 0xd1
    assert img.descriptor(0x203b) == (0xd1, 0x2480), '0x203b descriptor differs'
    assert img.descriptor(0x2041) == (0xd7, 0x2520), '0x2041 descriptor differs'
    assert img.descriptor(0x2042) == (0xd8, 0x2540), '0x2042 descriptor differs'
    assert img.descriptor(0x200b) == (0xab, 0x1a04), '0x200b descriptor differs'
    # The standard scan selector ca7 gates descriptor 0xd7 at 0x10008bccc while
    # ca6 is ScanEnhancements, confirming the binding directions above.
    assert img.word(0x10008bcb0) == 0x39729929, 'ca6 load differs'
    assert img.word(0x10008bcbc) == 0x39729d08, 'ca7 load differs'
    assert img.word(0x10008bccc) == 0x360009e8, 'ca7 legacy fallback branch differs'
    # COMMAND_SUBMIT loads INIT_SUBMIT_FLAG and its tbnz bypasses the normal
    # allowed-id bitmap when the publisher marks an init-only query.
    init_flag = NATIVE_BINDINGS['INIT_SUBMIT_FLAG']
    expect_words(img, 'COMMAND_SUBMIT init flag load', 0x1000654c4,
                 [adrp(0x1000654c4, 8, init_flag & ~0xfff), add(8, 8, init_flag & 0xfff),
                  0x39400108])
    assert ADV_CAPACITY == 6 and ADV_MODE == 0x90 and NATIVE_BINDINGS['MODEL_MULTIPLE_ADV'] == 0xa0
    assert img.word(ADV_START) == PACIBSP
    assert img.word(ADV_START + 4) == 0xd10303ff
    assert img.word(0x1007d671c) == 0x39428008, 'model[0xa0] load differs'
    assert img.word(0x1007d6768) == 0x52800028 and img.word(0x1007d676c) == 0xb9009268, \
        'broadcaster[0x90] mode store differs'

    # 6. Cache destinations and byte flags live in writable __DATA.
    for name in ('CACHE_EXT_ADV', 'CACHE_EXT_SCAN', 'CACHE_SPEC_ADV',
                 'CACHE_ENH_CONNECTION', 'CACHE_PERIODIC_ADV', 'CACHE_PERIODIC_SYNC',
                 'CACHE_PAST_SEND', 'CACHE_PAST_RECV', 'CACHE_CODED_PHY', 'CACHE_PHY_2M',
                 'LE_FEATURES', 'SUPPORT_TABLE', 'INIT_SUBMIT_FLAG', 'CHAIN_CONTEXT'):
        va = NATIVE_BINDINGS[name]
        assert seg_va <= va < seg_va + seg_size, f'{name} outside __DATA: {va:#x}'

    # 7. Apply the complete patch train in memory and validate the emitted
    # adapter image, every rewrite, and the appended LC_LOAD_DYLIB.
    img.vendor_routing().volatile_root_keys().h4_shutdown().capability_adapter()
    report = img.report()
    assert report['adapter_ready'] and report['stage'] == 'native-capability-adapter'
    assert report['input_sha256'] == ORIGINAL_SHA256
    assert report['output_sha256'] == hashlib.sha256(img.data).hexdigest()
    assert CAVE <= img.cursor <= CAVE_END
    assert not any(img.data[img.offset(img.cursor):img.offset(CAVE_END)]), \
        'unused CAVE tail is no longer zero'

    entries = report['entries']
    for name, value in entries.items():
        if name in ('capability_state', 'library'):
            continue
        va = int(value, 16)
        assert CAVE <= va < img.cursor and va % 4 == 0, f'entry {name} outside emitted CAVE'

    for name, slot in MODEL_CAPABILITIES.items():
        address = MODEL_VTABLE + slot
        raw = img.fixups[address]
        new = struct.unpack_from('<Q', img.data, img.offset(address))[0]
        getter = int(entries['get_' + name], 16)
        assert new >> 32 == raw >> 32, f'{name}: authenticated high word changed'
        assert new & 0xffffffff == getter - BASE, f'{name}: slot target is not getter'
        state_address = NATIVE_STATE + CAP_OFFSETS[name]
        op, scale = (0xb9400000, 4) if name == 'adv_sets' else (0x39400000, 1)
        expected = [0xd503245f, adrp(getter, 8, state_address),
                    memory(op, 0, 8, state_address & 4095, scale), RET]
        expect_words(img, f'get_{name}', getter, expected)

    publisher = int(entries['publish'], 16)
    expect_words(img, 'publish', publisher, [PACIBSP, 0xa9bf7bfd, 0x910003fd,
        adrp(publisher, 16, NATIVE_STATE), memory(0xf9400000, 16, 16, NATIVE_STATE & 4095, 8),
        0xd63f0a1f, 0xa8c17bfd, 0xd65f0fff])

    for cb, parameter in ((FEATURE_CALLBACKS[0], 1), (FEATURE_CALLBACKS[1], 2)):
        kind, entry, tail, epilogue, displaced = (cb['kind'], cb['entry'], cb['tail'],
                                                  cb['epilogue'], cb['displaced'])
        capture = int(entries[f'features_{kind}'], 16)
        expect_words(img, f'features_{kind}', capture, [
            adrp(capture, 8, NATIVE_STATE),
            memory(0xb9000000, 0, 8, (NATIVE_STATE & 4095) + 64, 4),
            mov_w(9, kind),
            memory(0xb9000000, 9, 8, (NATIVE_STATE & 4095) + 68, 4),
            memory(0xf9000000, parameter, 8, (NATIVE_STATE & 4095) + 72, 8),
            displaced, branch(capture + 24, entry + 8)])
        assert img.word(entry + 4) == branch(entry + 4, capture)
        assert img.word(tail) == branch(tail, publisher, True)
        assert img.word(tail + 4) == branch(tail + 4, epilogue)
        assert words(img, tail + 8, 2) == [0xd503201f, 0xd503201f]

    prepare = int(entries['prepare_advertising'], 16)
    expect_words(img, 'prepare_advertising', prepare, [0xa9bf7be0,
        adrp(prepare, 16, NATIVE_STATE),
        memory(0xf9400000, 16, 16, (NATIVE_STATE & 4095) + 8, 8),
        0xd63f0a1f, 0xa8c17be0, 0xd10303ff, branch(prepare + 24, ADV_START + 8)])
    assert img.word(ADV_START + 4) == branch(ADV_START + 4, prepare)

    assert entries['capability_state'] == hex(NATIVE_STATE)
    assert entries['library'] == NATIVE_DYLIB.decode()
    ncmds, sizeofcmds = struct.unpack_from('<II', img.data, 16)
    assert ncmds == 133 and sizeofcmds == 0x3898, (ncmds, sizeofcmds)
    at = img.load_commands_end
    cmd, size, name_off, timestamp, current, compat = struct.unpack_from('<6I', img.data, at)
    assert (cmd, size, name_off, timestamp, current, compat) == (0xc, 56, 24, 2, 0x10000, 0x10000)
    assert img.data[at + 24:at + size].split(b'\0', 1)[0] == NATIVE_DYLIB

    # Every modified file byte must belong to a recorded patch.  This catches
    # accidental edits outside the audited landing points and CAVE.
    changed = {img.address(i) for i, (a, b) in enumerate(zip(img.original, img.data)) if a != b}
    covered = set(range(CAVE, img.cursor))
    for patch in report['patches']:
        va = int(patch['address'], 16)
        for i in range(4 * len(patch['patched'])):
            covered.add(va + i)
    assert changed <= covered, f'unrecorded changes at {sorted(changed - covered)[:8]}'

    runtime_cdhashes = None
    if not args.skip_runtime:
        assert args.runtime.is_dir(), f'runtime directory missing: {args.runtime}'
        verify_runtime(args.runtime, Path(args.bluetoothd), img, report)
        runtime_cdhashes = {
            'bluetoothd': check_signature(args.runtime / 'bluetoothd', 'com.apple.bluetoothd'),
            'QcaBTType0.dylib': check_signature(args.runtime / 'QcaBTType0.dylib', 'org.unixnu.QcaBTType0'),
            'BlueTool': check_signature(args.runtime / 'BlueTool', 'com.apple.BlueTool'),
        }
    print(f"PASS 24C101 static capability adapter verification "
          f"(original={ORIGINAL_SHA256}, patched={report['output_sha256']}, "
          f"entries={len(entries) - 2}, slots={len(slots)}, fixups={len(img.fixups)}, "
          f"cave={CAVE:#x}..{img.cursor:#x})")
    if runtime_cdhashes is not None:
        print(f"PASS signed runtime artifacts verification ({args.runtime}): " +
              ", ".join(f"{k} CDHash={v}" for k, v in runtime_cdhashes.items()))
    return 0


if __name__ == '__main__':
    sys.exit(main())
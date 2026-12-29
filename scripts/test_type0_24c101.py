#!/usr/bin/env python3
"""Host regression for the 24C101 QcaBTType0 native capability publisher."""
import argparse
import hashlib
import json
import os
import platform
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_ios27_24c101 import NativeImage, DESCRIPTORS, DESCRIPTOR_COUNT, layout_header

REPO = Path(__file__).resolve().parents[1]
QCA = REPO / 'shared/sources/QcaBluetooth'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', nargs='?', type=Path,
                        default=REPO.parents[1] / 'outputs/UniXNU_marble/inputs/system/os/usr/sbin/bluetoothd')
    parser.add_argument('--output', type=Path, default=QCA / 'out/type0-24c101-test')
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    image = NativeImage(args.image)
    (out / 'qbt_ios27_layout.h').write_text(layout_header())
    offset = image.offset(DESCRIPTORS)
    fixture = out / 'native-descriptors.bin'
    fixture.write_bytes(image.original[offset:offset + DESCRIPTOR_COUNT * 24])
    binary = out / 'native-type0-test'
    command = ['xcrun', 'clang', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fno-omit-frame-pointer',
               '-fsanitize=address,undefined', '-DQBT_TYPE0_TEST', '-I', str(out),
               str(QCA / 'tests/native_type0.c'), '-o', str(binary)]
    subprocess.run(command, check=True)
    env = dict(os.environ,
               ASAN_OPTIONS='detect_leaks=' + ('0' if platform.system() == 'Darwin' else '1'),
               UBSAN_OPTIONS='halt_on_error=1:print_stacktrace=1')
    result = subprocess.run([str(binary), str(fixture)], env=env, text=True, capture_output=True)
    print(result.stdout, end='')
    if result.returncode:
        raise SystemExit(result.stderr or f'Native capability test exited {result.returncode}')
    inputs = [QCA / 'userland/Type0.c', QCA / 'tests/native_type0.c',
              REPO / 'scripts/native_ios27_24c101.py']
    report = dict(passed=True, sanitizers=['address', 'undefined'], hardware_verified=False,
                  native_sha256=hashlib.sha256(image.original).hexdigest(), command=command,
                  result=result.stdout.strip(),
                  inputs={str(p.relative_to(REPO)): hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in inputs})
    (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f"PASS native_type0 24C101 host test (sha256={report['native_sha256']})")
    return 0


if __name__ == '__main__':
    sys.exit(main())
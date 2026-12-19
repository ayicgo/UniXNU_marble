#!/usr/bin/env python3
"""Build the signed 22H384 MediaCapture overlay: the H6ISP test-pattern plug-in and its enable marker."""
import argparse
import hashlib
import json
from pathlib import Path
import plistlib
import re
import subprocess
import sys

DEVICE = Path(__file__).resolve().parents[1]
SOURCES = DEVICE / 'package/MarbleCamera'
MARKER = 'MarbleCameraTestPattern'


def build(output, base_cache=None):
    output.mkdir(parents=True, exist_ok=True)
    ios = subprocess.check_output(['xcrun', '--sdk', 'iphoneos', '--show-sdk-path'], text=True).strip()
    media = output / 'mediacapture'
    media.mkdir(exist_ok=True)
    plugin = media / 'H6ISP.mediacapture'
    subprocess.run(['xcrun', 'clang', '-target', 'arm64e-apple-ios18.0', '-isysroot', ios, '-dynamiclib', '-O2',
        '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-Wno-deprecated-declarations', '-Wno-error=unused-function',
        '-Wl,-no_warn_inits', '-framework', 'Foundation', '-framework', 'CoreMedia', '-framework', 'CoreVideo',
        '-framework', 'IOKit', '-install_name', '/System/Library/MediaCapture/H6ISP.mediacapture',
        '-I', str(SOURCES), str(SOURCES / 'MarbleCameraProvider.m'), str(SOURCES / 'MarbleCameraPattern.c'),
        '-o', str(plugin)], check=True)
    subprocess.run(['codesign', '--force', '--sign', '-', '--pagesize', '4096', '--identifier',
        'org.unixnu.marble.camera', plugin], check=True)
    subprocess.run(['codesign', '--verify', '--strict', plugin], check=True)
    detail = subprocess.run(['codesign', '--display', '--verbose=4', plugin], capture_output=True, text=True, check=True).stderr
    cdhash = re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M).group(1)
    (media / MARKER).write_bytes(b'')
    directories = {'mediacapture': 'mediacapture'}
    cdhashes = [cdhash]
    if base_cache:
        for name in ('bin', 'daemons', 'xpc'):
            (output / name).mkdir(exist_ok=True)
            directories[name] = name
        probe = output / 'bin/marble-probe'
        subprocess.run(['xcrun', 'clang', '-target', 'arm64e-apple-ios18.0', '-isysroot', ios, '-O2', '-fobjc-arc', '-Wall',
            '-Wno-deprecated-declarations', '-Wno-objc-method-access', '-framework', 'Foundation',
            '-framework', 'IOKit', str(DEVICE / 'package/MarbleProbe/MarbleProbe.m'), '-o', str(probe)], check=True)
        probe_entitlements = output / 'probe.entitlements'
        probe_entitlements.write_bytes(plistlib.dumps({'com.apple.private.tcc.allow': ['kTCCServiceCamera'],
            'com.apple.private.security.no-container': True,
            'com.apple.private.avfoundation.background-camera-access': True,
            'com.apple.private.avfoundation.capture.allow': True,
            'com.apple.private.avfoundation.capture.nonstandard-client.allow': True}))
        subprocess.run(['codesign', '--force', '--sign', '-', '--pagesize', '4096', '--entitlements', probe_entitlements,
            '--identifier', 'org.unixnu.marble.probe', probe], check=True)
        detail = subprocess.run(['codesign', '--display', '--verbose=4', probe], capture_output=True, text=True, check=True).stderr
        cdhashes.append(re.search(r'^CDHash=([0-9a-f]{40})$', detail, re.M).group(1))
        job = {'Label': 'org.unixnu.marble.probe', 'ProgramArguments': ['/usr/libexec/marble-probe'], 'RunAtLoad': True,
               'UserName': 'root', 'ProcessType': 'Background'}
        (output / 'daemons/org.unixnu.marble.probe.plist').write_bytes(plistlib.dumps(job))
        sys.path.insert(0, str(DEVICE / 'ios18/source/scripts'))
        import importlib.util
        spec = importlib.util.spec_from_file_location('camera_boot_runtime', DEVICE / 'ios18/source/scripts/build-boot-runtime.py')
        runtime = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(runtime)
        cache = output / 'xpc/launchd.plist'
        runtime.merge_launchd_cache(base_cache, output / 'daemons', cache)
        cdhashes.append(runtime.sign_launchd_cache(cache)['cdhash'])
    files = {str(path.relative_to(output)): hashlib.sha256(path.read_bytes()).hexdigest()
             for relative in directories.values() for path in sorted((output / relative).rglob('*')) if path.is_file()}
    report = {'target': 'ios18', 'build': '22H384', 'directories': directories, 'files': files,
              'cdhashes': cdhashes, 'service_class': 'AppleH6CamIn', 'plugin': 'H6ISP.mediacapture', 'marker': MARKER,
              'source_sha256': {str(path.relative_to(DEVICE)): hashlib.sha256(path.read_bytes()).hexdigest()
                                for path in sorted(SOURCES.iterdir()) if path.is_file()}}
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    print(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--probe-base-cache', type=Path, help='Signed launchd cache to extend with the boot-time probe job')
    args = parser.parse_args()
    build(args.output.resolve(), args.probe_base_cache.resolve() if args.probe_base_cache else None)

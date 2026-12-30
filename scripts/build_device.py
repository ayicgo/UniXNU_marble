"""Build the marble kernel, complete runtime and RootStage image."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import os
import plistlib
import re
import runpy
import shutil
import struct
import subprocess
import sys
from target import (BUILD, DEVICE, INPUTS, KERNEL, OS_VOLUME, OUTPUT, SDK,
                    SYSTEM, WORKSPACE, IOS_TARGET, PAGE_SIZE, XNU_16K_DIR, digest, save)
import build_board as board
import kernel_toolchain as k

base = INPUTS / 'runtime'
work = BUILD / 'kernel'
runtime = BUILD / 'runtime'
system = OS_VOLUME


def _seed_archives():
    for src in (INPUTS/'kernel').glob('lib*.a'):
        dst = work / src.name
        if not dst.is_file() or src.stat().st_mtime_ns > dst.stat().st_mtime_ns:
            shutil.copy2(src, dst)

def poster_provider_table():
    cache = stock_launchd()
    register_posters(cache, None)
    directory = '/System/Library/ExtensionKit/Extensions/'
    records = []
    for bundle, entry in sorted(cache['AppExtensions'].items()):
        info = entry['_infoPlist']
        point = info.get('EXAppExtensionAttributes', {}).get('EXExtensionPointIdentifier')
        if point != 'com.apple.posterkit.provider' or not bundle.startswith(directory):
            continue
        executable = entry['_executablePath']
        if executable != bundle + '/' + info['CFBundleExecutable']:
            raise ValueError(f'Unexpected poster executable: {executable}')
        records.append('    {' + json.dumps(info['CFBundleIdentifier']) + ', ' + json.dumps(executable) + '},')
    (work / 'MarblePosterProviders.inc').write_text('\n'.join(records) + '\n')


def stock_bindings(abi, family):
    record = json.loads((abi.RECORDS / (family + '.json')).read_text())
    if record['kernelcache_sha256'] != KERNEL['kernel']['prelink']['kernelcache_sha256']:
        raise ValueError(f'{family} bindings refer to a different kernel collection')
    folder = work / family
    folder.mkdir(exist_ok=True)
    bindings = {symbol: int(value, 16) for symbol, value in record['bindings'].items()}
    objects = []
    for source in abi.emit_bindings(bindings, folder):
        obj = source.with_suffix('.o')
        abi.assemble(source, obj)
        objects.append(obj)
    return objects


def kernel_build():
    work.mkdir(parents=True, exist_ok=True)
    _seed_archives()
    board.generate(work)
    from marble_board_sources import prepare_board_sources
    prepare_board_sources(work)
    vendor_bin = SDK / 'sensor-work/registry/vendor.bin'
    vendor_inc = work / 'MarbleVendorData.inc'
    if not vendor_inc.is_file() or vendor_bin.stat().st_mtime_ns > vendor_inc.stat().st_mtime_ns:
        data = vendor_bin.read_bytes()
        lines = [f'static const uint8_t vendorBytes[{len(data)}] = {{']
        for i in range(0, len(data), 16):
            lines.append('    ' + ','.join(f'0x{b:02x}' for b in data[i:i+16]) + ',')
        lines.append('};')
        vendor_inc.write_text('\n'.join(lines) + '\n')
    poster_provider_table()
    units = list(board.board_sources())
    units.append((board.BOOT / 'MarbleExecutableDirectory27.command.json',
                  board.PKG / 'runtime/MarbleExecutableDirectory27.c'))
    units.append((None, board.PKG / 'runtime/MarbleCePageShift27.c'))
    units.append((None, board.PKG / 'runtime/MarblePathTrace27.c'))
    voice_dir = os.environ.get('MARBLE_VOICE_DIR', WORKSPACE / 'cache/marble-voice-local/packs')
    extra_units, cellular, audio_mod, abi_mod = board.prepare_cellular(work, voice_dir)
    units.extend(extra_units)
    with ThreadPoolExecutor(max_workers=8) as pool:
        objects = list(pool.map(lambda u: board.compile_unit(u, cellular, incremental=True), units))
    functions, data = audio_mod.bindings(work, work / 'MarbleCodecDevice.o', cellular[1])
    for source in abi_mod.emit_bindings({**functions, **data}, work, 'ioa2'):
        obj = source.with_suffix('.o')
        abi_mod.assemble(source, obj)
        objects.append(obj)
    objects.extend(stock_bindings(abi_mod, 'marble-boot'))
    board.archive_replace(work / 'libMarbleBoot.a', objects)
    storage_units = [(board.STORAGE / (s + '.command.json'), board.PKG / (s + '.cpp'))
                     for s in ('MarbleRootDisk', 'MarbleUfs')]
    storage_units.append((board.STORAGE / 'IOBlockStorageDevice.command.json',
                          SDK / 'marble-storage/generated/IOBlockStorageDevice.cpp'))
    with ThreadPoolExecutor(max_workers=8) as pool:
        storage_objs = list(pool.map(lambda u: board.compile_unit(u, cellular, incremental=True), storage_units))
    board.archive_replace(work / 'libMarbleStorage.a', storage_objs)
    gpu_sources = board.gpu_sources(board.PKG, board.SRC, board.SRC, work / 'NativeAdrenoAccelerator.cpp')
    gpu_records = [SDK / 'marble-gpu/obj' / (s.stem + '.command.json') for s in gpu_sources]
    with ThreadPoolExecutor(max_workers=8) as pool:
        gpu_objs = list(pool.map(lambda r: k.compile_source(r, incremental=True), gpu_records))
    gpu_objs.extend(stock_bindings(abi_mod, 'marble-gpu'))
    board.archive_replace(work / 'libMarbleGpu.a', gpu_objs)
    arm_cpu_obj = k.compile_source(board.BOOT / 'MarbleCpu.command.json',
                                   board.PKG / 'runtime/ArmCpu27.cpp', incremental=True)
    board.archive_replace(work / 'libArmCpu.a', [arm_cpu_obj])
    patched_dt = work / 'ArmDTPlatform.cpp'
    shutil.copyfile(board.SRC / 'ArmDTPlatform/ArmDTPlatform.cpp', patched_dt)
    subprocess.run(['patch', '-s', '-p0', str(patched_dt), str(DEVICE / 'patches/board/ArmDTPlatform.patch')], check=True)
    arm_dt_obj = k.compile_source(board.BOOT / 'MarbleCpu.command.json',
                                  patched_dt, incremental=False)
    board.archive_replace(work / 'libArmDTPlatform.a', [arm_dt_obj])
    core_archive = XNU_16K_DIR / 'obj/RELEASE_ARM64_BCM2837/mach.release.bcm2837.link/mach.release.bcm2837.a'
    from marble_necp import network_core
    core_archive = network_core(core_archive)
    k.link(('marble-gpu','marble-boot','marble-storage','armcpu','armdt-platform'), core_archive)
    native = work/'kernel.native.macho'
    old = KERNEL['kernel']['linked_systemos_volume_uuid'].encode()
    new = SYSTEM['images']['Cryptex1,SystemOS']['volume_uuid'].encode()
    raw = native.read_bytes()
    if old != new:
        if raw.count(old) != 1:
            raise ValueError('Kernel SystemOS volume reference must be unique')
        native.write_bytes(raw.replace(old, new))
    fileset = work/'kernel.fileset.macho'
    subprocess.run([sys.executable,DEVICE/'scripts/prelink.py','--native',native,'--work',work/'prelink','--out',fileset],check=True)
    finish_kernel(fileset)

def finish_kernel(fileset):
    import patch_swap_end as swap
    sys.path.insert(0, str(DEVICE / 'shared/sources/XnuPrelink'))
    from kc_image import Image
    collection = Image(fileset.read_bytes())
    kernel = Image(collection.data, collection.entries['com.apple.kernel'][1])
    stub = next(section for section in kernel.sections
                if section['segment'] == '__TEXT_EXEC' and section['name'] == '__swap_end')
    swap.STUB_VA = stub['va']
    if swap.STUB_VA % 4 or len(swap._emit_stub()) > stub['size']:
        raise ValueError('Invalid SwapEnd adapter reservation')
    meta = json.loads(fileset.with_suffix('.json').read_text())
    meta['swap_end'] = swap.patch_swap_end(fileset)
    meta['dyld_pins'] = dict(skipped=True, reason='XNU_NATIVE_CS_HASH_CACHE=0')
    old = b'/private/var/db/.marble-ls-bindfs-v4\0'
    fileset.write_bytes(fileset.read_bytes().replace(old,old.replace(b'v4',b'v9')))
    meta.update(ls_marker='v9',candidate_sha256=digest(fileset))
    save(fileset.with_suffix('.json'),meta)
    subprocess.run([sys.executable,DEVICE/'scripts/prepare_debug.py','--kernel',fileset,'--output',work/'kernel.release.macho'],check=True)

ANALYSIS_JOBS = {'com.apple.mediaanalysisd', 'com.apple.mediaanalysisd.service',
                 'com.apple.photoanalysisd', 'com.apple.sensorkitd'}


def register_posters(cache, files):
    metadata = system / 'System/Library/Posters/DownloadablePosterAppMetadata'
    providers = {}
    for path in metadata.glob('*.dpmb/Info.plist'):
        manifest = plistlib.loads(path.read_bytes())
        for preview in manifest['previews']:
            if preview['deviceClass'] == 'iPhone':
                providers[preview['extensionBundleIdentifier']] = manifest['CFBundleIdentifier']
    if not providers:
        raise ValueError('Missing iPhone poster metadata')
    staged = system / 'private/var/staged_system_apps'
    extensions = cache['AppExtensions']
    registered = {}
    for app, ext in re.findall(r'^    POSTER\((\w+), (\w+)\),',
                               (DEVICE / 'package/MarbleMetal.c').read_text(), re.MULTILINE):
        bundle = staged / f'{app}.app'
        source = bundle / 'Extensions' / f'{ext}.appex'
        info = plistlib.loads((source / 'Info.plist').read_bytes())
        parent = plistlib.loads((bundle / 'Info.plist').read_bytes())['CFBundleIdentifier']
        name = info['CFBundleIdentifier']
        exe = info['CFBundleExecutable']
        if (providers.get(name) != parent or not (source / exe).is_file() or
                info['EXAppExtensionAttributes']['EXExtensionPointIdentifier'] != 'com.apple.posterkit.provider'):
            raise ValueError(f'Invalid poster provider: {source}')
        target = '/System/Library/ExtensionKit/Extensions/' + source.name
        extensions[target] = dict(_executablePath=target + '/' + exe, _infoPlist=info)
        registered[name] = parent
        if files is None:
            continue
        # CoreFoundation discovers languages via .lproj directories even
        # when every string lives in the bundle's top-level .loctable files.
        for language in sorted(source.glob('*.lproj')):
            if language.is_dir():
                files[f'posters-local/{source.name}/{language.name}/'] = (0o755, b'')
        for path in sorted(source.rglob('*')):
            if not path.is_file():
                continue
            if path.is_symlink():
                raise ValueError(f'Unexpected symlink: {path}')
            rel = path.relative_to(source.parent).as_posix()
            # The large kaleidoscope textures come from the mounted, signed app.
            if path.suffix == '.art' and ext == 'KaleidoscopePoster':
                files['poster-art/' + path.name] = (0o644, struct.pack('<Q', path.stat().st_size))
            else:
                files['posters-local/' + rel] = (0o755 if path.name == exe else 0o644, path.read_bytes())
    if registered != providers:
        raise ValueError(f'Poster catalog mismatch: {providers.keys() ^ registered.keys()}')
    return sorted(registered)


def stock_launchd():
    return plistlib.loads((system/'System/Library/xpc/launchd.plist').read_bytes())


def configure_jobs(data):
    cache = stock_launchd()
    source = plistlib.loads(data)['LaunchDaemons']
    for label in ('marble.cellular', 'marble.register-webkit', 'marble.debug', 'wifi.supplicant'):
        name = 'org.unixnu.' + label
        key = '/System/Library/LaunchDaemons/' + name + '.plist'
        # The diagnostic/WebKit-registration jobs are optional runtime-addon
        # services; the 24C101 runtime addon predates them.
        if key not in source and label in ('marble.register-webkit', 'marble.debug'):
            continue
        if key in cache['LaunchDaemons'] or source[key]['Label'] != name:
            raise ValueError(f'Unexpected board service: {key}')
        cache['LaunchDaemons'][key] = source[key]
    jobs = cache['LaunchDaemons']
    for label in sorted(ANALYSIS_JOBS):
        key = '/System/Library/LaunchDaemons/' + label + '.plist'
        if jobs.pop(key)['Label'] != label:
            raise ValueError(key)
    bt_key = '/System/Library/LaunchDaemons/com.apple.BlueTool.plist'
    if bt_key in jobs:
        jobs[bt_key]['UserName'] = 'root'
        jobs[bt_key]['EnableTransactions'] = True
        jobs[bt_key]['EnablePressuredExit'] = False
        jobs[bt_key]['ThrottleInterval'] = 1
    return cache


def install_wallpapers(files, info):
    from prepare_wallpaper import wallpaper_resources
    identity = json.loads((DEVICE / 'profiles/wallpaper.json').read_text())
    resources, report = wallpaper_resources(system, identity, BUILD / 'wallpaper-cache')
    for key in list(files):
        if key.startswith(('wallpaper/', 'wp-local/')):
            del files[key]
    for key, value in resources.items():
        relative = key.removeprefix('wallpaper/')
        if key.endswith('/Wallpaper.plist'):
            metadata = plistlib.loads(value[1])
            screen = metadata['logicalScreenClass']
            folder = Path(key).parent.name
            model_specific = (folder.endswith('-' + identity['target_type'] + '.wallpaper')
                              and identity['product'] in metadata.get('productTypes', []))
            if screen != 'any' and (screen != report['screen'] or not (screen in folder or model_specific)):
                raise ValueError(f'Invalid wallpaper screen: {key}')
            for variants in metadata['assets'].values():
                for properties in variants.values():
                    for asset in properties.values():
                        if isinstance(asset, str) and asset.endswith('.ca'):
                            layer = str(Path(key).parent / asset / 'main.caml')
                            if layer not in resources:
                                raise ValueError(f'Missing wallpaper animation: {layer}')
        files['wp-local/' + relative] = value
    for language in sorted((system / 'Library/Wallpaper/Collections').glob('*.wallpaperCollection/*.lproj')):
        if language.is_dir():
            relative = language.relative_to(system / 'Library/Wallpaper')
            files[f'wp-local/{relative}/'] = (0o755, b'')
    info['wallpaper'] = report


def resign_addon_binaries(files, info, pagesize):
    """Re-sign non-Apple Mach-O binaries inside runtime.gpuaddon at pagesize and update retired/added CDHashes."""
    hal_prefixes = ('haptics-hal/', 'wired-hal/')
    hal_driver = 'MarbleHaptics.driver/'
    bundle_prefix = 'addons/NativeAdrenoMetal.bundle/'
    rebuilt_skip = {
        bundle_prefix + 'NativeAdrenoMetal',
        bundle_prefix + 'MarblePhoneUI.dylib',
        bundle_prefix + 'MarblePowerThreads.dylib',
    }
    retired = set()
    added = set()
    import tempfile
    with tempfile.TemporaryDirectory(prefix='resign-', dir=runtime) as td:
        tmp = Path(td)
        hal_bins = [k for k in files
                    if any(k == p + hal_driver + 'MarbleHaptics' for p in hal_prefixes)]
        if hal_bins:
            for key in hal_bins:
                mode, data = files[key]
                probe = tmp / ('old-' + Path(key).name)
                probe.write_bytes(data)
                probe.chmod(mode or 0o755)
                old_info = subprocess.run(['codesign', '--display', '--verbose=4', str(probe)],
                                          capture_output=True, text=True, check=True).stderr
                old_hash_m = re.search(r'^CDHash=([0-9a-f]{40})$', old_info, re.M)
                if not old_hash_m:
                    raise RuntimeError(f'Missing codesign CDHash for {key}:\n{old_info}')
                retired.add(bytes.fromhex(old_hash_m.group(1)))
            from build_marble_haptics import build_driver
            def sdk_path(name):
                return Path(subprocess.check_output(
                    ['xcrun', '--sdk', name, '--show-sdk-path'], text=True).strip())
            cdhash = build_driver(tmp, sdk_path('iphoneos'), sdk_path('macosx'))
            added.add(bytes.fromhex(cdhash))
            fresh = tmp / 'MarbleHaptics.driver'
            for old in list(files):
                if old.startswith(tuple(p + hal_driver for p in hal_prefixes)):
                    del files[old]
            for path in fresh.rglob('*'):
                if path.is_file():
                    rel = str(path.relative_to(fresh))
                    mode = 0o755 if rel == 'MarbleHaptics' else 0o644
                    files['wired-hal/' + hal_driver + rel] = (mode, path.read_bytes())
        for key in sorted(files):
            if key not in files:
                continue
            if key in rebuilt_skip:
                continue
            if key.startswith(hal_prefixes):
                continue
            mode, data = files[key]
            if len(data) < 4 or data[:4] not in (b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xbe\xba\xfe\xca'):
                continue
            bin_path = tmp / Path(key).name
            bin_path.write_bytes(data)
            bin_path.chmod(mode or 0o755)
            old_info = subprocess.run(['codesign', '--display', '--verbose=4', str(bin_path)],
                                      capture_output=True, text=True, check=True).stderr
            old_hash_m = re.search(r'^CDHash=([0-9a-f]{40})$', old_info, re.M)
            id_m = re.search(r'^Identifier=(.+)$', old_info, re.M)
            ps_m = re.search(r'^Page size=(\d+)$', old_info, re.M)
            if not old_hash_m or not id_m or not ps_m:
                raise RuntimeError(f'Missing codesign metadata for {key}:\n{old_info}')
            if int(ps_m.group(1)) == pagesize:
                continue
            ent = subprocess.run(['codesign', '-d', '--xml', '--entitlements', '-', str(bin_path)],
                                 capture_output=True, check=True).stdout
            cmd = ['codesign', '--force', '--sign', '-', '--pagesize', str(pagesize), '--identifier', id_m.group(1)]
            if ent.strip():
                ent_path = tmp / (Path(key).name + '.entitlements.plist')
                ent_path.write_bytes(ent)
                cmd += ['--entitlements', str(ent_path)]
            cmd.append(str(bin_path))
            subprocess.run(cmd, check=True)
            subprocess.run(['codesign', '--verify', '--strict', str(bin_path)], check=True)
            new_info = subprocess.run(['codesign', '--display', '--verbose=4', str(bin_path)],
                                      capture_output=True, text=True, check=True).stderr
            if not re.search(rf'^Page size={pagesize}$', new_info, re.M):
                raise RuntimeError(f'Expected Page size={pagesize} after resigning {key}')
            new_hash = re.search(r'^CDHash=([0-9a-f]{40})$', new_info, re.M).group(1)
            retired.add(bytes.fromhex(old_hash_m.group(1)))
            added.add(bytes.fromhex(new_hash))
            files[key] = (mode, bin_path.read_bytes())
            print(f'resigned {pagesize}: {key} {old_hash_m.group(1)[:12]} -> {new_hash[:12]}', flush=True)
    return retired, added


def runtime_build(compiler):
    from prepare_phone_resources import unpack_addon
    from marble_native_metal import NM_REPO, build_plugin, pack_addon, sign_binary
    runtime.mkdir(parents=True, exist_ok=True)
    files = unpack_addon(base/'runtime.gpuaddon')
    # A device dump must replace the whole WCN6855 set together, including the M16T BDF.
    wifi_root = Path('firmware/ath11k/WCN6855/hw2.1')
    if (INPUTS / wifi_root).is_dir():
        for name in ('amss.bin', 'board-2.bin', 'm3.bin', 'regdb.bin'):
            key = str(wifi_root / name)
            blob = (INPUTS / key).read_bytes()
            if not blob:
                raise ValueError(f'Empty Wi-Fi firmware file: {key}')
            files[key] = (files[key][0], blob)
    model = KERNEL['ui_identity']['target_type']
    for resource in (f'System/Library/EventTimingProfiles/{model}.Default.plist',
                     f'System/Library/EventTimingProfiles/{model}.Touch.plist',
                     f'Library/Audio/Tunings/{model}/Haptics/hapticengineconfig.plist'):
        if not (system/resource).is_file():
            raise FileNotFoundError(system/resource)
    # Keep the hardware HAL, use stock timing and audio tuning on the system volume.
    for key in list(files):
        if key.startswith(('event-timing/', 'haptics-tunings/')):
            del files[key]
    info = json.loads((base/'report.json').read_text())
    resigned_retired, resigned_added = resign_addon_binaries(files, info, PAGE_SIZE)
    install_wallpapers(files, info)
    for key in list(files):
        if key.startswith('haptics-hal/'):
            entry = files.pop(key)
            if key.startswith('haptics-hal/MarbleHaptics.driver/'):
                files[key.replace('haptics-hal/', 'wired-hal/')] = entry
    hal = system/'System/Library/Audio/Plug-Ins/HAL'
    if not hal.is_dir():
        raise FileNotFoundError(hal)
    for path in hal.rglob('*'):
        if path.is_file():
            files['wired-hal/'+str(path.relative_to(hal))] = (path.stat().st_mode & 0o777, path.read_bytes())
    required = {
        'bin/marble-cellular', 'bin/unixnu-wpa_supplicant',
        'daemons/org.unixnu.wifi.supplicant.plist',
        'wired-hal/MarbleHaptics.driver/MarbleHaptics',
        'wp-local/DefaultWallpapers~iphone.plist',
    }
    required.update('firmware/ath11k/WCN6855/hw2.1/' + name for name in
                    ('amss.bin', 'board-2.bin', 'm3.bin', 'regdb.bin'))
    if required - files.keys():
        raise ValueError(f'Missing board services: {sorted(required - files.keys())}')
    bundle = 'addons/NativeAdrenoMetal.bundle/'
    nm_bundle = build_plugin(BUILD/'metal')
    for key in list(files):
        if key.startswith(bundle):
            rel = key[len(bundle):]
            if rel == 'Info.plist' or rel == 'air-cache.nmpack' or (rel.startswith('Marble') and rel.endswith('.dylib')):
                dst = nm_bundle/rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                dst.write_bytes(files[key][1])
                dst.chmod(files[key][0])
            files.pop(key)
    seed = runtime/'air-cache-system.nmpack'
    seed_report = json.loads(seed.with_suffix('.json').read_text())
    if (seed_report.get('native_msaa') is not False or seed_report['build'] != SYSTEM['build']
            or seed_report.get('volume_uuid') != SYSTEM['images']['OS']['volume_uuid']
            or digest(seed) != seed_report['sha256'] or
            seed_report['compiler'] != digest(compiler)):
        raise ValueError('System shader cache mismatch')
    shutil.copyfile(seed, nm_bundle/'air-cache.nmpack')
    info['seed_sha256'] = digest(nm_bundle/'air-cache.nmpack')
    from build_phone_ui import build_phone_ui_dylib
    sdk = subprocess.check_output(['xcrun','--sdk','iphoneos','--show-sdk-path'],text=True).strip()
    ui = build_phone_ui_dylib(runtime, nm_bundle, sdk)
    ui_hash = sign_binary(ui, 'org.unixnu.marble.phone-ui', pagesize=PAGE_SIZE)
    subprocess.run(['xcrun', 'install_name_tool', '-change',
                    '/System/Library/Frameworks/Foundation.framework/Foundation',
                    '@loader_path/MarblePhoneUI.dylib', nm_bundle/'NativeAdrenoMetal'], check=True)
    exe = nm_bundle/'MarblePowerThreads.dylib'
    subprocess.run(['xcrun','--sdk','iphoneos','clang','-target',IOS_TARGET,
                    '-dynamiclib','-Os','-Wall','-Werror','-install_name','@rpath/'+exe.name,
                    DEVICE/'package/runtime/MarblePowerThreads.c','-o',exe],check=True)
    identity = sign_binary(exe,'org.unixnu.marble.power-threads', pagesize=PAGE_SIZE)
    nm_rev = subprocess.check_output(['git', '-C', NM_REPO, 'rev-parse', '--short', 'HEAD'], text=True).strip()
    save(nm_bundle/'gpu-build.json', dict(build=SYSTEM['build'], driver='NativeAdrenoMetalV2',
                                          native_metal_commit=nm_rev, abi='submit-manifest',
                                          zero_vulkan=True, phone_ui_cdhash=ui_hash))
    nm_cdhash = sign_binary(nm_bundle, 'org.blu-sharky.NativeAdrenoMetal', pagesize=PAGE_SIZE)
    for path in sorted(nm_bundle.rglob('*')):
        if path.is_file():
            rel = path.relative_to(nm_bundle).as_posix()
            mode = 0o755 if (rel == 'NativeAdrenoMetal' or rel.endswith('.dylib')) else 0o644
            files[bundle + rel] = (mode, path.read_bytes())
    cache = configure_jobs(files['xpc/launchd.plist'][1])
    from marble_ssh import install_ssh
    install_ssh(files, cache, resigned_added)
    info['poster_providers'] = register_posters(cache, files)
    path = runtime/'launchd.plist'
    path.write_bytes(plistlib.dumps(cache,sort_keys=False))
    subprocess.run(['plutil','-convert','binary1',path],check=True)
    assert plistlib.loads(path.read_bytes()) == cache
    boot = runpy.run_path(str(SDK/'tree/scripts/build-boot-runtime.py'))
    sig_path = path.with_suffix('.plist.sig')
    subprocess.run(['codesign', '--force', '--sign', '-', '--pagesize', str(PAGE_SIZE),
                    '--digest-algorithm', 'sha256', '--identifier', 'org.unixnu.wifi.launchd-cache',
                    '--detached', sig_path, path], check=True)
    sig = dict(cdhash=boot['verified_cdhash'](path, sig_path),
               detached_signature_sha256=digest(sig_path))
    for item in (path, sig_path):
        files['xpc/'+item.name] = (0o644,item.read_bytes())
    retired = {bytes.fromhex(info['launchd_signature']['cdhash']),
               bytes.fromhex(info['phone_ui_cdhash']),
               bytes.fromhex(info['cdhash'])} | resigned_retired
    for section in (info,info['cellular']):
        section['launchd'].update(output_sha256=digest(path),removed_jobs=sorted(ANALYSIS_JOBS),
                                  original_entries_preserved=False)
    info['cellular']['signature'] = info['launchd_signature'] = sig
    owner = runtime/'owner.trustcache'
    tc = base/'owner.trustcache'
    records = {r[0] for r in struct.iter_unpack('24s',tc.read_bytes()[24:])}
    assert retired <= {row[:20] for row in records}, f'Retired CDHashes missing from trustcache: {len(retired - {row[:20] for row in records})}'
    records = {row for row in records if row[:20] not in retired}
    for h in resigned_added:
        records.add(h + bytes([2,0,0,0]))
    from stage_marble_bluetooth import stage_bluetooth
    bt_cdhashes = stage_bluetooth(runtime, system, files)
    isp_src = DEVICE/'package/mediacapture'
    isp_out = runtime/'ISP.mediacapture'
    subprocess.run(['xcrun','--sdk','iphoneos','clang','-target',IOS_TARGET,
                    '-isysroot',sdk,'-dynamiclib','-Os','-fblocks','-Wno-deprecated-declarations',
                    '-install_name','/System/Library/MediaCapture/ISP.mediacapture',
                    '-framework','CoreFoundation','-framework','CoreMedia','-framework','CoreVideo',
                    '-framework','IOKit','-framework','Foundation','-lobjc',
                    *[str(x) for x in sorted(isp_src.glob('*.c'))],'-o',str(isp_out)],check=True)
    isp_cdhash = sign_binary(isp_out, 'com.unixnu.marble.mediacapture', pagesize=PAGE_SIZE)
    files['mediacapture/ISP.mediacapture'] = (0o755, isp_out.read_bytes())
    for h in (identity, ui_hash, nm_cdhash, sig['cdhash'], isp_cdhash, *bt_cdhashes):
        records.add(bytes.fromhex(h)+bytes([2,0,0,0]))
    body = b''.join(sorted(records))
    owner.write_bytes(struct.pack('<I16sI',2,hashlib.sha256(body).digest()[:16],len(records))+body)
    addon = runtime/'runtime.gpuaddon'
    pack_addon([(key,*v) for key,v in sorted(files.items())],addon)
    info.pop('ui_flags', None)
    info.update(files=len(files),page_size=PAGE_SIZE,cdhash=nm_cdhash,native_metal_commit=nm_rev,
                power_threads_cdhash=identity,phone_ui_cdhash=ui_hash,
                addon_sha256=digest(addon),trust_cache_sha256=digest(owner))
    save(runtime/'report.json',info)

def pack():
    from pack_device import pack as assemble
    assemble(work / 'kernel.release.macho', runtime, OUTPUT)


def build():
    from prepare_shaders import prepare
    runtime.mkdir(parents=True, exist_ok=True)
    from marble_native_metal import build_air_precompiler
    compiler = build_air_precompiler(BUILD/'metal-host')
    prepare(runtime, compiler)
    kernel_build()
    runtime_build(compiler)
    pack()


if __name__ == '__main__':
    build()

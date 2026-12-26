"""Compile the shared graphics stack against the board kernel SDK."""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import shlex
import re
import shutil
import subprocess
from pathlib import Path

from target import BUILD as WORK, SDK as ROOT, DEVICE, WORKSPACE, KERNEL, PAGE_SIZE, XNU_16K_DIR

TREE = ROOT / 'tree'
BUILD = TREE / 'build'
OUT = WORK / 'kernel'
SHARED = DEVICE / 'shared/sources'
NAME = 'mach.release.bcm2837'
BASE = XNU_16K_DIR / 'obj/RELEASE_ARM64_BCM2837'
LINK = BASE / (NAME + '.link')


# The SDK records absolute paths from the machine which compiled XNU.
# Relocate by tree role, independent of its checkout and product version.
_RECIPE = json.loads((ROOT/'marble-boot/obj/MarbleCpu.command.json').read_text())
_SAVED_ROOT = _RECIPE['directory'].split('/tree/build/')[0]
_SAVED_WORKSPACE = _SAVED_ROOT.split('/outputs/')[0]


def relocate(value):
    value = value.replace(_SAVED_ROOT, str(ROOT)).replace(_SAVED_WORKSPACE, str(WORKSPACE))
    old_obj = str(BUILD / 'xnu/ios-release-obj')
    new_obj = str(XNU_16K_DIR / 'obj')
    old_dev_obj = str(BUILD / 'xnu/ios-obj')
    value = value.replace(old_obj, new_obj).replace(old_dev_obj, new_obj)
    xnu_src = str(XNU_16K_DIR / 'source')
    value = re.sub(re.escape(str(ROOT)) + r'/xnu-work/[^/]+(?=/|$)', xnu_src, value)
    value = re.sub(re.escape(str(ROOT)) + r'/xnu(?=/|$)', xnu_src, value)
    value = value.replace(str(TREE / '.cache/xnu-work'), xnu_src)
    value = re.sub(re.escape(str(DEVICE)) + r'/[^/]+/sources/', str(SHARED) + '/', value)
    value = re.sub(re.escape(str(DEVICE)) + r'/package/[^/]+-(display|runtime)/',
                   str(DEVICE) + r'/package/\1/', value)
    return (value.replace(str(TREE/'kits/marble'), str(DEVICE/'package'))
            .replace(str(TREE/'kits') + '/', str(SHARED) + '/')
            .replace(str(TREE/'drivers') + '/', str(SHARED) + '/')
            .replace(str(TREE/'.cache/xnu-work'), xnu_src))


def depfile_paths(depfile):
    text = depfile.read_text().replace('\\\n', ' ')
    _, sep, rhs = text.partition(':')
    if not sep:
        return []
    paths = []
    token = []
    it = iter(rhs)
    for ch in it:
        if ch == '\\':
            nxt = next(it, '')
            if nxt in (' ', '\t', '#', '\\'):
                token.append(nxt)
            else:
                token.append(ch)
                if nxt:
                    token.append(nxt)
        elif ch in (' ', '\t', '\r', '\n'):
            if token:
                paths.append(Path(''.join(token)))
                token.clear()
        else:
            token.append(ch)
    if token:
        paths.append(Path(''.join(token)))
    return paths


def needs_compile(source, target, depfile, stamp, signature):
    if not target.is_file() or not depfile.is_file() or not stamp.is_file():
        return True
    if stamp.read_text().strip() != signature:
        return True
    target_mtime = target.stat().st_mtime_ns
    if not source.is_file() or source.stat().st_mtime_ns > target_mtime:
        return True
    for dep in depfile_paths(depfile):
        if not dep.is_file() or dep.stat().st_mtime_ns > target_mtime:
            return True
    return False


def compile_source(record, override=None, extra=(), late_init=False, audio_slots=None, incremental=False):
    recipe = json.loads(record.read_text())
    original = Path(recipe['source'])
    group = original.parent.name
    source = (DEVICE/'package' if group == 'marble' else SHARED/group)/original.name
    if original.stem == 'NativeAdrenoAccelerator':
        source = OUT/original.name
        text = (SHARED/'Adreno740'/original.name).read_text().replace(
            '../AdrenoMetal/OriginalAcceleratorABI.h', 'OriginalAcceleratorABI.h')
        if not source.is_file() or source.read_text() != text:
            source.write_text(text)
    source = override or source
    obj = OUT/(source.stem + '.o')
    is_late = late_init or source.stem in ('MarbleBacklight', 'NativeAdrenoAccelerator', 'NativeLegacyDisplay', 'NativeGOPPresenter')
    final_obj = obj.with_suffix('.late.o') if is_late else obj
    depfile = OUT/(source.stem + '.d')
    stamp = OUT/(source.stem + '.flags')
    # Historical compile records defined two targets at once.
    major = KERNEL['ipsw']['version'].split('.')[0]
    flags = []
    for arg in recipe['arguments']:
        define = re.fullmatch(r'-DMARBLE_IOS([0-9]+)(?:_GPU)?', arg.partition('=')[0])
        if define and define[1] != major:
            continue
        if arg.startswith('-DXNU_NATIVE_CS_HASH_CACHE='):
            flags.append('-DXNU_NATIVE_CS_HASH_CACHE=0')
            continue
        flags.append(relocate(arg))
    if '-DXNU_ARM64_16K_PAGES=1' not in flags:
        flags.append('-DXNU_ARM64_16K_PAGES=1')
    flags[1:1] = ['-I', str(OUT)]
    flags[flags.index(relocate(str(original)))] = str(source)
    flags[flags.index('-o') + 1] = str(obj)
    flags.extend(extra)
    cwd = relocate(recipe['directory'])
    if audio_slots is None:
        flags += ['-MMD', '-MF', str(depfile)]
    signature = hashlib.sha256(json.dumps([flags, cwd, is_late, audio_slots is not None]).encode()).hexdigest()
    if incremental and audio_slots is None and not needs_compile(source, final_obj, depfile, stamp, signature):
        return final_obj
    if audio_slots is not None:
        from build_ioaudio import compile_driver
        compile_driver(flags, cwd, audio_slots, obj)
    else:
        with obj.with_suffix('.log').open('w') as log:
            result = subprocess.run(flags, cwd=cwd, stdout=log, stderr=log)
        if result.returncode:
            raise RuntimeError(obj.with_suffix('.log').read_text()[:1200])
        stamp.write_text(signature + '\n')
    if is_late:
        objcopy = os.environ.get('MARBLE_LLVM_BIN', '').rstrip('/')
        objcopy = (objcopy + '/llvm-objcopy') if objcopy else (
            shutil.which('llvm-objcopy') or '/opt/homebrew/opt/llvm/bin/llvm-objcopy')
        subprocess.run([objcopy, '--remove-section=__DATA,__mod_init_func',
                        '--globalize-symbol=__GLOBAL__sub_I_' + source.name, obj, final_obj], check=True)
        return final_obj
    return obj


def link(families=('marble-gpu', 'marble-boot'), core=None):
    def saved(ext):
        return LINK/(NAME + '.' + ext)
    flags = shlex.split(relocate((BASE/'.LDFLAGS').read_text().strip('\0\n')))[1:]
    flags = ['-Wl,-object_path_lto,' + str(OUT/'lto.o') if 'object_path_lto' in s else s for s in flags]
    exports = str(ROOT / 'board-release.exports')
    flags = [f'-Wl,-exported_symbols_list,{exports}' if s.startswith('-Wl,-exported_symbols_list,') else s for s in flags]
    archives = relocate(saved('linkarchives').read_text())
    for family in families:
        for base_dir in {str(BUILD / family) + '/', str((BUILD / family).resolve()) + '/'}:
            archives = archives.replace(base_dir, str(OUT) + '/')
    for stale in (str(BUILD), str(BUILD.resolve())):
        for family in families:
            if f'{stale}/{family}/' in archives:
                raise RuntimeError(f'Unrelocated archive path in linkarchives: {stale}/{family}')
    # Give ld the arm64e.kernel subtype before it opens the archives.
    subprocess.run(['xcrun', '--sdk', 'iphoneos', 'clang', '-arch', 'arm64e', '-mkernel', '-xc',
                    '-c', '/dev/null', '-o', OUT/'abi.o'], check=True)
    # An explicit section keeps the display ABI adapter independent of linker padding.
    swap_space = OUT/'swap_end.reserved'
    swap_space.write_bytes(bytes(256))
    subprocess.run(['xcrun', '--sdk', 'iphoneos', 'clang', *flags, OUT/'abi.o',
                    '-Wl,-sectcreate,__TEXT_EXEC,__swap_end,' + str(swap_space),
                    '-Wl,-sectalign,__TEXT_EXEC,__swap_end,10',
                    '-Wl,-force_load,' + str(core or saved('a')),
                    *shlex.split(archives), '-o', OUT/'kernel.unstripped'], cwd=TREE, check=True)
    subprocess.run(['xcrun', 'strip', '-S', OUT/'kernel.unstripped', '-o', OUT/'kernel.native.macho'], check=True)

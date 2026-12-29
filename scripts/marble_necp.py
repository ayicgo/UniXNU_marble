"""Rebuild the XNU core with standalone signing-ID conditions respected."""
import json
import shutil
import subprocess
from target import DEVICE, XNU_16K_DIR, BUILD


def network_core(archive):
    obj = archive.parent.parent
    src = XNU_16K_DIR / 'source/bsd/net/necp.c'
    patch = DEVICE / 'patches/network/necp-signing-id.patch'
    record = obj / 'bsd/RELEASE/necp.o.json'
    filelist = obj / 'ltolink.filelist'
    exports = obj / 'justlto_all.exp'
    out = BUILD / 'network-core'
    out.mkdir(exist_ok=True)
    core = out / archive.name
    inputs = [src, patch, record, filelist, exports, archive, __file__]
    from pathlib import Path
    if core.exists() and all(Path(f).stat().st_mtime_ns < core.stat().st_mtime_ns for f in inputs):
        return core
    source = out / 'necp.c'
    shutil.copyfile(src, source)
    subprocess.run(['patch', '-s', '-F0', str(source), str(patch)], check=True)
    cmd = json.loads(record.read_text().strip().rstrip(','))
    args = cmd['arguments']
    args[args.index(cmd['file'])] = str(source)
    args[args.index('-o') + 1] = str(out / 'necp.o')
    subprocess.run(args + ['-iquote', str(src.parent)], cwd=cmd['directory'], check=True)
    files = filelist.read_text().splitlines()
    files[files.index(str(record.with_suffix('')))] = str(out / 'necp.o')
    (out / 'objects').write_text('\n'.join(files) + '\n')
    lto = out / 'justlto_new.o'
    subprocess.run(['xcrun', 'clang++', '-arch', 'arm64e', '-miphoneos-version-min=27.2',
                    '-nostdlib', '-r', 'nonlto.o', '-Wl,-filelist,' + str(out / 'objects'),
                    '-Wl,-mllvm,-inline-threshold=100', '-Wl,-exported_symbols_list,' + str(exports),
                    '-Wl,-object_path_lto,' + str(lto), '-o', str(out / 'linked.o')], cwd=obj, check=True)
    tmp = out / 'core.tmp.a'
    shutil.copyfile(archive, tmp)
    subprocess.run(['xcrun', 'ar', 'd', str(tmp), 'justlto.o'], check=True)
    subprocess.run(['xcrun', 'ar', 'rs', str(tmp), str(lto)], check=True)
    tmp.replace(core)
    return core

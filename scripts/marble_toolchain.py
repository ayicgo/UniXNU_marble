"""Local workspace toolchain lookup for the FOX marble build."""
import os
from pathlib import Path
import shutil

DEVICE = Path(__file__).resolve().parents[1]
WORKSPACE = DEVICE.parents[1]
BIN = WORKSPACE / 'tools/marble-build/bin'


def tool_bin() -> Path:
    if BIN.is_dir() and any(BIN.iterdir()):
        return BIN
    return Path('/opt/homebrew/bin')


def _find(name: str, candidates) -> Path:
    for directory in candidates:
        if not directory:
            continue
        path = Path(directory) / name
        if path.is_file() and os.access(path, os.X_OK):
            return path
    found = shutil.which(name)
    if found:
        return Path(found)
    raise FileNotFoundError(f'Required tool not found: {name} (set MARBLE_TOOLCHAIN_BIN)')


def llvm_bin() -> Path:
    env = os.environ.get('MARBLE_LLVM_BIN')
    ext = os.environ.get('MARBLE_TOOLCHAIN_BIN')
    return _find('llvm-objcopy', (env, ext, BIN, '/opt/homebrew/opt/llvm/bin')).parent


def lld_bin() -> Path:
    env = os.environ.get('MARBLE_LLD_BIN')
    ext = os.environ.get('MARBLE_TOOLCHAIN_BIN')
    return _find('ld.lld', (env, ext, BIN, '/opt/homebrew/opt/lld/bin')).parent


def tool(name: str) -> Path:
    env = os.environ.get('MARBLE_LLVM_BIN')
    ext = os.environ.get('MARBLE_TOOLCHAIN_BIN')
    return _find(name, (ext, BIN, env, '/opt/homebrew/opt/llvm/bin'))


def path_with_tools() -> str:
    values = [str(tool_bin()), str(llvm_bin()), str(lld_bin()), os.environ.get('PATH', '')]
    return os.pathsep.join(value for value in values if value)


def rust_env(env=None):
    env = dict(os.environ if env is None else env)
    shared = WORKSPACE.parent
    env.setdefault('RUSTUP_HOME', str(shared / 'toolchains/rust-1.98/rustup'))
    env.setdefault('CARGO_HOME', str(shared / 'toolchains/rust-1.98/cargo'))
    env.setdefault('RUSTUP_TOOLCHAIN', '1.98.0-aarch64-apple-darwin')
    env['PATH'] = os.pathsep.join([str(tool_bin()), env.get('PATH', '')])
    return env


def libusb_file() -> Path:
    candidates = (
        os.environ.get('LIBUSB1_PATH'),
        WORKSPACE / 'tools/marble-build/lib/libusb-1.0.dylib',
        WORKSPACE.parent / 'toolchains/libusb/lib/libusb-1.0.dylib',
        Path('/opt/homebrew/lib/libusb-1.0.dylib'),
        Path('/usr/local/lib/libusb-1.0.dylib'),
    )
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    raise FileNotFoundError('libusb-1.0.dylib not found (set LIBUSB1_PATH)')


def openssl_prefix() -> Path:
    candidates = (
        os.environ.get('MARBLE_OPENSSL_PREFIX'),
        WORKSPACE.parent / 'toolchains/openssl3/openssl@3/3.5.9',
        Path('/opt/homebrew/opt/openssl@3'),
        Path('/usr/local/opt/openssl@3'),
        Path('/usr'),
    )
    for candidate in candidates:
        if candidate and (Path(candidate) / 'include/openssl/opensslv.h').is_file():
            return Path(candidate)
    return Path('/usr')


def fastboot_tool() -> Path:
    return Path(shutil.which('fastboot') or '/opt/homebrew/share/android-commandlinetools/platform-tools/fastboot')


def libusb_find_library(_name=None):
    return str(libusb_file())
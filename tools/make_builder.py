#!/usr/bin/env python3
"""The builder's download, for Windows or Linux: everything a player needs to turn their own ROM into phantom.vpk.

usage: make_builder.py windows|linux OUT_DIR [--kit build-vita/kit] [--archive]

With --archive, also what is put on the Releases page, beside OUT_DIR: PhantomVita-Builder-Windows.zip or
PhantomVita-Builder-Linux.tar.gz, holding OUT_DIR as a folder named PhantomVita-Builder.

OUT_DIR/
  builder/      the builder (Python: builder/phantom_builder)
  kit/          tools/make_kit.py's: everything of ours already compiled (cmake --build build-vita --target ph_kit)
  recomp/       upstream's recompiler built for that system, and its config for the supported release
  toolchain/    VitaSDK's toolchain for that system, the snapshot the kit is built with, without what is not used
  python/       (Windows) Python's embeddable package, so nothing has to be installed
  README.txt, LICENSE, NOTICE.md, the launcher
  SHA256SUMS.txt

Nothing in it comes from a ROM. What is downloaded is pinned and checked against its SHA-256; it is kept in
~/toolchains/cache. The Windows recompiler is built with llvm-mingw (~/toolchains).
"""
import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

SOURCE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.expanduser('~/toolchains/cache')
LLVM_MINGW = os.path.expanduser('~/toolchains/llvm-mingw-20261215-ucrt-ubuntu-22.04-x86_64')
# The toolchain the Vita build (and so the kit) is made with: its Linux and Windows builds have the same components.
SDK_RELEASE = 'https://github.com/vitasdk/autobuilds/releases/download/sdk-snapshot-20261128.981.1/'
SDK = {'linux': 'vitasdk-x86_64-linux-gnu-2026-11-28_14-17-52.tar.bz2',
       'windows': 'vitasdk-x86_64-w64-mingw32-2026-11-28_14-37-52.tar.bz2'}
PYTHON = ('https://www.python.org/ftp/python/3.13.17/python-3.13.17-embed-amd64.zip',
          '9e35319bffedab8b36ad44d8f377cb4f1733bcec257a0b6d04d94f01486ddb38')
# Not used by the builder: the debugger, LTO, coverage, the package manager, documentation, samples, host headers.
SDK_DROP = ['share', 'include', 'etc', 'lib/gcc/arm-vita-eabi/15.2.0/plugin', 'lib/gcc/arm-vita-eabi/15.2.0/install-tools',
            'bin/include', 'bin/libmakepkg']
SDK_DROP_NAMES = ('gdb', 'lto-dump', 'lto1', 'gcov', 'gprof', 'arm-vita-eabi-run', 'vdpm', 'vita-makepkg',
                  'vita-libs-gen', 'vita-nid-check', 'vita-elf-export', 'pkg-config', 'pkgconf')
RECOMP = ['engine/recompiler/src/' + n for n in ('analysis.cpp', 'decode.cpp', 'emit.cpp', 'program.cpp', 'main.cpp')] + \
    ['engine/common/src/' + n for n in ('blz.cpp', 'rom.cpp', 'sha1.cpp', 'known_roms.cpp', 'game_registry.cpp')] + \
    ['games/ph/game/known_roms.cpp']


def fetch(url, sha256=None, sums_url=None):
    """A pinned download, from the cache if there; checked against sha256 or the release's SHA256SUMS."""
    os.makedirs(CACHE, exist_ok=True)
    name = url.rsplit('/', 1)[1]
    path = os.path.join(CACHE, name)
    if not os.path.exists(path):
        print('make_builder: downloading', name)
        urllib.request.urlretrieve(url, path + '.part')
        os.replace(path + '.part', path)
    if sums_url and not sha256:
        sums = urllib.request.urlopen(sums_url, timeout=60).read().decode()
        sha256 = next(line.split()[0] for line in sums.splitlines() if line.strip().endswith(name))
    digest = hashlib.sha256(open(path, 'rb').read()).hexdigest()
    if digest != sha256:
        os.remove(path)
        sys.exit('make_builder: %s is not what was pinned (%s)' % (name, digest))
    return path


def toolchain(system, out):
    tar = fetch(SDK_RELEASE + SDK[system], sums_url=SDK_RELEASE + 'SHA256SUMS')
    tmp = out + '.tmp'
    shutil.rmtree(tmp, ignore_errors=True)
    with tarfile.open(tar) as t:
        t.extractall(tmp, filter='tar') if hasattr(tarfile, 'data_filter') else t.extractall(tmp)
    sdk = os.path.join(tmp, 'vitasdk')
    for d in SDK_DROP:
        shutil.rmtree(os.path.join(sdk, d), ignore_errors=True)
    for folder, dirs, files in os.walk(sdk):
        for f in files:
            if any(n in f for n in SDK_DROP_NAMES):
                os.remove(os.path.join(folder, f))
    os.replace(sdk, out)
    shutil.rmtree(tmp)


def recompiler(system, out):
    os.makedirs(out, exist_ok=True)
    pt = os.path.join(SOURCE, 'upstream', 'phantom-tracks')
    inc = ['-I' + os.path.join(pt, 'engine/recompiler/include'), '-I' + os.path.join(pt, 'engine/common/include')]
    srcs = [os.path.join(pt, s) for s in RECOMP]
    if system == 'windows':
        cmd = [os.path.join(LLVM_MINGW, 'bin', 'x86_64-w64-mingw32-clang++'), '-static', '-o', os.path.join(out, 'ntr-recomp.exe')]
    else:  # (its C++ runtime inside, so it runs on other distributions)
        cmd = ['g++', '-static-libstdc++', '-static-libgcc', '-o', os.path.join(out, 'ntr-recomp')]
    subprocess.run(cmd + ['-std=c++20', '-O2', '-s'] + inc + srcs, check=True)
    for release in ('azee',):  # (rom.py's SUPPORTED)
        shutil.copytree(os.path.join(pt, 'games/ph/frontend/config', release), os.path.join(out, 'config', release))


def python(out):
    z = fetch(*PYTHON)
    with zipfile.ZipFile(z) as f:
        f.extractall(out)
    # The embeddable Python reads its search path from this file only: the builder's package beside it.
    pth = [n for n in os.listdir(out) if n.endswith('._pth')][0]
    lines = open(os.path.join(out, pth)).read().split('\n')
    open(os.path.join(out, pth), 'w').write('\n'.join([lines[0], '.', '..\\builder']) + '\n')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('system', choices=('windows', 'linux'))
    ap.add_argument('out')
    ap.add_argument('--kit', default=os.path.join(SOURCE, 'build-vita', 'kit'))
    ap.add_argument('--archive', action='store_true', help='also the download for the Releases page')
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    if not os.path.exists(os.path.join(a.kit, 'kit.json')):
        sys.exit('make_builder: no kit at %s (cmake --build build-vita --target ph_kit)' % a.kit)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    shutil.copytree(a.kit, os.path.join(out, 'kit'))
    shutil.copytree(os.path.join(SOURCE, 'builder', 'phantom_builder'), os.path.join(out, 'builder', 'phantom_builder'),
                    ignore=shutil.ignore_patterns('__pycache__'))
    recompiler(a.system, os.path.join(out, 'recomp'))
    toolchain(a.system, os.path.join(out, 'toolchain'))
    if a.system == 'windows':
        python(os.path.join(out, 'python'))
    launcher = 'Phantom Vita Builder.bat' if a.system == 'windows' else 'phantom-vita-builder.sh'
    shutil.copy2(os.path.join(SOURCE, 'builder', 'launchers', launcher), os.path.join(out, launcher))
    # What it is, how to use it, and the licences of everything in it.
    for name, src in (('README.txt', 'builder/README.txt'), ('LICENSE', 'LICENSE'), ('NOTICE.md', 'NOTICE.md')):
        shutil.copy2(os.path.join(SOURCE, src), os.path.join(out, name))
    if a.system == 'windows':  # (Notepad and old editors: CRLF)
        path = os.path.join(out, 'README.txt')
        text = open(path, encoding='utf-8').read()
        with open(path, 'w', encoding='utf-8-sig', newline='\r\n') as f:
            f.write(text)
    sums = []
    for folder, dirs, files in sorted(os.walk(out)):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(folder, f)
            sums.append('%s  %s' % (hashlib.sha256(open(p, 'rb').read()).hexdigest(), os.path.relpath(p, out).replace(os.sep, '/')))
    open(os.path.join(out, 'SHA256SUMS.txt'), 'w', newline='\n').write('\n'.join(sums) + '\n')
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(out) for f in fs)
    print('make_builder: %s, %d files, %d MB' % (out, len(sums) + 1, size // 2 ** 20))
    if a.archive:
        archive(a.system, out)


def archive(system, out):
    top = 'PhantomVita-Builder'
    if system == 'windows':
        path = os.path.join(os.path.dirname(out), 'PhantomVita-Builder-Windows.zip')
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for folder, dirs, files in os.walk(out):
                dirs.sort()
                for f in sorted(files):
                    p = os.path.join(folder, f)
                    z.write(p, top + '/' + os.path.relpath(p, out).replace(os.sep, '/'))
    else:  # (tar keeps the programs executable)
        path = os.path.join(os.path.dirname(out), 'PhantomVita-Builder-Linux.tar.gz')
        with tarfile.open(path, 'w:gz', compresslevel=9) as t:
            t.add(out, top, filter=lambda i: (setattr(i, 'uid', 0), setattr(i, 'gid', 0), setattr(i, 'uname', ''),
                                            setattr(i, 'gname', ''), i)[-1])
    print('make_builder: %s, %d MB' % (path, os.path.getsize(path) // 2 ** 20))


main()

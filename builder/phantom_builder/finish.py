"""Finishes the program from the builder's kit (tools/make_kit.py) and a player's own ROM: phantom.vpk, on their PC.

Only what comes from the ROM is compiled here: the recompiled game, rewritten by arm9_opt.py, and the ARM7's program by
arm7_gen.py. Then the link, with everything of ours already compiled in the kit, and the package. What the work folder
already holds and is still current is not compiled again, so a run broken off goes on where it was.

Also a command of its own, for building from the sources (README):
  python -m phantom_builder.finish --kit DIR --generated DIR --rom FILE --sdk DIR --out FILE [--work DIR] [--jobs N]
"""
import argparse
import concurrent.futures
import glob
import hashlib
import json
import os
import subprocess
import sys
import threading
import time

EXE = '.exe' if os.name == 'nt' else ''


class Failed(Exception):
    """A step that did not work: what was run, and what it said."""


def _run(cmd, cwd):
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)  # (no console window flashing up for each compile on Windows)
    done = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, errors='replace', creationflags=flags)
    if done.returncode:
        raise Failed('%s exited with %d\n%s%s' % (os.path.basename(cmd[0]), done.returncode, done.stdout[-4000:],
                                                  done.stderr[-4000:]))


def finish(kit_dir, generated, rom, sdk, out, work, jobs=None, progress=None, stop=None):
    """progress(step, **details) is told each step; stop, a threading.Event, ends the run between compiles."""
    kit_dir, generated, work, out = (os.path.abspath(p) for p in (kit_dir, generated, work, out))
    kit = json.load(open(os.path.join(kit_dir, 'kit.json')))
    os.makedirs(work, exist_ok=True)
    say = progress or (lambda step, **more: None)
    stop = stop or threading.Event()

    def tool(name):
        return os.path.join(sdk, 'bin', name + EXE)

    def fill(args, **values):
        values['KIT'] = kit_dir.replace(os.sep, '/')
        result = []
        for x in args:
            name = x.strip('{}')
            if x.startswith('{') and isinstance(values.get(name), list):
                result += values[name]
                continue
            for k, v in values.items():
                if isinstance(v, str):
                    x = x.replace('{%s}' % k, v)
            result.append(x)
        return result

    # 1. What comes from the ROM, as C: the game rewritten, the ARM7's program.
    arm9 = os.path.join(work, 'arm9_opt')
    if not os.path.exists(os.path.join(arm9, 'done')):
        say('rewriting')
        _run([sys.executable, os.path.join(kit_dir, 'tools', 'arm9_opt.py'), generated, arm9], work)
        open(os.path.join(arm9, 'done'), 'w').close()
    arm7 = [os.path.join(work, 'arm7', 'arm7_program_%d.cpp' % n) for n in range(1, 9)]
    if not all(os.path.exists(p) for p in arm7):
        say('translating')
        os.makedirs(os.path.dirname(arm7[0]), exist_ok=True)
        _run([sys.executable, os.path.join(kit_dir, 'tools', 'arm7_gen.py'), os.path.abspath(rom),
              os.path.join(kit_dir, 'tools', 'FreeBIOS_Data.h')] + arm7, work)

    # 2. Compiling it: the longest part. Each object is kept with a hash of its command and source, so one already
    # made the same way is not made again.
    game = [os.path.join(generated, 'func_table.c')] + sorted(glob.glob(os.path.join(arm9, 'funcs_*.c')))
    todo = [(src, 'arm9') for src in game] + [(src, 'arm7') for src in arm7]
    objdir = os.path.join(work, 'obj')
    os.makedirs(objdir, exist_ok=True)

    def compile_one(src, part):
        if stop.is_set():
            return None
        obj = os.path.join(objdir, os.path.basename(src) + '.obj')
        cmd = [tool('arm-vita-eabi-' + kit[part]['driver'])] + \
            fill(kit[part]['flags'], GENERATED=generated.replace(os.sep, '/')) + ['-o', obj, '-c', src]
        # (the folders as names, so that the builder's folder can be moved or renamed without making all again)
        line = ' '.join(cmd[1:]).replace(os.sep, '/')
        for folder, name in ((work, '{WORK}'), (generated, '{GENERATED}'), (kit_dir, '{KIT}'), (sdk, '{SDK}')):
            line = line.replace(os.path.abspath(folder).replace(os.sep, '/'), name)
        stamp = hashlib.sha256(line.encode() + open(src, 'rb').read()).hexdigest()
        if os.path.exists(obj) and os.path.exists(obj + '.sha') and open(obj + '.sha').read() == stamp:
            return obj
        _run(cmd, work)
        open(obj + '.sha', 'w').write(stamp)
        return obj

    jobs = jobs or default_jobs()
    say('compiling', done=0, of=len(todo), jobs=jobs)
    objs = {}
    # (the biggest first, so that the last ones to finish are short)
    order = sorted(todo, key=lambda j: -os.path.getsize(j[0]))
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        futures = {pool.submit(compile_one, src, part): src for src, part in order}
        try:
            for n, f in enumerate(concurrent.futures.as_completed(futures), 1):
                objs[futures[f]] = f.result()
                say('compiling', done=n, of=len(todo), jobs=jobs)
        except BaseException:
            stop.set()  # (the compiles under way finish, no new one starts)
            raise
    if stop.is_set():
        raise Failed('stopped')

    # 3. The game as the build has it (a static library, its objects in the same order), then the link and the package.
    lib = os.path.join(work, 'libph_game.a')
    if os.path.exists(lib):
        os.remove(lib)
    _run([tool('arm-vita-eabi-ar'), 'qc', lib] + [objs[s] for s in game], work)
    _run([tool('arm-vita-eabi-ranlib'), lib], work)
    say('linking')
    elf = os.path.join(work, 'ph_bench')  # (its name is the module's, inside the program: as the build's)
    _run([tool('arm-vita-eabi-' + kit['link']['driver'])] +
         fill(kit['link']['args'], OUT=elf, GAME_LIB=lib, ARM7_OBJECTS=[objs[s] for s in arm7]), work)
    say('packing')
    pack = kit['pack']
    _run([tool('vita-elf-create'), elf, elf + '.velf'], work)
    _run([tool('vita-make-fself')] + pack['vita-make-fself'] + [elf + '.velf', os.path.join(work, 'eboot.bin')], work)
    _run([tool('vita-mksfoex')] + pack['vita-mksfoex'] + [os.path.join(work, 'param.sfo')], work)
    if os.path.exists(out):
        os.remove(out)
    cmd = [tool('vita-pack-vpk'), '-s', os.path.join(work, 'param.sfo'), '-b', os.path.join(work, 'eboot.bin')]
    for src, dst in pack['files']:
        cmd += ['-a', '%s=%s' % (os.path.join(kit_dir, src), dst)]
    _run(cmd + [out], work)
    return out


def memory_gb():
    """The computer's memory, in GB (None if it cannot be told)."""
    try:
        if os.name == 'nt':
            import ctypes

            class Status(ctypes.Structure):
                _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong), ('total', ctypes.c_ulonglong),
                            ('free', ctypes.c_ulonglong), ('rest', ctypes.c_ulonglong * 5)]
            s = Status()
            s.length = ctypes.sizeof(s)
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
            return s.total / 2 ** 30
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / 2 ** 30
    except (OSError, ValueError, AttributeError):
        return None


def default_jobs():
    """Compiles at a time: a core left for the rest, and 1 GB of memory each (one takes ~350 MB; 2 GB left aside)."""
    cores = max(1, (os.cpu_count() or 2) - 1)
    gb = memory_gb()
    return max(1, min(cores, int(gb - 2) if gb else cores))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    for name in ('kit', 'generated', 'rom', 'sdk', 'out'):
        ap.add_argument('--' + name, required=True)
    ap.add_argument('--work', default='kit-work')
    ap.add_argument('--jobs', type=int)
    a = ap.parse_args()
    started = time.time()

    def say(step, **more):
        if step != 'compiling' or more['done'] in (0, more['of']) or more['done'] % 10 == 0:
            print('[%4d s] %s %s' % (time.time() - started, step, ' '.join('%s=%s' % kv for kv in more.items())), flush=True)
    try:
        print(finish(a.kit, a.generated, a.rom, a.sdk, a.out, a.work, a.jobs, say))
    except Failed as e:
        sys.exit('failed: %s' % e)


if __name__ == '__main__':
    main()

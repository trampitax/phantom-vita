#!/usr/bin/env python3
"""Finishes the program from the builder's kit (tools/make_kit.py) and a player's own ROM: phantom.vpk, on their PC.

usage: kit_build.py --kit DIR --generated DIR --rom FILE --sdk DIR --out FILE [--work DIR] [--jobs N] [--progress]

--generated is upstream's recompiled game for that ROM (recomp_generated); --sdk a VitaSDK toolchain, on Linux or
Windows alike. Only what comes from the ROM is compiled here: the recompiled game, rewritten by arm9_opt.py, and the
ARM7's program by arm7_gen.py. Then the link, with everything of ours already compiled in the kit, and the package.
What --work already holds and is still current is not compiled again, so a run broken off goes on where it was.
With --progress each step is one line of JSON on stdout, for the builder's page to show.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import json
import os
import subprocess
import sys
import time

EXE = '.exe' if os.name == 'nt' else ''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--kit', required=True)
    ap.add_argument('--generated', required=True)
    ap.add_argument('--rom', required=True)
    ap.add_argument('--sdk', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--work', default='kit-work')
    ap.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument('--progress', action='store_true')
    a = ap.parse_args()
    kit_dir, gen, work = (os.path.abspath(p) for p in (a.kit, a.generated, a.work))
    kit = json.load(open(os.path.join(kit_dir, 'kit.json')))
    os.makedirs(work, exist_ok=True)
    started = time.time()

    def say(step, **more):
        if a.progress:
            print(json.dumps(dict(step=step, seconds=round(time.time() - started), **more)), flush=True)
        elif step != 'compiling' or more['done'] in (0, more['of']) or more['done'] % 10 == 0:
            print('kit_build: %s %s' % (step, ' '.join('%s=%s' % kv for kv in more.items())), flush=True)

    def tool(name):
        return os.path.join(a.sdk, 'bin', name + EXE)

    def fill(args, **values):
        values['KIT'] = kit_dir.replace(os.sep, '/')
        out = []
        for x in args:
            for k, v in values.items():
                if isinstance(v, str):
                    x = x.replace('{%s}' % k, v)
            if x.strip('{}') in values and isinstance(values[x.strip('{}')], list):
                out += values[x.strip('{}')]
            else:
                out.append(x)
        return out

    def run(cmd, cwd=None):
        done = subprocess.run(cmd, cwd=cwd or work, capture_output=True, text=True)
        if done.returncode:
            sys.exit('kit_build: failed: %s\n%s%s' % (' '.join(cmd[:3]) + ' ...', done.stdout[-3000:], done.stderr[-3000:]))

    # 1. What comes from the ROM, as C: the game rewritten, the ARM7's program.
    arm9 = os.path.join(work, 'arm9_opt')
    if not os.path.exists(os.path.join(arm9, 'done')):
        say('rewriting the game')
        run([sys.executable, os.path.join(kit_dir, 'tools', 'arm9_opt.py'), gen, arm9])
        open(os.path.join(arm9, 'done'), 'w').close()
    arm7 = [os.path.join(work, 'arm7', 'arm7_program_%d.cpp' % n) for n in range(1, 9)]
    if not all(os.path.exists(p) for p in arm7):
        say('translating the ARM7 program')
        os.makedirs(os.path.dirname(arm7[0]), exist_ok=True)
        run([sys.executable, os.path.join(kit_dir, 'tools', 'arm7_gen.py'), os.path.abspath(a.rom),
             os.path.join(kit_dir, 'tools', 'FreeBIOS_Data.h')] + arm7)

    # 2. Compiling it: the longest part. Each object is kept with a hash of its command and source, so one already
    # made the same way is not made again.
    game = [os.path.join(gen, 'func_table.c')] + sorted(glob.glob(os.path.join(arm9, 'funcs_*.c')))
    jobs = [(src, 'arm9') for src in game] + [(src, 'arm7') for src in arm7]
    objdir = os.path.join(work, 'obj')
    os.makedirs(objdir, exist_ok=True)

    def compile_one(src, part):
        obj = os.path.join(objdir, os.path.basename(src) + '.obj')
        cmd = [tool('arm-vita-eabi-' + kit[part]['driver'])] + fill(kit[part]['flags'], GENERATED=gen.replace(os.sep, '/')) + \
            ['-o', obj, '-c', src]
        stamp = hashlib.sha256((' '.join(cmd[1:])).encode() + open(src, 'rb').read()).hexdigest()
        if os.path.exists(obj) and os.path.exists(obj + '.sha') and open(obj + '.sha').read() == stamp:
            return obj
        run(cmd)
        open(obj + '.sha', 'w').write(stamp)
        return obj

    say('compiling', done=0, of=len(jobs))
    objs = {}
    # (the biggest first, so that the last ones to finish are short)
    order = sorted(jobs, key=lambda j: -os.path.getsize(j[0]))
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        futures = {pool.submit(compile_one, src, part): src for src, part in order}
        for n, f in enumerate(concurrent.futures.as_completed(futures), 1):
            objs[futures[f]] = f.result()
            say('compiling', done=n, of=len(jobs))

    # 3. The game as the build has it (a static library, its objects in the same order), then the link and the package.
    lib = os.path.join(work, 'libph_game.a')
    if os.path.exists(lib):
        os.remove(lib)
    run([tool('arm-vita-eabi-ar'), 'qc', lib] + [objs[s] for s in game])
    run([tool('arm-vita-eabi-ranlib'), lib])
    say('linking')
    elf = os.path.join(work, 'ph_bench')  # (its name is the module's, inside the program: as the build's)
    run([tool('arm-vita-eabi-' + kit['link']['driver'])] +
        fill(kit['link']['args'], OUT=elf, GAME_LIB=lib, ARM7_OBJECTS=[objs[s] for s in arm7]))
    say('packing')
    pack = kit['pack']
    run([tool('vita-elf-create'), elf, elf + '.velf'])
    run([tool('vita-make-fself')] + pack['vita-make-fself'] + [elf + '.velf', os.path.join(work, 'eboot.bin')])
    run([tool('vita-mksfoex')] + pack['vita-mksfoex'] + [os.path.join(work, 'param.sfo')])
    out = os.path.abspath(a.out)
    if os.path.exists(out):
        os.remove(out)
    cmd = [tool('vita-pack-vpk'), '-s', os.path.join(work, 'param.sfo'), '-b', os.path.join(work, 'eboot.bin')]
    for src, dst in pack['files']:
        cmd += ['-a', '%s=%s' % (os.path.join(kit_dir, src), dst)]
    run(cmd + [out])
    say('done', vpk=out)


if __name__ == '__main__':
    main()

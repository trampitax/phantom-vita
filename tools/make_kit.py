#!/usr/bin/env python3
"""The builder's kit: everything of ours already compiled, and how to finish the program from a player's own ROM.

usage: make_kit.py BUILD_DIR SOURCE_DIR VITASDK OUT_DIR

BUILD_DIR is a Vita build (build-vita) that has just linked ph_bench and packed phantom.vpk. Nothing here comes from the
ROM: the parts that do (the recompiled game, the ARM7's program) are what tools/kit_build.py makes on the player's PC.
The commands are read off the build itself (compile_commands.json, ninja's own), so the kit builds exactly what the build
does; tools/kit_build.py, given the same generated code, makes the same eboot.bin.

OUT_DIR/
  kit.json        the commands, with {placeholders} for what the player's PC makes
  obj/            our objects (ph_engine), as compiled
  lib/            the engine's libraries; extra/ those VitaSDK's own packages do not hold (vdpm's), for every host alike
  include/        the headers the player's compiles need, by the build's own dependency lists
  link/           the linker script that puts the functions the game plays with together
  sce_sys/, play.txt   the package's pictures, LiveArea and the file that makes the program the game
  tools/          arm9_opt.py, arm7_gen.py and melonDS's free BIOS they read
"""
import json
import os
import shlex
import shutil
import subprocess
import sys

# Libraries the link takes from VitaSDK's packages (vdpm), not from its toolchain: carried, so a bare toolchain will do.
EXTRA_LIBS = ['vitaGL', 'vitashark', 'SceShaccCgExt', 'mathneon', 'dl', 'taihen_stub']


def main():
    build, source, sdk, out = (os.path.abspath(a) for a in sys.argv[1:5])
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)

    def under(path, root):
        return os.path.commonpath([path, root]) == root

    def kit_path(path):
        """Where a file of the build or of the sources goes in the kit (relative to it)."""
        path = os.path.abspath(path)
        if under(path, build):
            return os.path.join('include', '_build', os.path.relpath(path, build))
        if under(path, source):
            return os.path.join('include', os.path.relpath(path, source))
        sys.exit('make_kit: %s is neither in the build nor in the sources' % path)

    def copy(src, rel):
        dst = os.path.join(out, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(src, dst)
        return rel.replace(os.sep, '/')

    commands = {e['file']: e for e in json.load(open(os.path.join(build, 'compile_commands.json')))}
    generated = None

    def compile_template(match):
        """A compile command of the build, as flags: the compiler, -o and -c taken out, the include folders moved."""
        nonlocal generated
        entry = next(e for f, e in commands.items() if f.endswith(match))
        args = shlex.split(entry['command'])
        driver = os.path.basename(args[0]).replace('arm-vita-eabi-', '')
        flags, headers, i = [], set(), 1
        while i < len(args):
            a = args[i]
            if a in ('-o', '-c'):
                i += 2
                continue
            for opt in ('-I', '-isystem'):
                if a == opt or (opt == '-I' and a.startswith('-I')):
                    folder = args[i + 1] if a == opt else a[2:]
                    i += 2 if a == opt else 1
                    if folder.endswith('recomp_generated'):
                        generated = folder
                        flags += [opt, '{GENERATED}']
                    else:
                        flags += [opt, '{KIT}/' + kit_path(folder).replace(os.sep, '/')]
                    break
            else:
                flags.append(a)
                i += 1
        # The headers the file reads (the compiler's own list), save the generated ones and the toolchain's.
        # (without the command's -o, which would write over the object)
        o = args.index('-o')
        deps = subprocess.run(args[:o] + args[o + 2:] + ['-M', '-MF', '-'], cwd=entry['directory'],
                              capture_output=True, text=True, check=True).stdout
        for path in deps.replace('\\\n', ' ').split(':', 1)[1].split():
            path = os.path.normpath(os.path.join(entry['directory'], path))
            if under(path, sdk) or (generated and under(path, generated)) or path == os.path.normpath(entry['file']):
                continue
            headers.add(path)
        return driver, flags, headers

    kit = {'arm9': {}, 'arm7': {}}
    headers = set()
    for part, match in (('arm9', '/arm9_opt/funcs_000.c'), ('arm7', '/arm7_program_1.cpp')):
        driver, flags, used = compile_template(match)
        kit[part] = {'driver': driver, 'flags': flags}
        headers |= used
    for h in sorted(headers):
        copy(h, kit_path(h))
    for part in ('arm9', 'arm7'):  # (every include folder there, even if empty: the commands name them)
        for i, f in enumerate(kit[part]['flags'][:-1]):
            if f in ('-I', '-isystem') and kit[part]['flags'][i + 1].startswith('{KIT}/'):
                os.makedirs(os.path.join(out, kit[part]['flags'][i + 1][6:]), exist_ok=True)

    # The link, off ninja's own command for ph_bench.
    line = subprocess.run(['ninja', '-t', 'commands', 'ph_bench'], cwd=build, capture_output=True, text=True,
                          check=True).stdout.strip().split('\n')[-1]
    args = shlex.split(line.split('&&')[1])  # (ninja's command is ': && the link && :')
    link, arm7_done, i = [], False, 1
    while i < len(args):
        a = args[i]
        if a == '-o':
            link += ['-o', '{OUT}']
            i += 2
            continue
        if a.startswith('CMakeFiles/ph_bench.dir/') and a.endswith('.obj'):  # the ARM7's program, made from the ROM
            if not arm7_done:
                link.append('{ARM7_OBJECTS}')
                arm7_done = True
        elif a.startswith('CMakeFiles/ph_engine.dir/'):
            link.append('{KIT}/' + copy(os.path.join(build, a), os.path.join('obj', a[len('CMakeFiles/ph_engine.dir/'):])))
        elif a == 'libph_game.a':
            link.append('{GAME_LIB}')
        elif a.endswith('.a'):
            link.append('{KIT}/' + copy(os.path.join(build, a), os.path.join('lib', os.path.basename(a))))
        elif a.startswith('-Wl,-T,'):
            link.append('-Wl,-T,{KIT}/' + copy(a[len('-Wl,-T,'):], os.path.join('link', os.path.basename(a[7:]))))
        else:
            link.append(a)
        i += 1
    for name in EXTRA_LIBS:
        copy(os.path.join(sdk, 'arm-vita-eabi', 'lib', 'lib%s.a' % name), os.path.join('lib', 'extra', 'lib%s.a' % name))
    kit['link'] = {'driver': os.path.basename(args[0]).replace('arm-vita-eabi-', ''),
                   'args': ['-L{KIT}/lib/extra'] + link}

    # The package, off ninja's commands for phantom.vpk.
    pack = {}
    for line in subprocess.run(['ninja', '-t', 'commands', 'phantom.vpk'], cwd=build, capture_output=True, text=True,
                               check=True).stdout.split('\n'):
        cmd = shlex.split(line.split('&&', 1)[1]) if '&&' in line else []
        tool = os.path.basename(cmd[0]) if cmd else ''
        if tool in ('vita-make-fself', 'vita-mksfoex'):
            pack[tool] = cmd[1:-2] if tool == 'vita-make-fself' else cmd[1:-1]
        elif tool == 'vita-pack-vpk':
            files, j = [], 1
            while j < len(cmd):
                if cmd[j] == '-a':
                    src, dst = cmd[j + 1].split('=', 1)
                    files.append([copy(src, dst if dst == 'play.txt' else dst), dst])
                    j += 2
                else:
                    j += 1
            pack['files'] = files
    kit['pack'] = pack

    for name in ('arm9_opt.py', 'arm7_gen.py'):
        copy(os.path.join(source, 'tools', name), os.path.join('tools', name))
    copy(os.path.join(source, 'upstream/phantom-tracks/engine/third_party/melonDS/src/FreeBIOS_Data.h'),
         os.path.join('tools', 'FreeBIOS_Data.h'))
    kit['toolchain'] = open(os.path.join(sdk, 'version_info.txt')).read().split('\n')[0]
    json.dump(kit, open(os.path.join(out, 'kit.json'), 'w'), indent=1)
    print('make_kit: %d headers, %d objects, in %s' % (len(headers), sum(a.startswith('{KIT}/obj/') for a in link), out))


main()

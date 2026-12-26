"""The whole way from a ROM to phantom.vpk: checked, recompiled to C, finished with the kit (finish.py).

Where everything is (Layout): beside this package in the builder's download, or given one by one when building from
the sources. The work folder holds the game's C and objects while it builds (so a run broken off goes on where it was)
and is emptied at the end: what is in it comes from the ROM.
"""
import os
import shutil
import subprocess
import sys
import threading
import time

from . import finish, rom

EXE = '.exe' if os.name == 'nt' else ''
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))  # (the download's folder)


class Layout:
    """kit: tools/make_kit.py's; sdk: a VitaSDK toolchain; recomp: upstream's ntr-recomp; configs: its config folders
    (one per release, e.g. azee); work: the work folder; out: where phantom.vpk goes."""

    def __init__(self, root=ROOT, **paths):
        self.kit = paths.get('kit') or os.path.join(root, 'kit')
        self.sdk = paths.get('sdk') or os.path.join(root, 'toolchain')
        self.recomp = paths.get('recomp') or os.path.join(root, 'recomp', 'ntr-recomp' + EXE)
        self.configs = paths.get('configs') or os.path.join(root, 'recomp', 'config')
        self.work = paths.get('work') or os.path.join(root, 'work')
        self.out = paths.get('out') or root

    def missing(self):
        """What the builder needs and is not there (an incomplete download)."""
        want = [os.path.join(self.kit, 'kit.json'), self.recomp, os.path.join(self.sdk, 'bin', 'arm-vita-eabi-gcc' + EXE)]
        return [p for p in want if not os.path.exists(p)]


def build(rom_path, layout, jobs=None, progress=None, stop=None, keep_work=False):
    """Builds phantom.vpk into layout.out; returns its path. progress(step, **details) is told each step."""
    say = progress or (lambda step, **more: None)
    stop = stop or threading.Event()
    gone = layout.missing()
    if gone:
        raise finish.Failed('The builder is not complete: %s is missing' % ', '.join(gone))
    say('checking')
    found = rom.check(rom_path)
    work = layout.work
    os.makedirs(work, exist_ok=True)
    # The ROM as the tools read it: the .nds itself, also when it came in a .zip.
    nds = os.path.join(work, 'rom.nds')
    if not os.path.exists(nds) or os.path.getsize(nds) != len(found['data']):
        with open(nds, 'wb') as f:
            f.write(found['data'])
    generated = os.path.join(work, 'generated')
    if not os.path.exists(os.path.join(generated, 'done')):
        say('recompiling')
        if os.path.exists(generated):
            shutil.rmtree(generated)
        flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
        done = subprocess.run([layout.recomp, '--rom', nds, '--config', os.path.join(layout.configs, found['config']),
                               '--out', generated], capture_output=True, text=True, errors='replace', creationflags=flags)
        # (it can say it failed and still exit with 0: what it wrote is what counts)
        shards = [n for n in os.listdir(generated) if n.startswith('funcs_')] if os.path.isdir(generated) else []
        if done.returncode or not os.path.exists(os.path.join(generated, 'func_table.c')) or len(shards) < 64:
            raise finish.Failed('The recompiler did not finish\n%s%s' % (done.stdout[-3000:], done.stderr[-3000:]))
        open(os.path.join(generated, 'done'), 'w').close()
    if stop.is_set():
        raise finish.Failed('stopped')
    os.makedirs(layout.out, exist_ok=True)
    out = finish.finish(layout.kit, generated, nds, layout.sdk, os.path.join(layout.out, 'phantom.vpk'),
                        os.path.join(work, 'finish'), jobs, say, stop)
    if not keep_work:  # (what was made from the ROM; a ROM the page was given stays until the page is closed)
        for made in ('generated', 'finish'):
            shutil.rmtree(os.path.join(work, made), ignore_errors=True)
        os.remove(nds)
        if not os.listdir(work):
            os.rmdir(work)
    say('done', vpk=out)
    return out


def main_progress():
    """A progress function that writes to the console, for the command line."""
    started = time.time()
    words = {'checking': 'Checking the ROM', 'recompiling': 'Recompiling the game to C', 'rewriting': 'Rewriting it',
             'translating': 'Translating the ARM7 program', 'compiling': 'Compiling', 'linking': 'Linking',
             'packing': 'Packing', 'done': 'Done'}

    def say(step, **more):
        if step == 'compiling' and more['done'] not in (0, more['of']) and more['done'] % 5:
            return
        extra = ' %d of %d (%d at a time)' % (more['done'], more['of'], more['jobs']) if step == 'compiling' else ''
        if step == 'done':
            extra = ': ' + more['vpk']
        m, s = divmod(int(time.time() - started), 60)
        print('[%2d:%02d] %s%s' % (m, s, words.get(step, step), extra), flush=True)
    return say


if __name__ == '__main__':
    sys.exit('use: python -m phantom_builder')

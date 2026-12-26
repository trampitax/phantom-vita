"""The builder. With no command it opens its page in the browser (what the launchers do); from the command line:

  python -m phantom_builder serve [--no-browser]
  python -m phantom_builder check ROM
  python -m phantom_builder build ROM [--jobs N] [--keep-work] [--send VITA_IP]
  python -m phantom_builder send VITA_IP [--rom ROM]   (sends phantom.vpk, and the ROM if given)

Building from the sources, the parts are given one by one: --kit, --sdk, --recomp, --configs, --work, --out.
"""
import argparse
import os
import sys

from . import build, finish, rom, server, vita_ftp


def main():
    ap = argparse.ArgumentParser(prog='phantom_builder', description='Phantom Vita: your ROM to phantom.vpk')
    sub = ap.add_subparsers(dest='command')
    w = sub.add_parser('serve', help='open the page in the browser (the default)')
    w.add_argument('--no-browser', action='store_true')
    c = sub.add_parser('check', help='tell whether a ROM can be used')
    c.add_argument('rom')
    b = sub.add_parser('build', help='build phantom.vpk from your ROM')
    b.add_argument('rom')
    b.add_argument('--jobs', type=int, help='compiles at a time (by default: by the cores and the memory)')
    b.add_argument('--keep-work', action='store_true', help='keep the work folder (it holds the game, as C)')
    b.add_argument('--send', metavar='VITA_IP', help="then send it and the ROM to the Vita (VitaShell's FTP)")
    for name in ('kit', 'sdk', 'recomp', 'configs', 'work', 'out'):
        b.add_argument('--' + name, help=argparse.SUPPRESS)
    s = sub.add_parser('send', help="send phantom.vpk (and the ROM) to the Vita, over VitaShell's FTP")
    s.add_argument('host')
    s.add_argument('--vpk', default=os.path.join(build.ROOT, 'phantom.vpk'))
    s.add_argument('--rom')
    a = ap.parse_args()

    try:
        if a.command in (None, 'serve'):
            server.serve(build.Layout(), not getattr(a, 'no_browser', False))
        elif a.command == 'check':
            found = rom.check(a.rom)
            print('OK: Phantom Hourglass, %s (SHA-1 %s)' % (found['name'], found['sha1']))
        elif a.command == 'build':
            layout = build.Layout(**{k: getattr(a, k) for k in ('kit', 'sdk', 'recomp', 'configs', 'work', 'out')})
            vpk = build.build(a.rom, layout, a.jobs, build.main_progress(), keep_work=a.keep_work)
            if a.send:
                send(a.send, vpk, a.rom)
        elif a.command == 'send':
            send(a.host, a.vpk, a.rom)
    except rom.Refused as e:
        sys.exit('This ROM cannot be used: %s' % e)
    except finish.Failed as e:
        sys.exit('The build failed: %s' % e)
    except KeyboardInterrupt:
        sys.exit('Stopped. Run it again to go on where it was.')
    except OSError as e:
        sys.exit('%s' % e)


def send(host, vpk, rom_path):
    files = [(vpk, vita_ftp.VPK_TO)]
    if rom_path:
        data = rom.check(rom_path)['data']  # (from a .zip too: what is sent is the .nds)
        nds = os.path.join(os.path.dirname(os.path.abspath(vpk)), 'rom-to-send.nds')
        with open(nds, 'wb') as f:
            f.write(data)
        files.append((nds, vita_ftp.ROM_TO))
    shown = [-1]

    def say(sent, total, name):
        pct = sent * 100 // max(1, total)
        if pct != shown[0] and pct % 10 == 0:
            shown[0] = pct
            print('Sending to the Vita: %d%%' % pct, flush=True)
    try:
        vita_ftp.send(host, files, say)
    finally:
        if rom_path and os.path.exists(files[-1][0]):
            os.remove(files[-1][0])
    print('Sent. On the Vita, in VitaShell: ux0:downloads/phantom.vpk, then X to install.')


if __name__ == '__main__':
    main()

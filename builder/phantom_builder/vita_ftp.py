"""Sending the package and the ROM to the Vita, over VitaShell's FTP server (VitaShell: SELECT, port 1337).

The package goes to ux0:downloads/ (VitaShell installs it from there), the ROM to ux0:data/phantom-vita/rom.nds, where
the game looks for it. Nothing is installed: that is done on the Vita, in VitaShell.
"""
import ftplib
import os
import posixpath

PORT = 1337
VPK_TO = 'ux0:/downloads/phantom.vpk'
ROM_TO = 'ux0:/data/phantom-vita/rom.nds'


def _folders(ftp, remote):
    """Makes the folders on the way to a file (VitaShell's paths: /ux0:/data/...)."""
    parts = remote.split('/')[:-1]
    path = ''
    for p in parts:
        path = posixpath.join(path, p) if path else '/' + p
        try:
            ftp.mkd(path)
        except ftplib.error_perm:
            pass  # (there already)


def send(host, files, progress=None, port=PORT):
    """files: [(local path, VitaShell path)]. progress(sent, total, name) as it goes."""
    say = progress or (lambda sent, total, name: None)
    total = sum(os.path.getsize(f) for f, _ in files)
    sent = 0
    with ftplib.FTP() as ftp:
        ftp.connect(host, port, timeout=20)
        ftp.login()
        for local, remote in files:
            _folders(ftp, remote)
            name = os.path.basename(remote)

            def counted(block):
                nonlocal sent
                sent += len(block)
                say(sent, total, name)
            with open(local, 'rb') as f:
                ftp.storbinary('STOR /' + remote, f, 64 * 1024, counted)
    return sent

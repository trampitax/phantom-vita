"""The player's ROM: read (an .nds, or a .zip holding one), told apart by its SHA-1, and taken only if supported.

Only the dump the port is made and tested for is taken: everything of ours that touches the game (the hooks, the
addresses in src/play) is the USA release's. The others upstream knows are named, so the player is told why not.
"""
import hashlib
import os
import zipfile

# SHA-1 of the whole file -> (what it is, upstream's config folder for the recompiler)
SUPPORTED = {
    '4c8f52dd719918bbcd46e73a8bae8628139c1b85': ('USA', 'azee'),
}
# Known to upstream (games/ph/scripts/game.json), not to this port yet.
KNOWN = {
    '106ea240a9247d36dda67336439667898abbb98e': 'USA, translated to Portuguese (PT-BR)',
    '7e0d26d143992f1eee182b24f1abb9e7f038eacf': 'USA with the D-pad patch',
    '2e61c66d449c64e4d79a4b8694712803f45878c1': 'USA with the D-pad patch, in Portuguese (PT-BR)',
    '8915d99da2dd99bd2c05bc7a79fd2660a5e8ce5e': 'USA with the button controls patch',
    '02be55db55cf254bd064d2b3eb368b92a5b4156d': 'Europe',
    '8e3bbda6056c47f06fecf1a06d9f144a19283d88': 'Europe with the D-pad patch',
}
MOST = 256 * 2 ** 20  # (a DS cartridge is at most 512 Mbit; this one is 64 MB)


class Refused(Exception):
    """Why this file cannot be used. .code is for the page's own words (both languages)."""

    def __init__(self, code, text, **details):
        super().__init__(text)
        self.code, self.details = code, details


def read(path):
    """The ROM's bytes, from the file itself or from the one .nds in a .zip."""
    if not os.path.isfile(path):
        raise Refused('missing', 'There is no file at %s' % path)
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            inside = [i for i in z.infolist() if i.filename.lower().endswith('.nds')]
            if len(inside) != 1:
                raise Refused('zip', 'The .zip has to hold exactly one .nds file (it holds %d)' % len(inside))
            if inside[0].file_size > MOST:
                raise Refused('size', 'This is too big to be a DS game')
            return z.read(inside[0])
    if os.path.getsize(path) > MOST:
        raise Refused('size', 'This is too big to be a DS game')
    with open(path, 'rb') as f:
        return f.read()


def check(path):
    """{'sha1', 'name', 'config', 'data'} for a supported ROM; Refused otherwise."""
    data = read(path)
    sha1 = hashlib.sha1(data).hexdigest()
    if sha1 in SUPPORTED:
        name, config = SUPPORTED[sha1]
        return {'sha1': sha1, 'name': name, 'config': config, 'data': data}
    if sha1 in KNOWN:
        raise Refused('unsupported', 'This is Phantom Hourglass (%s), which this port does not support yet: it needs the '
                      'USA release, unpatched' % KNOWN[sha1], version=KNOWN[sha1])
    code = data[0x0C:0x10].decode('ascii', 'replace') if len(data) >= 0x10 else ''
    if code.startswith('AZE'):
        raise Refused('modified', 'This is Phantom Hourglass (game code %s), but not a dump this port knows: it may be '
                      'modified or a bad dump. It needs the USA release, unpatched' % code, game_code=code)
    raise Refused('other', 'This is not Phantom Hourglass (its game code is %r)' % code, game_code=code)

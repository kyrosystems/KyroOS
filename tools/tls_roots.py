#!/usr/bin/env python3
"""Emit a compile-time trust store from explicitly selected DER files."""
from pathlib import Path
import sys


def render(files, blocked):
    if not files:
        raise ValueError('empty TLS trust store')
    # Use a sentinel so an empty policy also works in standard C.
    lines = ['static const unsigned char rejected_spki[][32] = {', '    {0},']
    for number, line in enumerate(blocked.read_text().splitlines(),1):
        digest = line.partition('#')[0].strip()
        if not digest:
            continue
        if len(digest)!=64 or any(c not in 'abcdefABCDEF0123456789' for c in digest):
            raise ValueError(f'{blocked}:{number}: expected a SHA-256 digest')
        lines.append('    {'+','.join('0x%02x'%b for b in bytes.fromhex(digest))+'},')
    lines.append('};')
    entries = []
    for i, path in enumerate(files):
        der = path.read_bytes()
        if not (32 <= len(der) <= 16384) or der[0] != 0x30:
            raise ValueError(f'expected one DER certificate in {path}')
        lines.append('static const unsigned char anchor_%d[] = {' % i)
        for at in range(0,len(der),16):
            lines.append('    '+','.join('0x%02x'%b for b in der[at:at+16])+',')
        lines.append('};')
        entries.append('    {anchor_%d, sizeof(anchor_%d)},' % (i,i))
    return '\n'.join(lines+['static const struct { const unsigned char *data; size_t len; } anchors[] = {',
                            *entries, '};',''])


if __name__ == '__main__':
    data = render([Path(name) for name in sys.argv[3:]], Path(sys.argv[2]))
    output = Path(sys.argv[1])
    output.parent.mkdir(exist_ok=True,parents=True)
    output.write_text(data)

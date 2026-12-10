#!/usr/bin/env python3
"""Validate a manifest-only KPM repository and stage its boot snapshot."""
import argparse
import re
from pathlib import Path
from urllib.parse import urlsplit


def validate(file):
    if file.is_symlink() or not file.is_file():
        raise ValueError(f'{file}: expected a regular file')
    raw = file.read_bytes()
    if not 0 < len(raw) <= 512 or any(b < 32 and b not in (10,13) for b in raw):
        raise ValueError(f'{file}: invalid manifest size or NUL')
    fields = {}
    for line in raw.decode('ascii').splitlines():
        if not line or line.startswith('#'):
            continue
        key, sep, value = line.partition('=')
        if key in fields or not sep or not re.fullmatch('[!-~]+', value):
            raise ValueError(f'{file}: invalid or duplicate field {key}')
        fields[key] = value
    if 'depends' in fields:
        deps = fields.pop('depends')
        ids = deps.split(',')
        if (len(deps) > 191 or len(ids) != len(set(ids)) or fields.get('id') in ids or
                any('..' in d or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]{0,47}', d) for d in ids)):
            raise ValueError(f'{file}: invalid dependencies')
    if set(fields) != {'id','version','type','source','sha256'}:
        raise ValueError(f'{file}: expected id, version, type, source, sha256')
    for key, limit in [('id',48), ('version',31)]:
        value = fields[key]
        if len(value) > limit or '..' in value or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', value):
            raise ValueError(f'{file}: bad {key}')
    if file.name != fields['id']+'.kpm' or fields['type'] not in ('bin','module'):
        raise ValueError(f'{file}: invalid filename or type')
    if not re.fullmatch('[0-9a-f]{64}', fields['sha256']):
        raise ValueError(f'{file}: invalid sha256')
    source = fields['source']
    parsed = urlsplit(source)
    if len(source) > 223 or (source.startswith('/') and '..' in source) or (
            not source.startswith('/') and (not source.startswith(('http://','https://')) or not parsed.hostname or '@' in source)):
        raise ValueError(f'{file}: invalid source')
    return raw


def catalog(manifests):
    if not 1 <= len(manifests) <= 128:
        raise ValueError('catalog requires 1 to 128 manifests')
    return b'KPM1\n' + b''.join(len(data).to_bytes(2,'little') + data for data in manifests)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repo',type=Path,nargs='?',default=Path('packages/manifests'))
    parser.add_argument('--stage',type=Path)
    parser.add_argument('--catalog',type=Path,help='write a pinned network catalog outside the manifest directory')
    args = parser.parse_args()
    files = sorted(args.repo.glob('*.kpm'))
    if not files:
        parser.error('no manifests')
    snapshot = [(f.name,validate(f)) for f in files]
    if args.catalog:
        if args.catalog.resolve().is_relative_to(args.repo.resolve()):
            parser.error('put the generated catalog outside the manifest repository')
        import hashlib
        data = catalog([raw for _,raw in snapshot])
        args.catalog.write_bytes(data)
        print(f'{hashlib.sha256(data).hexdigest()}  {args.catalog.name}')
    if args.stage:
        args.stage.mkdir(exist_ok=True,parents=True)
        for name,raw in snapshot:
            (args.stage/name).write_bytes(raw)
            print(f'    module_path: boot():/etc/kpm/{name}')
    elif not args.catalog:
        print(f'{len(snapshot)} valid manifest(s)')


if __name__ == '__main__':
    main()

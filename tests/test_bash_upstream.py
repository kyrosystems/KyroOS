#!/usr/bin/env python3
"""Compare upstream GNU Bash scripts and their reference output in a disposable guest."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile

from test_installer_preflight import guest

ROOT = Path(__file__).resolve().parents[1]
SUITES = ('appendop', 'arith-for', 'braces', 'case', 'casemod', 'extglob2', 'extglob3',
          'getopts', 'herestr', 'posixexp', 'posixexp2', 'posixpat', 'quote', 'quotearray', 'rhs-exp')
ADDITIONAL = ('heredoc', 'nameref')


def unpack_sources(archive, work):
    checksums = {}
    for line in (ROOT/'ports/bash/sources.sha256').read_text().splitlines():
        digest, name = line.split()
        checksums[name] = digest
    if hashlib.sha256(archive.read_bytes()).hexdigest() != checksums['bash-5.3.tar.gz']:
        raise ValueError('unexpected GNU Bash source digest')
    subprocess.run(['tar', 'xf', archive, '-C', work], check=True)
    source = work/'bash-5.3'
    for name in sorted(n for n in checksums if n.startswith('bash53-')):
        data = (archive.parent/name).read_bytes()
        if hashlib.sha256(data).hexdigest() != checksums[name]:
            raise ValueError(f'unexpected patch digest: {name}')
        subprocess.run(['patch', '--batch', '-s', '-p0'], input=data, cwd=source, check=True)
    return source


def write_fixture(source, tree, work, suites):
    # The upstream scripts call other .sub scripts by relative path. Embed the
    # files in one boot module, then materialize them in a writable guest cwd.
    members = {p.name: p for p in (source/'tests').iterdir() if p.is_file()}
    inputs = [s + ext for s in suites for ext in ('.tests', '.right')]
    # Several GNU suites discover their numbered scripts through shell globbing.
    for suite in suites:
        inputs.extend(name for name in members if re.fullmatch(re.escape(suite)+r'\d+\.sub', name))
    seen = set()
    lines = ['export THIS_SH=/bin/bash LC_ALL=C TMPDIR=/tmp',
             'mkdir /tmp/bash-upstream && cd /tmp/bash-upstream || exit 1',
             'export PATH=.:/bin:/usr/bin',
             'for tool in recho zecho printenv; do cp "/bin/$tool" . && [[ -x $tool ]] || exit 1; done']
    while inputs:
        name = inputs.pop()
        if name in seen:
            continue
        seen.add(name)
        data = members[name].read_bytes().decode('latin-1')
        if '\x00' in data:
            raise ValueError(f'Unsupported binary fixture: {name}')
        lines.append('printf %s ' + shlex.quote(data) + ' > ' + shlex.quote(name))
        if not name.endswith('.right'):
            inputs.extend(n for n in re.findall(r'(?<![\w-])([\w.-]+\.sub)\b', data) if n in members)
    lines += ['printf abc > file && cp file copy || exit 1',
              'if cp copy copy >/dev/null 2>&1 || [[ $(<copy) != abc ]]; then exit 1; fi',
              'rm -f -- missing file copy && [[ ! -e copy && ! -e file ]] || exit 1',
              'for suite in ' + ' '.join(suites) + '; do',
              '  "$THIS_SH" "./$suite.tests" >actual 2>&1',
              '  exec 3<actual 4<"./$suite.right" || exit 1',
              # -d '' preserves newlines and splits on NUL. Compare the status
              # as well to distinguish an actual NUL from end of file.
              '  while :; do',
              '    IFS= read -r -d \'\' a <&3; x=$?',
              '    IFS= read -r -d \'\' b <&4; y=$?',
              '    if [[ $a != "$b" || $x != "$y" ]]; then',
              '      while [[ $a == *$\'\n\'* && $b == *$\'\n\'* && "${a%%$\'\n\'*}" == "${b%%$\'\n\'*}" ]]; do',
              '        a=${a#*$\'\n\'}; b=${b#*$\'\n\'}',
              '      done',
              '      printf "GNU-DIFF %s got=%q expected=%q\\n" "$suite" "${a:0:100}" "${b:0:100}"',
              '      break',
              '    fi',
              '    if (( x )); then echo "GNU-PASS $suite"; break; fi',
              '  done', '  exec 3<&- 4<&-', 'done', 'echo GNU-COMPARISONS-DONE']
    (tree/'etc/gnusuites').write_bytes(('\n'.join(lines)+'\n').encode('latin-1'))
    # Build GNU's argument and environment helpers with the same native libc
    # used by other KyroOS command-line programs.
    for header in ('stdlib.h', 'string.h'):
        (work/header).write_text('#include <kyroolib.h>\n')
    for tool in ('recho', 'zecho', 'printenv'):
        src = work/(tool+'.c')
        shutil.copyfile(source/'support'/(tool+'.c'), src)
        subprocess.run([sys.executable, ROOT/'tools/kyrocc.py', '-I', work, src, '-o',
                        tree/'bin'/tool], check=True)
    with (tree/'boot/limine/limine.conf').open('a') as boot:
        for path in ('/etc/gnusuites', '/bin/recho', '/bin/zecho', '/bin/printenv'):
            print('    module_path: boot():'+path, file=boot)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kvm', action='store_true')
    parser.add_argument('--kernel', type=Path, help='kernel to test with the staged userspace')
    parser.add_argument('--source-archive', type=Path,
                        default=Path(os.getenv('KYRO_DISTFILES', Path.home()/'.cache/kyroos/distfiles'))/'bash-5.3.tar.gz')
    parser.add_argument('--suite', action='append', choices=SUITES+ADDITIONAL,
                        help='compare a specific suite (repeatable), including additional porting probes')
    args = parser.parse_args()
    suites = tuple(dict.fromkeys(args.suite or SUITES))
    with tempfile.TemporaryDirectory(prefix='kyro-bash-suites-') as name:
        work = Path(name)
        tree = work/'iso'
        shutil.copytree(ROOT/'build/isodir', tree)
        if args.kernel:
            shutil.copyfile(args.kernel, tree/'boot/kernel.elf')
        write_fixture(unpack_sources(args.source_archive.resolve(), work), tree, work, suites)
        iso = work/'test.iso'
        subprocess.run(['xorriso', '-as', 'mkisofs', '-quiet', '-R', '-J', '-iso-level', '3',
                        '-b', 'boot/limine/limine-bios-cd.bin', '-no-emul-boot', '-boot-load-size',
                        '4', '-boot-info-table', '-o', iso, tree], check=True)
        disk = work/'empty.raw'
        with disk.open('xb') as f:
            f.truncate(4 << 20)
        log = guest(disk, iso, args.kvm, [('user', 'user@kyroos'), ('bash /etc/gnusuites', 'user@kyroos')])
        missing = [s for s in suites if 'GNU-PASS '+s not in log.splitlines()]
        if missing:
            details = '\n'.join(l for l in log.splitlines() if l.startswith('GNU-DIFF '))
            raise SystemExit('GNU output mismatch: '+', '.join(missing)+'\n'+(details or log[-3000:]))
        print(f'PASS {len(suites)} GNU Bash reference suites: '+', '.join(suites))


if __name__ == '__main__':
    main()

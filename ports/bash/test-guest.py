"""Install a Bash ELF in a private live image and run non-interactive regression tests."""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import tarfile
import hashlib
import os
import re

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tests'))
from test_installer_preflight import guest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--kernel', type=Path, help='test this kernel in the private image')
    parser.add_argument('--kvm', action='store_true')
    parser.add_argument('--source-archive', type=Path, default=Path(os.environ.get('KYRO_DISTFILES',Path.home()/'.cache/kyroos/distfiles'))/'bash-5.3.tar.gz')
    args = parser.parse_args()
    digest = (ROOT/'ports/bash/sources.sha256').read_text().split()[0]
    if hashlib.sha256(args.source_archive.read_bytes()).hexdigest() != digest:
        parser.error('unexpected source archive digest')
    with tempfile.TemporaryDirectory(prefix='kyro-bash-test-') as name:
        work = Path(name)
        tree = work/'iso'
        shutil.copytree(ROOT/'build/isodir',tree)
        shutil.copyfile(args.binary, tree/'bin/bash')
        if args.kernel:
            shutil.copyfile(args.kernel,tree/'boot/kernel.elf')
        (tree/'etc/jobloop').write_text("echo JOB-STARTED\nwhile :; do :; done\n")
        for source, binary in [('net-echo-test.c','bashnetecho'),('job-test.c','jobcheck')]:
            subprocess.run([sys.executable,ROOT/'tools/kyrocc.py',ROOT/'ports/bash'/source,
                            '-o',tree/'bin'/binary],check=True)
        for config in ('hosts','services'):
            shutil.copyfile(ROOT/'etc'/config,tree/'etc'/config)
        with (tree/'etc/services').open('a') as f:
            print('bash-test-echo 42512/tcp',file=f)
        for script in ('flowcheck.sh','shellcheck.sh'):
            shutil.copyfile(ROOT/'etc'/script,tree/'etc'/script)
        shutil.copyfile(ROOT/'ports/bash/guest-test.sh',tree/'etc/gnutest')
        with tarfile.open(args.source_archive) as tar:
            for test in ('casemod','posixpat'):
                for suffix in ('tests','right'):
                    name = f'{test}.{suffix}'
                    (tree/'etc'/name).write_bytes(tar.extractfile('bash-5.3/tests/'+name).read())
        boot = tree/'boot/limine/limine.conf'
        config = boot.read_text()
        with boot.open('a') as f:
            for path in ('/bin/jobcheck','/etc/jobloop','/bin/bashnetecho','/etc/hosts','/etc/services'):
                line = '    module_path: boot():'+path
                if line not in config.splitlines():
                    print(line,file=f)
            for name in ('casemod.tests','casemod.right','posixpat.tests','posixpat.right'):
                print('    module_path: boot():/etc/'+name,file=f)
            print('    module_path: boot():/etc/gnutest',file=f)
        iso = work/'test.iso'
        subprocess.run(['xorriso','-as','mkisofs','-quiet','-R','-J','-iso-level','3',
                        '-b','boot/limine/limine-bios-cd.bin','-no-emul-boot','-boot-load-size','4',
                        '-boot-info-table','-o',iso,tree],check=True)
        disk = work/'private.raw'
        with disk.open('xb') as f:
            f.truncate(4<<20)
        output = guest(disk,iso,args.kvm,[('user','user@kyroos'),('bash /etc/gnutest','GNU-BASH-GUEST-OK'),
                                         ('bash','bash-5.3$ '),
                                         ('type history','history is a shell builtin'),
                                         ('bash /etc/jobloop','JOB-STARTED'),
                                         (['ctrl-z'],'Stopped'),
                                         ('bg','bash /etc/jobloop'),
                                         ('jobs','Running'),
                                         ('fg','bash /etc/jobloop'),
                                         (['ctrl-c'],'bash-5.3$ '),
                                         ('exit','user@kyroos')])
        for marker in ('GNU-BASH-LANGUAGE-OK','GNU-BASH-NET-OK','GNU-BASH-TRAP-OK','FLOW-CHECK-OK','SCRIPT: functions ok'):
            assert marker in output, marker
        # QEMU's disconnected NIC logs DHCP retries to the same serial console.
        clean = re.sub(r'DHCP: (?:retransmit DISCOVER \(\d+\)|no response after retries, restarting DISCOVER)\r?\n','',output)
        assert 'type history' in clean, 'Readline keyboard echo missing'
        print('PASS GNU Bash, Readline, foreground stop/bg/jobs/fg/interrupt, native group wait statuses, asynchronous USR1 trap, process substitutions, TCP/IPv4 and UDP/IPv4+IPv6 echo, failed TCP connection, upstream casemod and posixpat, KyroOS shell scripts')


if __name__ == '__main__':
    main()

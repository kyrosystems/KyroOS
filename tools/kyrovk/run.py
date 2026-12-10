#!/usr/bin/env python3
"""Start a private Vulkan renderer and connect it to one QEMU instance."""
from contextlib import contextmanager, ExitStack
from pathlib import Path
import os
import signal
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
RENDERER = HERE.parents[1] / 'build/kyrovk/renderer'
SIZE = 64 << 20


@contextmanager
def bridge():
    subprocess.run(['make', '-s', '-C', HERE], check=True, env={**os.environ, 'MAKEFLAGS': ''})
    with tempfile.TemporaryDirectory(prefix='kyrovk-') as tmp:
        path = Path(tmp) / 'queue'
        with path.open('x+b', buffering=0) as shared:
            shared.truncate(SIZE)
            renderer = subprocess.Popen([RENDERER, path])
            try:
                for _ in range(500):
                    if renderer.poll() is not None:
                        raise RuntimeError('Vulkan initialization failed')
                    shared.seek(0)
                    if shared.read(4) == b'KVG1':
                        break
                    time.sleep(.01)
                else:
                    raise RuntimeError('Vulkan startup timed out')
                yield ['-object', f'memory-backend-file,size={SIZE},share=on,mem-path={str(path).replace(",",",,")},id=kyrogpu',
                       '-device', 'ivshmem-plain,memdev=kyrogpu']
            finally:
                renderer.terminate()
                try:
                    renderer.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    renderer.kill()
                    renderer.wait()


def main():
    args = sys.argv[1:]
    auto = args[:1] == ['--auto']
    if auto:
        args.pop(0)
    if not args or '-daemonize' in args:
        sys.exit('Usage: run.py [--auto] QEMU_OPTIONS (foreground only)')
    with ExitStack() as stack:
        try:
            gpu = stack.enter_context(bridge())
        except (OSError, RuntimeError, subprocess.CalledProcessError) as e:
            if not auto:
                sys.exit(str(e))
            print(f'KyroVK: {e}. Using guest CPU rendering.', file=sys.stderr)
            gpu = []
        vm = subprocess.Popen([os.environ.get('QEMU', 'qemu-system-x86_64'), *args, *gpu])
        signal.signal(signal.SIGTERM, lambda *_: vm.terminate())
        try:
            return vm.wait()
        finally:
            if vm.poll() is None:
                vm.terminate()
                vm.wait()


if __name__ == '__main__':
    sys.exit(main())

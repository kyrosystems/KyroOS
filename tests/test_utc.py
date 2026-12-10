#!/usr/bin/env python3
"""Compare the guest's UTC conversion to the host without issuing guest syscalls."""
import ctypes
from datetime import datetime, timezone
from pathlib import Path
import random
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as work:
    temp = Path(work)
    # Copy only this unit and its public header, so the syscall adapter stays isolated.
    for filename in ('utc.c','time.h'):
        (temp/filename).write_bytes((ROOT/'userspace/lib/libc'/filename).read_bytes())
    (temp/'kyroolib.h').write_text('''
#define CLOCK_REALTIME 0
struct timespec { long tv_sec, tv_nsec; };
static int clock_gettime(int id, struct timespec *ts) {
    (void)id; ts->tv_sec=1709164800; return 0;
}
''')
    subprocess.run(['cc','-std=c11','-shared','-fPIC','-O2','-Wall','-Werror',
                    temp/'utc.c','-o',temp/'utc.so'],check=True)
    lib=ctypes.CDLL(str(temp/'utc.so'))
    value=ctypes.c_int64()
    lib.time.restype=ctypes.c_int64
    assert lib.time(ctypes.byref(value))==value.value==1709164800
    lib.gmtime_r.restype=ctypes.c_void_p
    result=(ctypes.c_int*9)()
    rng=random.Random(1854)
    cases=[-2203891200,-1,0,951782400,1709164800,2147483648,4107542400,253402300799]
    cases += [rng.randrange(-2208988800,16725225600) for _ in range(4096)]
    for stamp in cases:
        value.value=stamp
        assert lib.gmtime_r(ctypes.byref(value),result)==ctypes.addressof(result)
        dt=datetime.fromtimestamp(stamp,timezone.utc)
        assert list(result)==[dt.second,dt.minute,dt.hour,dt.day,dt.month-1,dt.year-1900,
                              (dt.weekday()+1)%7,dt.timetuple().tm_yday-1,0],stamp
    for stamp in (-(1<<63),(1<<63)-1):
        value.value=stamp
        assert not lib.gmtime_r(ctypes.byref(value),result)
    print('PASS UTC conversion, leap years, 2038, negative timestamps and overflow')

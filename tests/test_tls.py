#!/usr/bin/env python3
"""Exercise the actual TLS implementation with host sockets and an ephemeral OpenSSL server."""
import ctypes
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as work:
    tmp = Path(work)
    (tmp/'kyroolib.h').write_text('#include <stdlib.h>\n#include <string.h>\n#include <unistd.h>\n#include <fcntl.h>\n')
    subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-I',work,ROOT/'userspace/lib/libtls/tls13.c',
                    '-o',tmp/'client.so'],check=True)
    lib = ctypes.CDLL(str(tmp/'client.so'))
    ptr = ctypes.c_void_p
    lib.tls_create_session.argtypes=[ctypes.c_int,ctypes.c_char_p]
    lib.tls_create_session.restype=ptr
    for func in (lib.tls_handshake,lib.tls_destroy_session):
        func.argtypes=[ptr]
    for func in (lib.tls_send,lib.tls_recv):
        func.argtypes=[ptr,ptr,ctypes.c_size_t]
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-keyout',tmp/'key','-out',tmp/'cert',
                    '-noenc','-days','1','-subj','/CN=localhost'],check=True,stderr=subprocess.DEVNULL)
    ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version=ctx.maximum_version=ssl.TLSVersion.TLSv1_3
    ctx.load_cert_chain(tmp/'cert',tmp/'key')
    def server(s):
        try:
            with ctx.wrap_socket(s,server_side=True) as conn:
                assert conn.recv(4)==b'ping'
                conn.sendall(b'pong')
        except (OSError,ssl.SSLError):
            return
    a,b=socket.socketpair()
    b.settimeout(5)
    worker=threading.Thread(target=server,args=(b,),daemon=True)
    worker.start()
    with a:
        session=lib.tls_create_session(a.fileno(),b'localhost')
        assert session
        try:
            assert lib.tls_handshake(session)==0, 'OpenSSL handshake failed'
            assert lib.tls_send(session,b'ping',4)==4
            out=ctypes.create_string_buffer(4)
            assert lib.tls_recv(session,out,4)==4 and out.raw==b'pong'
            assert lib.tls_recv(session,out,4)<0, 'unauthenticated EOF'
        finally:
            lib.tls_destroy_session(session)
    worker.join(5)
    assert not worker.is_alive()
    for packet in (b'\x16\x03\x03\xff\xff', b'\x14\x03\x03\x00\x01\x02',
                   b'\x16\x03\x03\x00\x2a\x02'+bytes(41)):
        a,b=socket.socketpair()
        with a,b:
            b.sendall(packet)
            b.shutdown(socket.SHUT_WR)
            session=lib.tls_create_session(a.fileno(),b'localhost')
            assert session and lib.tls_handshake(session)<0
            lib.tls_destroy_session(session)
    print('PASS TLS 1.3 record exchange, truncated stream and malformed handshake rejection')

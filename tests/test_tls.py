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
    (tmp/'kyroolib.h').write_text("""
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
static int rng_fd = -1;
static int budget = -1;
void set_entropy_budget(int bytes) { budget = bytes; }
static int test_open(const char *path, int flags) {
    int fd = open(path,flags);
    if (!strcmp(path,"/dev/urandom")) rng_fd = fd;
    return fd;
}
static ssize_t test_read(int fd, void *buf, size_t count) {
    if (fd != rng_fd || budget < 0) return read(fd,buf,count);
    if (!budget) return -1;
    if (count > (size_t)budget) count = (size_t)budget;
    ssize_t n = read(fd,buf,count);
    if (n > 0) budget -= n;
    return n;
}
static int test_close(int fd) {
    if (fd == rng_fd) rng_fd = -1;
    return close(fd);
}
#define open test_open
#define read test_read
#define close test_close
""")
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
    # Fail in the client random, private key or legacy session ID. Even a
    # partially filled request must abort before a ClientHello reaches the peer.
    for budget in (0, 7, 31, 32, 33, 63, 64, 95):
        lib.set_entropy_budget(budget)
        a,b = socket.socketpair()
        with a,b:
            b.shutdown(socket.SHUT_WR)
            session = lib.tls_create_session(a.fileno(),b'localhost')
            if budget < 64:
                assert not session
            else:
                assert session and lib.tls_handshake(session) < 0
                lib.tls_destroy_session(session)
            a.shutdown(socket.SHUT_WR)
            assert b.recv(1) == b'', 'entropy failure leaked ClientHello'
    lib.set_entropy_budget(-1)
    print('PASS no ClientHello after eight missing or partial entropy reads')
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

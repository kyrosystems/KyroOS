#!/usr/bin/env python3
"""Exercise the actual TLS implementation with host sockets and an ephemeral OpenSSL server."""
import ctypes
from datetime import datetime, timedelta, timezone
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa, padding
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
import sys
from pathlib import Path
import socket
import ssl
import subprocess
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory() as work:
    tmp = Path(work)
    now = datetime.now(timezone.utc)
    der = serialization.Encoding.DER
    pem = serialization.Encoding.PEM
    def issue(key, signer=None, *, ca=False, name='localhost', alt=True,
              client=False, signing=True, start=-1, end=2):
        subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
        issuer = signer[0].subject if signer else subject
        builder = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
            .public_key(key.public_key()).serial_number(x509.random_serial_number())
            .not_valid_before(now+timedelta(days=start)).not_valid_after(now+timedelta(days=end))
            .add_extension(x509.BasicConstraints(ca=ca,path_length=None),critical=True)
            .add_extension(x509.KeyUsage(signing,False,not signing,False,False,
                                         ca,ca,False,False),critical=True))
        if not ca:
            purpose = ExtendedKeyUsageOID.CLIENT_AUTH if client else ExtendedKeyUsageOID.SERVER_AUTH
            builder = builder.add_extension(x509.ExtendedKeyUsage([purpose]),critical=False)
            if alt:
                builder = builder.add_extension(x509.SubjectAlternativeName([x509.DNSName(name)]),False)
        return builder.sign(signer[1] if signer else key,hashes.SHA256()),key
    def rsa_key():
        return rsa.generate_private_key(public_exponent=65537,key_size=2048)
    ca = issue(rsa_key(),ca=True,name='temporary root')
    issuing = issue(rsa_key(),ca,ca=True,name='temporary issuer')
    leaf = issue(rsa_key(), issuing)
    (tmp/'ca.der').write_bytes(ca[0].public_bytes(der))
    import hashlib
    blocked_key=rsa_key()
    key_der=blocked_key.public_key().public_bytes(der,serialization.PublicFormat.SubjectPublicKeyInfo)
    (tmp/'blocked').write_text(hashlib.sha256(key_der).hexdigest()+'\n')
    subprocess.run([sys.executable,ROOT/'tools/tls_roots.py',tmp/'trust_roots.h',tmp/'blocked',
                    tmp/'ca.der'],check=True)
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
    mbed = ROOT/'userspace/lib/mbedtls'
    client = ROOT/'userspace/lib/libtls'
    subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-I',work,'-I',mbed/'include',
                    '-I',mbed,'-I',mbed/'library','-DMBEDTLS_CONFIG_FILE="kyro_config.h"',
                    client/'tls13.c',client/'verify.c',*sorted((mbed/'library').glob('*.c')),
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
    def connect(creds,host=b'localhost',trusted=False,intermediate=True):
        cert,key=creds
        (tmp/'cert').write_bytes(cert.public_bytes(pem) +
                                 (issuing[0].public_bytes(pem) if intermediate else b''))
        (tmp/'key').write_bytes(key.private_bytes(pem,serialization.PrivateFormat.PKCS8,
                                                 serialization.NoEncryption()))
        ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.minimum_version=ctx.maximum_version=ssl.TLSVersion.TLSv1_3
        ctx.load_cert_chain(tmp/'cert',tmp/'key')
        def server(s):
            try:
                with ctx.wrap_socket(s,server_side=True) as conn:
                    if conn.recv(4)==b'ping':
                        conn.sendall(b'pong')
            except OSError:
                return
        a,b=socket.socketpair()
        a.settimeout(None)
        b.settimeout(5)
        worker=threading.Thread(target=server,args=(b,),daemon=True)
        worker.start()
        with a:
            session=lib.tls_create_session(a.fileno(),host)
            assert session
            try:
                rc=lib.tls_handshake(session)
                assert (rc==0)==trusted,(host,cert.serial_number,rc,trusted)
                if trusted:
                    assert lib.tls_send(session,b'ping',4)==4
                    out=ctypes.create_string_buffer(4)
                    assert lib.tls_recv(session,out,4)==4 and out.raw==b'pong'
                    assert lib.tls_recv(session,out,4)<0, 'unauthenticated EOF'
                else:
                    assert lib.tls_send(session,b'ping',4)<0
            finally:
                lib.tls_destroy_session(session)
        worker.join(5)
        assert not worker.is_alive()
    connect(leaf,trusted=True)
    for curve in (ec.SECP256R1(),ec.SECP384R1()):
        connect(issue(ec.generate_private_key(curve),issuing),trusted=True)
    connect(issue(blocked_key,issuing))
    connect(issue(blocked_key,issuing))  # reissued with the same distrusted public key
    connect(leaf,host=b'other.example')
    connect(leaf,intermediate=False)
    connect(issue(rsa_key()),intermediate=False)
    for params in (dict(start=-3,end=-1),dict(start=1,end=2),dict(client=True),
                   dict(signing=False),dict(alt=False)):
        connect(issue(leaf[1],issuing,**params))
    print('PASS RSA and ECDSA chains, wrong host, missing issuer, self-signed, validity, usage, SPKI distrust and SAN')
    def u24(n):
        return n.to_bytes(3,'big')
    def flight(*certs):
        body=b''.join(u24(len(c))+c+bytes(2) for c in certs)
        return bytes(1)+u24(len(body))+body
    def corrupt(data):
        return data[:-1]+bytes([data[-1]^1])
    lib.tls_check_chain.argtypes=[ctypes.c_char_p,ptr,ctypes.c_size_t]
    lib.tls_check_chain.restype=ptr
    lib.tls_free_peer.argtypes=[ptr]
    lib.tls_check_signature.argtypes=[ptr,ptr,ptr,ctypes.c_size_t]
    entity=leaf[0].public_bytes(der)
    parent=issuing[0].public_bytes(der)
    chain=flight(entity,parent)
    for bad in (flight(corrupt(entity),parent),flight(entity,corrupt(parent)),
                flight(entity+bytes(1),parent),chain[:-1],chain[:4],bytes(4)):
        assert not lib.tls_check_chain(b'localhost',bad,len(bad))
    peer=lib.tls_check_chain(b'localhost',chain,len(chain))
    assert peer
    try:
        digest=bytes(range(32))
        signed=b' '*64+b'TLS 1.3, server CertificateVerify'+bytes(1)+digest
        def signature(salt):
            sig=leaf[1].sign(signed,padding.PSS(mgf=padding.MGF1(hashes.SHA256()),
                                                salt_length=salt),hashes.SHA256())
            return bytes([8,4])+len(sig).to_bytes(2,'big')+sig
        valid=signature(32)
        assert lib.tls_check_signature(peer,digest,valid,len(valid))==0
        for bad in (corrupt(valid),signature(20),bytes([4,1])+valid[2:],valid[:-1]):
            assert lib.tls_check_signature(peer,digest,bad,len(bad))!=0
        assert lib.tls_check_signature(peer,corrupt(digest),valid,len(valid))!=0
    finally:
        lib.tls_free_peer(peer)
    print('PASS forged certificates, CertificateVerify signature, salt, scheme and transcript rejected')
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

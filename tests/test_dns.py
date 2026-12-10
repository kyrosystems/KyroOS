#!/usr/bin/env python3
"""Inject forged datagrams through the real DNS resolver and receive handler."""
import ctypes as c
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SERVER, LOCAL, ANSWER = 0x0a000203, 0x0a00020f, 0xc0000201
QUERY = b'\x03www\x07EXAMPLE\x03org\0'
OWNER = b'\xc0\x0c'
ALIAS = b'\x05alias\xc0\x10'
ADDRESS = bytes.fromhex('c0000201')


def rr(name=OWNER, kind=1, data=ADDRESS, cls=1):
    return name + struct.pack('!HHIH', kind, cls, 60, len(data)) + data


def reply(*answers, ident=0xabcd, flags=0x8180, name=QUERY, qtype=1, qclass=1, questions=1):
    return (struct.pack('!6H', ident, flags, questions, len(answers), 0, 0) +
            name + struct.pack('!HH', qtype, qclass) + b''.join(answers))


with tempfile.TemporaryDirectory() as work:
    tmp = Path(work)
    (tmp/'adapter.c').write_text(r"""
#include "dns.c"

static const uint8_t *incoming;
static size_t size;
static ipv4_header_t ip;
static udp_header_t udp;
static udp_handler_t handler;
static unsigned sends, clock_ticks, no_entropy;

void klog(log_level_t level, const char *fmt, ...) { (void)level; (void)fmt; }
uint64_t spinlock_acquire_irqsave(spinlock_t *l) { (void)l; return 0; }
void spinlock_release_irqrestore(spinlock_t *l, uint64_t f) { (void)l; (void)f; }
uint32_t ip_get_local_ip(void) { return 0x0a00020f; }
void net_poll(void) {}
void schedule(void) {}
uint64_t timer_get_ticks(void) { return clock_ticks += 500; }
int random_get_bytes(void *buf, size_t count) {
    if (no_entropy || count != 2) return -1;
    *(uint16_t *)buf = 0xabcd;
    return 0;
}
void udp_register_handler(uint16_t port, udp_handler_t cb) {
    if (port == 5300) handler = cb;
}
void udp_send_packet(uint32_t server, uint16_t src, uint16_t dst, const uint8_t *msg, size_t n) {
    ++sends;
    if (server != 0x0a000203 || src != 5300 || dst != 53 || n < 12 ||
        dns_u16(msg) != 0xabcd) return;
    handler(NULL, &ip, &udp, incoming, size);
}
unsigned send_count(void) { return sends; }
uint32_t lookup(const uint8_t *p, size_t n, uint32_t src, uint32_t dst, uint16_t sport,
                uint16_t dport, int delta, unsigned unavailable) {
    incoming = p;
    size = n;
    sends = 0;
    no_entropy = unavailable;
    ip.src_ip = __builtin_bswap32(src);
    ip.dest_ip = __builtin_bswap32(dst);
    udp.src_port = __builtin_bswap16(sport);
    udp.dest_port = __builtin_bswap16(dport);
    udp.length = __builtin_bswap16(n + sizeof(udp) + delta);
    dns_init(0x0a000203);
    return dns_resolve("www.example.org");
}
""")
    subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-Wextra','-Werror','-ffreestanding',
                    '-Isrc/kernel','-Isrc/include','-Ilimine',tmp/'adapter.c',
                    '-Wl,-z,defs','-o',tmp/'dns.so'],cwd=ROOT,check=True)
    lib = c.CDLL(str(tmp/'dns.so'))
    lib.lookup.argtypes = [c.c_char_p,c.c_size_t,c.c_uint32,c.c_uint32,
                           c.c_uint16,c.c_uint16,c.c_int,c.c_uint]
    lib.lookup.restype = c.c_uint32

    def lookup(msg, src=SERVER, dst=LOCAL, sport=53, dport=5300, delta=0, no_entropy=False):
        return lib.lookup(msg, len(msg), src, dst, sport, dport, delta, no_entropy)

    good = reply(rr())
    assert lookup(good) == ANSWER and lib.send_count() == 1
    assert lookup(good, no_entropy=True) == 0 and lib.send_count() == 0
    for bad in (dict(src=LOCAL),dict(dst=SERVER),dict(sport=54),dict(dport=5353),dict(delta=-1)):
        assert not lookup(good, **bad), bad
    cname = rr(OWNER,5,ALIAS)
    for packet in (reply(cname,rr(ALIAS)),reply(rr(ALIAS),cname),
                   reply(rr(ALIAS,data=b'evil'),rr())):
        assert lookup(packet) == ANSWER
    for packet in (
            reply(rr(),ident=42), reply(rr(),questions=2), reply(rr(),name=b'\x04evil\0'),
            reply(rr(),qclass=3), reply(rr(),qtype=28), reply(rr(cls=3)), reply(rr(ALIAS)),
            reply(rr(data=b'abc')), reply(rr(),rr(OWNER,5,ALIAS)), reply(cname),
            reply(cname,rr(ALIAS,5,OWNER)), reply(rr(b'\xc0\x21')), reply(rr(b'\xc0\x00')),
            reply(rr(OWNER,5,ALIAS+b'\0'),rr(ALIAS)), reply(rr(),b'\xc0'),
            good + bytes(512), good + b'\0'):
        assert not lookup(packet), packet
    for flags in (0x0180,0x8380,0x8980,0x8183,0x81c0):
        assert not lookup(reply(rr(),flags=flags))
    for n in range(len(good)):
        assert not lookup(good[:n]), n
    assert lookup(good) == ANSWER
    print('PASS DNS endpoint and question binding, alias chains, truncation and forgery rejection')

#!/usr/bin/env python3
"""Exercise router discovery and SLAAC lifetimes in a private Ethernet VM."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
import time

from test_ipv6 import ROOT, ip
from test_ipv6_routing import guest, packet, ICMP6, UDP


def policy():
    with tempfile.TemporaryDirectory() as work:
        exe=Path(work)/'lifetimes'
        subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-I',ROOT/'src/include',
                        ROOT/'src/kernel/ipv6_autoconf.c',ROOT/'tests/ipv6_ra_lifetimes.c',
                        '-o',exe],check=True)
        subprocess.run([exe],check=True)
        print('PASS RFC 4862 valid lifetime updates, preferred expiry and infinite lifetimes')


def prefix(address, valid=150, preferred=120, flags=0xc0):
    return struct.pack('!BBBBIII16s',3,4,64,flags,valid,preferred,0,ip(address))


def advertise(link, router, lifetime, *options, hop=255, preference=0):
    body = struct.pack('!BBHBBHII',134,0,0,64,preference<<3,lifetime,0,0)
    body += bytes([1,1])+link.peer_mac+b''.join(options)
    link.send(packet(ip(router),ip('ff02::1'),ICMP6,body,hop))


def run(args):
    with guest(args,1) as ((link,),wait,enter):
        link.solicitation(link.router_local,True)
        rs=link.recv(allow_rs=True)
        assert rs[40]==133
        wait('kyroos login:')
        enter('root')
        wait('KyroOS Tmux')
        offer=prefix('fd42:10::')
        addr=ip('fd42:10:0:0:5054:ff:fe00:1')
        advertise(link,'fd42::9',90,offer)
        advertise(link,'fe80::9',90,offer,hop=254)
        advertise(link,'fe80::9',90,offer,b'\x08\x00')
        wait('address ::/0 none via ::',enter('ip6 show 1'))
        advertise(link,'fe80::9',90,offer)
        link.solicitation(addr,True)
        wait('IPv6: configured address ready on scope 1')
        wait('fd42:10::5054:ff:fe00:1/64 ready via fe80::9',enter('ip6 show 1'))

        # Exchange an ordinary UDP payload with a remote prefix using only
        # the advertised prefix and default router.
        remote=ip('fd42:20::8')
        enter('net6check route fd42:20::8')
        link.solicitation(ip('fe80::9'))
        link.advertise(ip('fe80::9'))
        udp=link.recv()
        assert udp[6]==UDP and udp[8:40]==addr+remote and udp[48:]==b'kyro6'
        port,dest=struct.unpack_from('!HH',udp,40)
        assert dest==4242
        link.send(packet(remote,addr,UDP,struct.pack('!HHHH',dest,port,13,0)+b'pong6'))
        assert link.recv()[48:]==b'ack6'
        wait('NET6CHECK: PASS routed UDP through gateway')

        # One more router, then fall back after its advertised lifetime.
        advertise(link,'fe80::7',5,preference=1)
        wait('ready via fe80::7',enter('ip6 show 1'))
        enter('ip6 via 1 fe80::8')
        wait('ready via fe80::8',enter('ip6 show 1'))
        enter('ip6 via 1 none')
        time.sleep(5)
        wait('ready via fe80::9',enter('ip6 show 1'))
        advertise(link,'fe80::9',0)
        wait('ready via ::',enter('ip6 show 1'))

        # A zero preferred lifetime deprecates immediately, but the
        # unauthenticated zero-valid PIO must not erase a valid address.
        advertise(link,'fe80::9',0,prefix('fd42:10::',0,0))
        wait('SLAAC deprecated preferred 0',enter('ip6 auto 1'))
        wait('fd42:10::5054:ff:fe00:1/64 ready via ::',enter('ip6 show 1'))
        enter('ip6 auto 1 off')
        advertise(link,'fe80::9',100,offer)
        wait('discovery off SLAAC no',enter('ip6 auto 1'))
        wait('address ::/0 none via ::',enter('ip6 show 1'))

        # With A only, even addresses sharing the prefix go to the gateway.
        start=enter('ip6 auto 1 on')
        advertise(link,'fe80::9',60,prefix('fd42:10::',11,0,0x40))
        link.solicitation(addr,True)
        wait('IPv6: configured address ready on scope 1',start)
        enter('net6check route fd42:10::a')
        link.solicitation(ip('fe80::9'))
        link.advertise(ip('fe80::9'))
        pkt=link.recv()
        assert pkt[24:40]==ip('fd42:10::a') and pkt[48:]==b'kyro6'
        port=struct.unpack_from('!H',pkt,40)[0]
        link.send(packet(ip('fd42:10::a'),addr,UDP,struct.pack('!HHHH',4242,port,13,0)+b'pong6'))
        assert link.recv()[48:]==b'ack6'
        time.sleep(11)
        wait('address ::/0 none via fe80::9',enter('ip6 show 1'))
        print('PASS router solicitation, RA header and option checks, SLAAC DAD, UDP using '
              'discovered route, router preference, expiration and withdrawal, manual override, '
              'preferred and valid address lifetimes, independent A and L flags')


def slirp(args):
    with guest(args,0) as (_,wait,enter):
        wait('kyroos login:')
        enter('user')
        wait('KyroOS Tmux')
        wait('IPv6: configured address ready on scope 1')
        wait('fd42:4b79:726f:0:5054:ff:fe00:1/64 ready via fe80:',enter('ip6 show 1'))
        print('PASS unprivileged discovery of QEMU user network router and ULA prefix')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    parser.add_argument('--iso',type=Path)
    parser.add_argument('--kvm',action='store_true')
    parser.add_argument('--slirp',action='store_true',help='Use QEMU user networking as the IPv6 router')
    args=parser.parse_args()
    args.iso=args.iso or max(ROOT.glob('KyroOS-*.iso'),key=lambda p:p.stat().st_mtime)
    policy()
    (slirp if args.slirp else run)(args)

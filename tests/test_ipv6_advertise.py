#!/usr/bin/env python3
"""Verify RFC 4861 wire advertisements, then route UDP between two SLAAC guests."""
import argparse
from contextlib import ExitStack
from pathlib import Path
import socket
import struct
import time

from test_ipv6 import ROOT, ip
from test_ipv6_routing import guest, packet, ICMP6


def verify_advert(link, active, timeout=35):
    pkt=link.recv(timeout=timeout)
    assert pkt[6:8]==bytes([ICMP6,255]) and pkt[8:40]==link.router_local+ip('ff02::1')
    body=pkt[40:]
    assert len(body)==56 and body[:2]==bytes([134,0])
    assert struct.unpack_from('!H',body,6)[0]==(90 if active else 0)
    assert body[16:24]==bytes([1,1])+link.router_mac
    assert body[24:28]==bytes([3,4,64,0xc0])
    assert struct.unpack_from('!II',body,28)==((3600,1800) if active else (0,0))
    assert body[40:56]==ip('fd42:1::')


def wire(args):
    with guest(args,1) as ((link,),wait,enter):
        link.solicitation(link.router_local,True)
        wait('kyroos login:')
        enter('root')
        wait('KyroOS Tmux')
        wait('configuration failed',enter('ip6 advertise 1 on'))
        enter('ip6 forward on')
        start=enter('ip6 addr 1 fd42:1::1 64')
        link.solicitation(link.router,True)
        wait('IPv6: configured address ready',start)
        wait('advertising off',enter('ip6 advertise 1'))
        enter('ip6 advertise 1 on')
        verify_advert(link,True)
        # Solicited all-nodes replies share the multicast pacing timer.
        rs=bytes([133])+bytes(7)+bytes([1,1])+link.peer_mac
        link.send(packet(ip('fe80::a'),ip('ff02::2'),ICMP6,rs,255))
        verify_advert(link,True)
        verify_advert(link,True)  # No solicitation: the router sends periodically.
        # The next unsolicited interval is >=10 seconds. A new RS triggers
        # a response within the minimum multicast interval plus jitter.
        link.send(packet(bytes(16),ip('ff02::2'),ICMP6,bytes([133])+bytes(7),255))
        verify_advert(link,True,timeout=8)
        enter('ip6 advertise 1 off')
        for _ in range(3):
            verify_advert(link,False)
        wait('advertising off, withdrawals pending 0',enter('ip6 advertise 1'))
        print('PASS explicit enable, solicited and periodic RAs, router/prefix lifetimes '
              'and three final withdrawals')


def topology(args):
    with ExitStack() as stack:
        # Each pair connects exactly two QEMU NICs. No host IP forwarding or
        # simulated peer is involved in the two endpoint applications.
        left,rleft=socket.socketpair()
        right,rright=socket.socketpair()
        for fd in (left,rleft,right,rright): stack.callback(fd.close)
        mac=lambda suffix: bytes.fromhex('5254000000'+suffix)
        _,wait_r,cmd_r=stack.enter_context(guest(args,0,[(rleft,mac('01')),(rright,mac('02'))]))
        _,wait_l,cmd_l=stack.enter_context(guest(args,0,[(left,mac('11'))]))
        _,wait_b,cmd_b=stack.enter_context(guest(args,0,[(right,mac('22'))]))
        for wait,cmd,user in ((wait_r,cmd_r,'root'),(wait_l,cmd_l,'user'),(wait_b,cmd_b,'user')):
            wait('kyroos login:')
            cmd(user)
            wait('KyroOS Tmux')
        cmd_r('ip6 forward on')
        for idx in (1,2):
            start=cmd_r(f'ip6 addr {idx} fd42:{idx}::1 64')
            wait_r(f'IPv6: configured address ready on scope {idx}',start)
            cmd_r(f'ip6 advertise {idx} on')
        for wait,cmd,idx,suffix in ((wait_l,cmd_l,1,'11'),(wait_b,cmd_b,2,'22')):
            wait('IPv6: configured address ready on scope 1')
            wait(f'fd42:{idx}::5054:ff:fe00:{suffix}/64 ready via fe80::5054:ff:fe00:{idx}',
                 cmd('ip6 show 1'))
        endpoint='fd42:2::5054:ff:fe00:22'
        cmd_b('net6check serve '+endpoint)
        wait_b('NET6CHECK: routed UDP listener ready')
        cmd_l('net6check route '+endpoint)
        wait_l('NET6CHECK: PASS routed UDP through gateway')
        wait_b('NET6CHECK: PASS routed UDP reply acknowledged')
        # Stopping the router withdraws both defaults and deprecates the SLAAC
        # addresses. The unauthenticated valid lifetime obeys RFC 4862.
        cmd_r('ip6 forward off')
        time.sleep(4)
        for wait,cmd in ((wait_l,cmd_l),(wait_b,cmd_b)):
            wait('ready via :: forward off',cmd('ip6 show 1'))
            wait('SLAAC deprecated preferred 0',cmd('ip6 auto 1'))
        print('PASS three KyroOS guests: SLAAC on separate Ethernet segments, '
              'bidirectional UDP via a KyroOS router and default withdrawal on both hosts')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    parser.add_argument('--iso',type=Path)
    parser.add_argument('--kvm',action='store_true')
    parser.add_argument('--mode',choices=('all','wire','topology'),default='all')
    args=parser.parse_args()
    args.iso=args.iso or max(ROOT.glob('KyroOS-*.iso'),key=lambda p:p.stat().st_mtime)
    if args.mode!='topology': wire(args)
    if args.mode!='wire': topology(args)

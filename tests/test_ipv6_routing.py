#!/usr/bin/env python3
"""Boot a KyroOS router between two independent Ethernet socketpairs."""
import argparse
from contextlib import ExitStack, contextmanager
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

from test_ipv6 import checksum, ip, ROOT

UDP = 17
ICMP6 = 58


def packet(src, dst, proto, body, hops=64):
    offset = 2 if proto == ICMP6 else 6
    value = checksum(src, dst, proto, body)
    body = body[:offset] + struct.pack('!H', value or 65535) + body[offset+2:]
    return struct.pack('!IHBB', 0x61234567, len(body), proto, hops) + src + dst + body


def group(target):
    return ip('ff02::1:ff00:0')[:13] + target[-3:]


class Link:
    def __init__(self, resources, index):
        self.socket, self.child = socket.socketpair()
        resources.callback(self.socket.close)
        resources.callback(self.child.close)
        self.stream = resources.enter_context(self.socket.makefile('rb'))
        self.router_mac = bytes.fromhex(f'52540000000{index}')
        self.peer_mac = bytes.fromhex(f'02000000000{index}')
        self.router_local = ip(f'fe80::5054:ff:fe00:{index}')
        self.router = ip(f'fd42:{index}::1')
        self.peer = ip(f'fd42:{index}::2')

    def send(self, pkt):
        dest = b'\x33\x33'+pkt[36:40] if pkt[24]==255 else self.router_mac
        frame = dest + self.peer_mac + b'\x86\xdd' + pkt
        self.socket.sendall(struct.pack('!I', len(frame)) + frame)

    def recv(self, allow_rs=False, timeout=8):
        self.socket.settimeout(timeout)
        while True:
            size, = struct.unpack('!I', self.stream.read(4))
            assert 0 < size <= 65536
            frame = self.stream.read(size)
            if frame[12:14] != b'\x86\xdd':
                continue
            assert frame[6:12] == self.router_mac
            pkt = frame[14:54 + int.from_bytes(frame[18:20],'big')]
            assert pkt[0]>>4 == 6 and len(pkt) == 40 + int.from_bytes(pkt[4:6], 'big')
            assert frame[:6] == (b'\x33\x33'+pkt[36:40] if pkt[24]==255 else self.peer_mac)
            assert checksum(pkt[8:24], pkt[24:40], pkt[6], pkt[40:]) == 0
            if pkt[6]==ICMP6 and pkt[40]==133:
                assert pkt[7]==255 and pkt[8:40]==self.router_local+ip('ff02::2')
                assert pkt[48:]==bytes([1,1])+self.router_mac
                if not allow_rs:
                    continue
            return pkt

    def solicitation(self, target, dad=False):
        pkt = self.recv(timeout=40 if dad else 8)
        assert pkt[6:8] == bytes([ICMP6,255]) and pkt[8:24] == (bytes(16) if dad else self.router_local), pkt.hex()
        assert pkt[24:40] == group(target) and pkt[40:42] == bytes([135,0]) and pkt[48:64] == target
        assert pkt[64:] == (b'' if dad else bytes([1,1])+self.router_mac)

    def advertise(self, address, dad=False):
        body = bytes([136,0,0,0,32 if dad else 96,0,0,0])+address+bytes([2,1])+self.peer_mac
        self.send(packet(address, ip('ff02::1') if dad else self.router_local, ICMP6, body, 255))


@contextmanager
def guest(args, count, connections=()):
    with ExitStack() as stack:
        tmp=Path(stack.enter_context(tempfile.TemporaryDirectory()))
        log=tmp/'serial.log'
        links=[Link(stack,index+1) for index in range(count)]
        command = [args.qemu,'-m','256M','-cdrom',str(args.iso),'-display','none','-no-reboot',
                   '-serial',f'file:{log}','-monitor','stdio',
                   '-device','virtio-rng-pci,disable-modern=on,disable-legacy=off']
        if args.kvm:
            command += ['-accel','kvm','-cpu','host']
        interfaces=[(link.child,link.router_mac) for link in links]+list(connections)
        if not interfaces:
            command += ['-netdev','user,id=slirp,ipv6-net=fd42:4b79:726f::/64',
                        '-device','e1000,netdev=slirp,mac=52:54:00:00:00:01']
        for index,(endpoint,mac) in enumerate(interfaces):
            model = 'virtio-net-pci,disable-modern=on' if index else 'e1000'
            command += ['-netdev',f'socket,id=n{index},fd={endpoint.fileno()}',
                        '-device',f'{model},netdev=n{index},mac={mac.hex(":")}']
        vm = subprocess.Popen(command,pass_fds=tuple(endpoint.fileno() for endpoint,_ in interfaces),
                              stdin=subprocess.PIPE,stdout=subprocess.DEVNULL)
        def stop():
            vm.terminate()
            vm.wait(timeout=10)
        stack.callback(stop)
        def wait(marker, offset=0):
            end=time.monotonic()+40
            while time.monotonic()<end and vm.poll() is None:
                if log.exists() and marker in log.read_text(errors='replace')[offset:]:
                    return
                time.sleep(.05)
            raise AssertionError(f'missing {marker!r}\n'+log.read_text(errors='replace')[-1600:])
        def enter(line):
            offset=len(log.read_text(errors='replace'))
            keys={' ':'spc',':':'shift-semicolon'}
            for key in [*(keys.get(c,c) for c in line),'ret']:
                vm.stdin.write(f'sendkey {key} 35\n'.encode())
                vm.stdin.flush()
                time.sleep(.07)
            if line.startswith('ip6 '):
                wait('@kyroos',offset)
            return offset
        try:
            yield links, wait, enter
        except Exception:
            if log.exists(): print(log.read_text(errors='replace')[-1800:])
            raise


def run(args):
    with guest(args,2) as ((a,b),wait,enter):
        a.solicitation(a.router_local,True)
        b.solicitation(b.router_local,True)
        wait('kyroos login:')
        enter('root')
        wait('KyroOS Tmux')
        # A conflicting global address cannot enter the routing table.
        enter('ip6 addr 1 fd42:1::1 64')
        a.solicitation(a.router,True)
        a.advertise(a.router,True)
        wait('IPv6: duplicate configured address on scope 1')
        enter('ip6 show 1')
        wait('fd42:1::1/64 duplicate')
        for index,link in enumerate((a,b),1):
            start=enter(f'ip6 addr {index} fd42:{index}::1 64')
            link.solicitation(link.router,True)
            wait(f'IPv6: configured address ready on scope {index}',start)

        body=bytes([128,0,0,0,0,1,0,2])+b'two distinct networks'
        req=packet(a.peer,b.peer,ICMP6,body,23)
        # A disabled router must not have enqueued the first request:
        # only the second datagram may arrive at B after neighbor discovery.
        a.send(req)
        enter('ip6 forward on')
        req=packet(a.peer,b.peer,ICMP6,body+b'!',23)
        a.send(req)
        b.solicitation(b.peer)
        b.advertise(b.peer)
        assert b.recv()==req[:7]+bytes([22])+req[8:]
        reply=packet(b.peer,a.peer,ICMP6,bytes([129])+body[1:]+b'!',31)
        b.send(reply)
        a.solicitation(a.peer)
        a.advertise(a.peer)
        assert a.recv()==reply[:7]+bytes([30])+reply[8:]
        # Preserve source, destination, payload, traffic class and flow label.
        limited=packet(a.peer,b.peer,ICMP6,body,1)
        a.send(limited)
        expired=a.recv()
        assert expired[8:40]==a.router+a.peer and expired[40:42]==bytes([3,0])
        assert expired[48:]==limited

        # A connected route wins over a default. Only the gateway should be
        # resolved for the remote prefix; the IPv6 destination stays intact.
        enter('ip6 via 2 fe80::9')
        a.send(req)
        assert b.recv()==req[:7]+bytes([22])+req[8:]
        remote=ip('fd42:3::8')
        enter('net6check route fd42:3::8')
        b.solicitation(ip('fe80::9'))
        b.advertise(ip('fe80::9'))
        sent=b.recv()
        assert sent[6]==UDP and sent[8:40]==b.router+remote and sent[48:]==b'kyro6'
        src_port,dst_port=struct.unpack_from('!HH',sent,40)
        assert src_port and dst_port==4242
        b.send(packet(remote,b.router,UDP,struct.pack('!HHHH',4242,src_port,13,0)+b'pong6'))
        assert b.recv()[48:]==b'ack6'
        wait('NET6CHECK: PASS routed UDP through gateway')
        # A non-octet route and a host route both outrank the default.
        # Removing the narrower route sends the next datagram to the /65 gateway.
        enter('ip6 route 2 fd42:3:: 65 fe80::7')
        enter('ip6 route 2 fd42:3::8 128 fe80::6')
        wait('fd42:3::8/128 via fe80::6 scope 2',enter('ip6 routes 2'))
        for bits,gw in ((128,'fe80::6'),(65,'fe80::7')):
            route_pkt=packet(a.peer,remote,ICMP6,body,27)
            a.send(route_pkt)
            b.solicitation(ip(gw))
            b.advertise(ip(gw))
            assert b.recv()==route_pkt[:7]+bytes([26])+route_pkt[8:]
            prefix='fd42:3::8' if bits==128 else 'fd42:3::'
            enter(f'ip6 del 2 {prefix} {bits}')
        enter('ip6 via 2 none')
        wait('configuration failed',enter('ip6 via 2 fd42:2::9'))
        time.sleep(.15)
        a.send(packet(a.peer,remote,ICMP6,body))
        assert a.recv()[40:42]==bytes([1,0])
        print('PASS two isolated E1000/VirtIO links, global DAD, default-off forwarding, '
              'bidirectional transit, hop limit, connected and default routes, routed UDP and route removal')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    parser.add_argument('--iso',type=Path)
    parser.add_argument('--kvm',action='store_true')
    args=parser.parse_args()
    args.iso=args.iso or max(ROOT.glob('KyroOS-*.iso'),key=lambda p:p.stat().st_mtime)
    run(args)

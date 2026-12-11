#!/usr/bin/env python3
"""Exercise the actual guest IPv6 stack over a private QEMU socketpair, no TAP or root."""
import argparse
import ipaddress
import json
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
GUEST_MAC = bytes.fromhex("525400123456")
HOST_MAC = bytes.fromhex("020000000002")


def ip(text):
    return ipaddress.IPv6Address(text).packed


GUEST = ip("fe80::5054:ff:fe12:3456")
HOST = ip("fe80::2")
GROUP = ip("ff02::1:ff12:3456")
NODES = ip("ff02::1")


def checksum(src, dst, proto, payload):
    data = src + dst + struct.pack("!II", len(payload), proto) + payload
    if len(data) % 2:
        data += b"\0"
    total = sum(v for v, in struct.iter_unpack("!H", data))
    while total >> 16:
        total = (total & 65535) + (total >> 16)
    return total ^ 65535


class Peer:
    def __init__(self, link):
        self.link = link
        self.reader = link.makefile("rb")

    def send(self, src, dst, payload, proto=58, hop=255, corrupt=False):
        mac = b"\x33\x33" + dst[-4:] if dst[0] == 255 else GUEST_MAC
        header = mac + HOST_MAC + b"\x86\xdd" + struct.pack("!IHBB", 6 << 28, len(payload), proto, hop)
        offset = 2 if proto == 58 else 6
        value = checksum(src, dst, proto, payload)
        if proto == 17 and value == 0:
            value = 65535
        field = struct.pack("!H", value ^ int(corrupt))
        frame = header + src + dst + payload[:offset] + field + payload[offset+2:]
        self.link.sendall(struct.pack("!I", len(frame)) + frame)

    def recv(self, dst, typ, source=GUEST, timeout=8):
        end = time.monotonic() + timeout
        while True:
            self.link.settimeout(max(.01, end-time.monotonic()))
            size, = struct.unpack("!I", self.reader.read(4))
            assert size <= 65536
            frame = self.reader.read(size)
            if frame[12:14] != b"\x86\xdd":
                if time.monotonic() > end:
                    raise TimeoutError("no IPv6 frame")
                continue
            assert frame[6:12] == GUEST_MAC and frame[14] >> 4 == 6, frame.hex()
            if frame[20]==58 and frame[54]==133:
                routers=ip("ff02::2")
                assert frame[:6]==b"\x33\x33"+routers[-4:] and frame[21]==255
                assert frame[22:54]==GUEST+routers and checksum(GUEST,routers,58,frame[54:70])==0
                continue
            assert frame[:6] == (b"\x33\x33" + dst[-4:] if dst[0] == 255 else HOST_MAC)
            assert frame[22:38] == source and frame[38:54] == dst, frame.hex()
            n, proto, hop = struct.unpack_from("!HBB", frame, 18)
            body = frame[54:54+n]
            assert len(body) == n and checksum(source, dst, proto, body) == 0
            if typ == "udp":
                assert proto == 17 and body[6:8] != b"\0\0" and int.from_bytes(body[4:6], "big") == n
            else:
                assert proto == 58 and body[:2] == bytes([typ, 0]), body.hex()
                if typ in (135, 136):
                    assert hop == 255
            return body


def run(args, duplicate):
    model = "e1000" if args.nic=="e1000" else "virtio-net-pci,disable-modern=on,disable-legacy=off"
    with tempfile.TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as qmp:
        link, child = socket.socketpair()
        log = Path(tmp) / "serial.log"
        path = str(Path(tmp) / "qmp")
        cmd = [args.qemu, "-cdrom", str(args.iso), "-display", "none", "-m", "256M",
               "-serial", f"file:{log}", "-no-reboot", "-qmp", f"unix:{path},server=on,wait=off",
               "-netdev", f"socket,id=lan,fd={child.fileno()}",
               "-device", f"{model},netdev=lan,mac=52:54:00:12:34:56",
               "-device", "virtio-rng-pci,disable-modern=on,disable-legacy=off"]
        proc = subprocess.Popen(cmd, pass_fds=(child.fileno(),))
        child.close()
        peer = Peer(link)

        def wait(marker, timeout=20):
            end = time.monotonic()+timeout
            while time.monotonic() < end and proc.poll() is None:
                if marker in log.read_text(errors="replace"):
                    return
                time.sleep(.05)
            raise RuntimeError(f"Missing guest output {marker!r}")

        def request(name, **args):
            stream.write((json.dumps(dict(execute=name, arguments=args))+"\n").encode())
            stream.flush()
            while True:
                result = json.loads(stream.readline())
                assert "error" not in result, result
                if "return" in result:
                    return

        def enter(text):
            for key in ["spc" if char == " " else char for char in text] + ["ret"]:
                request("human-monitor-command", **{"command-line": "sendkey "+key})
                time.sleep(.09)

        try:
            dad = peer.recv(GROUP, 135, bytes(16), 40)
            assert dad[8:] == GUEST
            if duplicate:
                conflict = bytes([136, 0, 0, 0, 32, 0, 0, 0]) + GUEST + bytes([2, 1]) + HOST_MAC
                peer.send(GUEST, NODES, conflict)
                wait("IPv6: duplicate link-local address on scope 1")
                time.sleep(1.2)
                assert "IPv6: link-local ready" not in log.read_text(errors="replace")
                print("PASS conflicting neighbor disables the tentative IPv6 address")
                return

            wait("IPv6: link-local ready on scope 1")
            ns = bytes([135])+bytes(7)+GUEST+bytes([1, 1])+HOST_MAC
            # The next valid reply must be an Echo Reply. Any NA here is a failure.
            peer.send(HOST, GROUP, ns, hop=254)
            peer.send(HOST, GROUP, ns, corrupt=True)
            peer.send(HOST, GROUP, ns[:25]+bytes(7))
            echo = bytes([128, 0, 0, 0, 1, 2, 3, 4])+b"hello"
            peer.send(HOST, GUEST, echo, hop=64)
            assert peer.recv(HOST, 129)[4:] == echo[4:]
            peer.send(HOST, GROUP, ns)
            assert peer.recv(HOST, 136)[4:] == bytes([96, 0, 0, 0])+GUEST+bytes([2, 1])+GUEST_MAC
            # Reuse every buffer and wrap the default 256-entry split ring.
            for base in range(0, 320, 8):
                burst = [echo+struct.pack("!H", i) for i in range(base, base+8)]
                for request_body in burst:
                    peer.send(HOST, GUEST, request_body)
                for request_body in burst:
                    assert peer.recv(HOST, 129)[4:] == request_body[4:]
            print("PASS DAD, NS/NA validation and 320 ICMPv6 echo requests in bursts")
            qmp.settimeout(4)
            qmp.connect(path)
            stream = qmp.makefile("rwb")
            stream.readline()
            request("qmp_capabilities")
            wait("kyroos login:")
            enter("root")
            wait("KyroOS Tmux")
            enter("net6check")
            wait("NET6CHECK: PASS address conversion and isolated UDP loopback")
            enter("net6check wire")
            query = peer.recv(ip("ff02::1:ff00:2"), 135)
            assert query[8:] == HOST + bytes([1, 1]) + GUEST_MAC
            na = bytes([136, 0, 0, 0, 96, 0, 0, 0])+HOST+bytes([2, 1])+HOST_MAC
            peer.send(HOST, GUEST, na[:-1]+b"\x03")
            # A mismatched MAC must not release the pending datagram.
            peer.send(HOST, GUEST, echo)
            assert peer.recv(HOST, 129)[4:] == echo[4:]
            peer.send(HOST, GUEST, na)
            udp = peer.recv(HOST, "udp")
            port, dest = struct.unpack_from("!HH", udp)
            assert port and dest == 4242 and udp[8:] == b"kyro6"
            hdr = struct.pack("!HHHH", dest, port, 13, 0)
            peer.send(HOST, GUEST, hdr+b"junk6", 17, corrupt=True)
            peer.send(ip("fe80::3"), GUEST, hdr+b"fake6", 17)
            peer.send(HOST, GUEST, hdr+b"pong6", 17)
            assert peer.recv(HOST, "udp")[8:] == b"ack6"
            wait("NET6CHECK: PASS link-local UDP through Ethernet")
            print("PASS IPv6 loopback, scoped UDP, peer and checksum checks, neighbor cache")
        except Exception:
            if log.exists():
                print(log.read_text(errors="replace")[-1800:])
            raise
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            peer.reader.close()
            link.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--iso", type=Path)
    parser.add_argument("--nic", choices=["e1000","virtio"], default="e1000")
    args = parser.parse_args()
    if not args.iso:
        args.iso = max(ROOT.glob("KyroOS-*.iso"), key=lambda p: p.stat().st_mtime)
    run(args, False)
    run(args, True)

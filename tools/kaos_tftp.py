# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026, The KaOS Authors
#
# The file server of tools/board-run (LLD-12.4 §4.3): TFTP (RFC 1350) with the options blksize, tsize
# and timeout (RFC 2347 to 2349). It gives out what is in its table and nothing else, on one
# address, from the one port that it listens at, as long as its owner lives.
import socket
import struct
import threading
import time
from dataclasses import dataclass

RRQ, WRQ, DATA, ACK, ERROR, OACK = 1, 2, 3, 4, 5, 6
NOT_FOUND, NOT_ALLOWED, ILLEGAL = 1, 2, 4
BLOCK, BLOCK_MAX = 512, 1468        # 1468: what fits an Ethernet frame
WAIT, TRIES = 1.0, 10


@dataclass
class Transfer:
    name: str
    data: bytes
    request: bytes
    packet: bytes                   # the last one sent, until it is acknowledged
    blksize: int
    wait: float
    began: float
    block: int = 0                  # the one that the packet has; counted on, not modulo 65536
    tries: int = 0
    due: float = 0.0

    @property
    def last(self):
        return len(self.data) // self.blksize + 1


class Server(threading.Thread):
    """`say(kind, name, detail)` hears: "ask" (who), "sent" (seconds), "failed" (who), "other"
    (another address asked)."""

    def __init__(self, listen, port, say, only=None, wait=WAIT):
        super().__init__(daemon=True)
        self.say, self.only, self.wait = say, only, wait
        self.files = {}
        self.lock = threading.Lock()
        self.ended = False
        self.transfers = {}
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((listen, port))
        self.port = self.sock.getsockname()[1]
        self.sock.settimeout(0.05)

    def put(self, name, data):
        with self.lock:
            self.files[name] = bytes(data)

    def drop(self, name):
        with self.lock:
            self.files.pop(name, None)

    def close(self):
        self.ended = True
        if self.is_alive():
            self.join()
        self.sock.close()

    def run(self):
        while not self.ended:
            try:
                packet, who = self.sock.recvfrom(2048)
            except TimeoutError:
                pass
            except OSError:         # an ICMP answer to an earlier packet
                pass
            else:
                if self.only and who[0] != self.only:
                    self.say("other", "", who[0])
                else:
                    self.packet(packet, who)
            self.again()

    def send(self, packet, who):
        try:
            self.sock.sendto(packet, who)
        except OSError:
            pass                    # as if it had been lost

    def error(self, code, text, who):
        self.send(struct.pack(">HH", ERROR, code) + text.encode() + b"\0", who)

    def packet(self, packet, who):
        if len(packet) < 4:
            return
        kind, number = struct.unpack_from(">HH", packet)
        if kind == RRQ:
            self.request(packet, who)
        elif kind == WRQ:
            self.error(NOT_ALLOWED, "this server only reads", who)
        elif kind == ACK:
            t = self.transfers.get(who)
            # An answer to an earlier packet is one that came twice: no answer, or all that follows
            # would be sent twice too.
            if t and number == t.block & 0xFFFF:
                self.next(t, who)
        elif kind == ERROR and self.transfers.get(who):
            self.say("failed", self.transfers.pop(who).name, who[0])

    def request(self, packet, who):
        t = self.transfers.get(who)
        if t and t.request == packet and t.block <= 1:      # it came twice, or the answer was lost
            self.send(t.packet, who)
            return
        words = packet[2:].split(b"\0")
        if len(words) < 3 or len(words) % 2 != 1 or words[1].lower() != b"octet":
            self.error(ILLEGAL, "octet mode only", who)
            return
        name = words[0].decode("utf-8", "replace")
        with self.lock:
            data = self.files.get(name)
        self.say("ask", name, who[0])
        if data is None:
            self.error(NOT_FOUND, "File not found", who)
            return
        size, wait, answer = BLOCK, self.wait, b""
        for option, value in zip(words[2::2], words[3::2]):
            option = option.lower()
            n = int(value) if value.isdigit() else -1
            if option == b"blksize" and n >= 8:
                size = min(n, BLOCK_MAX)
                answer += b"blksize\0%d\0" % size
            elif option == b"tsize" and n >= 0:
                answer += b"tsize\0%d\0" % len(data)
            elif option == b"timeout" and 1 <= n <= 255:
                wait = float(n)
                answer += b"timeout\0%d\0" % n
        t = Transfer(name, data, packet, b"", size, wait, time.monotonic())
        self.transfers[who] = t
        if answer:
            self.put_out(t, struct.pack(">H", OACK) + answer, who)
        else:
            self.next(t, who)

    def next(self, t, who):
        if t.block == t.last:
            del self.transfers[who]
            self.say("sent", t.name, time.monotonic() - t.began)
            return
        t.block += 1
        at = (t.block - 1) * t.blksize
        self.put_out(t, struct.pack(">HH", DATA, t.block & 0xFFFF) + t.data[at:at + t.blksize], who)

    def put_out(self, t, packet, who):
        t.packet, t.tries, t.due = packet, 1, time.monotonic() + t.wait
        self.send(packet, who)

    def again(self):
        now = time.monotonic()
        for who, t in list(self.transfers.items()):
            if now < t.due:
                continue
            if t.tries == TRIES:
                del self.transfers[who]
                # The other side may well have it all, and only its last word was lost.
                self.say("sent" if t.block == t.last else "failed", t.name,
                         now - t.began if t.block == t.last else who[0])
                continue
            t.tries, t.due = t.tries + 1, now + t.wait
            self.send(t.packet, who)


class Folder:
    """In the server's place, for a board in QEMU, whose network has a TFTP server of its own: the
    files are put into the directory that it gives out (LLD-12.4 §8, `boardrun.virt`)."""

    def __init__(self, path):
        self.path, self.port = path, 0

    def start(self):
        self.path.mkdir(parents=True, exist_ok=True)

    def put(self, name, data):
        to = self.path / name
        to.parent.mkdir(parents=True, exist_ok=True)
        new = to.with_name(to.name + ".new")
        new.write_bytes(data)
        new.replace(to)

    def drop(self, name):
        (self.path / name).unlink(missing_ok=True)

    def close(self):
        pass

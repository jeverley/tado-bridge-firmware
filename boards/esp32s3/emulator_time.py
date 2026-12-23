"""A time server for test_emulator.sh. Before each right answer it sends two
wrong ones, which the bridge must pass over: one for another request, and one
from a server that has no time itself."""
import socket
import struct
import sys

NOW = 1800000000
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(("127.0.0.1", int(sys.argv[1])))


def answer(flags, originate, unix):
    return struct.pack("!BBbb11I", flags, 2, 0, 0, 0, 0, 0, 0, 0,
                       *struct.unpack("!II", originate), 0, 0, unix + 2208988800, 0)


while True:
    b, who = s.recvfrom(256)
    nonce = b[40:48]
    s.sendto(answer(0x24, bytes(8), NOW + 86400), who)
    s.sendto(answer(0xE4, nonce, NOW + 86400), who)
    s.sendto(answer(0x24, nonce, NOW), who)

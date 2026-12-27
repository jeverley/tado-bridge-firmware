#!/usr/bin/env python3
"""Firmware update for the bridge over the server session (#24).

Sends an application image (build/tado-bridge.bin) to a bridge as CoAP
Block1 blocks of 1024 bytes, POST b/fw, through tanoclo's command API,
POST /api/send-raw (tanoclo/ws-server/lib/command-api.js:517-537), which
puts a raw WebSocket bridge frame on the bridge's connection. The firmware
side: src/fwupd.h, src/server/session.c; the format: docs/design.md
"Implementation: self-update, application side (#24)".

  block 0       the 64-byte slot header (src/fwimg.h: magic TFW1, version,
                length, size, fw_version, load address, SHA-256, CRC-32),
                then zeros to 1024 bytes
  block n >= 1  the image at (n - 1) x 1024; the last one shorter

The bridge answers each block once it is in flash: 2.31 Continue, and 2.04
Changed for the last one (verified, previous image saved, boot state
PENDING); then it restarts and the bootloader installs the image. GET b/fw
answers a status line (running image id, boot state, transfer).

Seeing the answers needs tanoclo to hand the bridge's ACK back to the HTTP
caller. Unchanged tanoclo does not: send-raw registers no Message ID, and
the bridge's ACK ends in handleAckReceived() with nobody waiting
(lib/coap-transport.js:241-300). The additive change asked for in #38 (an
optional "waitAck" on send-raw, docs/design.md "Uploader and tanoclo")
makes the answer the HTTP response. Without it, --blind sends at a fixed
pace and can only tell a restart from GET /api/clients; a lost or early
block makes the bridge refuse the rest, and nothing is marked unless the
whole image arrived and matched its SHA-256.

The command API answers only from localhost (api/server.js:320-345); from
the bench host use --docker CONTAINER, which runs every request inside the
tanoclo container (docker exec ... node), or run this tool there.

Commands:
  info IMAGE                     check the image, print its id and header
  body IMAGE OUT                 write the transfer body (all blocks) to OUT
  frames IMAGE OUT --ipv6 ADDR   write every WebSocket frame, each with a
                                 2-byte big-endian length, to OUT (tests)
  status [--bridge SERIAL]       GET b/fw
  upload IMAGE [--bridge SERIAL] [--blind] [--watch]

A bridge with no server (SERVER_MODE=none) takes updates over the home
network instead, signed with the owner's key (src/update_direct/coord_update.h,
docs/coordinator.md "Updating the bridge"):
  keygen [--key FILE]            make the key once; prints the UPDATE_KEY
                                 to build the bridge's image with
  check-key UPDATE_KEY           whether it is a public key at all (the build
                                 runs this); not whether it is yours
  direct IMAGE HOST [--key FILE] send an image and stay until the bridge has
                                 kept it, or has gone back to the old one;
                                 --watch-only: the staying alone
  direct-status HOST             what it runs, and the update's state
"""
import argparse
import hashlib
import hmac
import ipaddress
import json
import os
import secrets
import socket
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request
import zlib

# src/fwimg.h
APP_BASE = 0x08010000
APP_MAX = 448 * 1024
RAM_BASE, RAM_SIZE = 0x20000000, 128 * 1024
DESC_OFFSET, DESC_MAGIC, DESC_VERSION, DESC_LEN = 0x200, 0x31445442, 1, 32
HEAD_LEN = DESC_OFFSET + DESC_LEN
HDR_MAGIC, HDR_VERSION, HDR_LEN = 0x31574654, 1, 64
ID_LEN = 16
# src/fwupd.h
BLOCK, SZX = 1024, 6
# CoAP (RFC 7252, RFC 7959)
CON, ACK = 0, 2
POST, GET = 0x02, 0x01
OPT_URI_PATH, OPT_BLOCK1 = 11, 27
# Message IDs below tanoclo's own range (0x7000-0xFFFF, lib/coap-transport.js
# getNextMid), so an ACK of ours never cancels one of its retries.
MID_LO, MID_HI = 0x0100, 0x6FFF


class Fail(Exception):
    pass


# --- Image -------------------------------------------------------------------
def check_image(img):
    """fwimg_app_check() of src/fwimg.c, on the whole file."""
    n = len(img)
    if n <= HEAD_LEN or n > APP_MAX or n % 4:
        raise Fail(f"image size {n}: must be {HEAD_LEN + 4}..{APP_MAX} and a multiple of 4")
    magic, version, dlen, end, fw = struct.unpack_from("<IHHII", img, DESC_OFFSET)
    if magic != DESC_MAGIC or version != DESC_VERSION or dlen != DESC_LEN:
        raise Fail("no BTD1 descriptor at 0x200: not an application image for 0x08010000")
    if end != APP_BASE + n:
        raise Fail(f"descriptor image_end {end:#x} does not match the file ({APP_BASE + n:#x})")
    sp, pc = struct.unpack_from("<II", img, 0)
    if not (RAM_BASE < sp <= RAM_BASE + RAM_SIZE) or sp % 4:
        raise Fail(f"initial stack pointer {sp:#x} not in RAM")
    if not pc & 1 or (pc & ~1) < APP_BASE + HEAD_LEN or (pc & ~1) >= end:
        raise Fail(f"reset vector {pc:#x} not in the image")
    return fw


def header(img, fw_version):
    """fwimg_hdr_build() of src/fwimg.c."""
    sha = hashlib.sha256(img).digest()
    raw = struct.pack("<IHHIII", HDR_MAGIC, HDR_VERSION, HDR_LEN, len(img), fw_version, APP_BASE)
    raw += sha + bytes(8)
    return raw + struct.pack("<I", zlib.crc32(raw) & 0xFFFFFFFF), sha


def blocks(img):
    fw = check_image(img)
    hdr, sha = header(img, fw)
    out = [hdr + bytes(BLOCK - len(hdr))]
    out += [img[i:i + BLOCK] for i in range(0, len(img), BLOCK)]
    return out, sha


# --- CoAP and the bridge frame -----------------------------------------------
def opt_nibble(v):
    if v < 13:
        return v, b""
    if v < 269:
        return 13, bytes([v - 13])
    return 14, struct.pack(">H", v - 269)


def coap(mtype, code, mid, token, options, payload=b""):
    out = bytes([0x40 | mtype << 4 | len(token), code]) + struct.pack(">H", mid) + token
    last = 0
    for num, val in options:  # in ascending order
        d, de = opt_nibble(num - last)
        ln, le = opt_nibble(len(val))
        out += bytes([d << 4 | ln]) + de + le + val
        last = num
    if payload:
        out += b"\xff" + payload
    return out


def block1_value(num, more, szx=SZX):
    v = num << 4 | (8 if more else 0) | szx
    n = 0 if v == 0 else 1 if v < 0x100 else 2 if v < 0x10000 else 3
    return v.to_bytes(n, "big") if n else b""


def frame(ipv6, coap_bytes):
    """The 28-byte bridge frame (tanoclo/ws-server/lib/ws-bridge.js:9-15),
    server to bridge, addressed to the bridge itself."""
    return (struct.pack(">HB", 0x0002, 16) + ipv6 + struct.pack(">HBHHH", 0, 0, 5683, 0, len(coap_bytes))
            + coap_bytes)


def parse_ack(code_str, payload_hex):
    return code_str, bytes.fromhex(payload_hex) if payload_hex else b""


# --- tanoclo command API ------------------------------------------------------
NODE_RELAY = r"""
const http = require('http'); const rl = require('readline').createInterface({input: process.stdin});
rl.on('line', (line) => {
  const r = JSON.parse(line);
  const req = http.request({host: '127.0.0.1', port: r.port, path: r.path, method: r.method,
    headers: {'Content-Type': 'application/json'}}, (res) => {
      let b = ''; res.on('data', (c) => b += c);
      res.on('end', () => process.stdout.write(JSON.stringify({status: res.statusCode, body: b}) + '\n'));
  });
  req.on('error', (e) => process.stdout.write(JSON.stringify({status: 0, body: String(e)}) + '\n'));
  if (r.body) req.write(r.body); req.end();
});
"""


class Api:
    def __init__(self, args):
        self.url = args.api.rstrip("/")
        self.proc = None
        if args.docker:
            port = int(self.url.rsplit(":", 1)[1]) if self.url.count(":") >= 2 else 3111
            self.port = port
            self.proc = subprocess.Popen(["docker", "exec", "-i", args.docker, "node", "-e", NODE_RELAY],
                                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def call(self, method, path, body=None, timeout=60):
        data = json.dumps(body) if body is not None else None
        if self.proc:
            self.proc.stdin.write(json.dumps({"method": method, "path": path, "port": self.port,
                                              "body": data}) + "\n")
            self.proc.stdin.flush()
            line = self.proc.stdout.readline()
            if not line:
                raise Fail("the relay in the container stopped (docker exec)")
            r = json.loads(line)
            status, text = r["status"], r["body"]
        else:
            req = urllib.request.Request(self.url + path, method=method,
                                         data=data.encode() if data else None,
                                         headers={"Content-Type": "application/json"})
            try:
                with urllib.request.urlopen(req, timeout=timeout) as res:
                    status, text = res.status, res.read().decode()
            except urllib.error.HTTPError as e:
                status, text = e.code, e.read().decode()
            except (urllib.error.URLError, OSError) as e:
                raise Fail(f"{self.url}{path}: {e}") from e
        try:
            j = json.loads(text)
        except ValueError:
            j = {"raw": text}
        if status == 403:
            raise Fail("tanoclo's command API answers localhost only: use --docker CONTAINER")
        return status, j

    def bridge(self, serial):
        status, j = self.call("GET", "/api/clients")
        if status != 200:
            raise Fail(f"GET /api/clients: {status} {j}")
        cl = [c for c in j.get("clients", []) if (c.get("deviceId") == serial if serial
                                                  else str(c.get("deviceId", "")).startswith("IB"))]
        if len(cl) != 1:
            raise Fail(f"{len(cl)} matching bridges connected; name one with --bridge"
                       if not serial else f"bridge {serial} not connected")
        c = cl[0]
        return c["deviceId"], ipaddress.IPv6Address(c["ipv6"]).packed, c.get("connectedAt")


class Link:
    """One request at a time to the bridge, through send-raw."""

    def __init__(self, api, serial, blind):
        self.api = api
        self.serial, self.ipv6, self.connected_at = api.bridge(serial)
        self.blind = blind
        self.mid = MID_LO + secrets.randbelow(MID_HI - MID_LO)

    def next_mid(self):
        self.mid = MID_LO if self.mid >= MID_HI else self.mid + 1
        return self.mid

    def request(self, code, options, payload=b"", timeout_s=35, tries=5):
        """Send a CON request; with acks, return (code, payload) of the
        bridge's answer, resending the same message on a timeout."""
        mid, token = self.next_mid(), secrets.token_bytes(4)
        ws = frame(self.ipv6, coap(CON, code, mid, token, options, payload)).hex()
        body = {"deviceId": self.serial, "wsHex": ws}
        if not self.blind:
            body.update({"waitAck": True, "timeoutMs": int(timeout_s * 1000)})
        for attempt in range(tries):
            status, j = self.api.call("POST", "/api/send-raw", body, timeout=timeout_s + 10)
            if self.blind:
                if status != 200:
                    raise Fail(f"send-raw: {status} {j}")
                return None, b""
            if status == 200 and "ack" not in j:
                raise Fail("tanoclo did not wait for the bridge's answer: its send-raw has no "
                           "'waitAck' yet (#38). Use --blind, or add the handler (docs/design.md)")
            if status == 200:
                a = j["ack"]
                return parse_ack(a.get("code"), a.get("payloadHex"))
            if status in (504, 500) and "Timeout" in str(j):
                print(f"  mid {mid:#06x}: no answer in {timeout_s} s, sending again ({attempt + 1})")
                continue
            raise Fail(f"send-raw: {status} {j}")
        raise Fail(f"no answer after {tries} tries")


def fw_options(num=None, more=None):
    o = [(OPT_URI_PATH, b"b"), (OPT_URI_PATH, b"fw")]
    if num is not None:
        o.append((OPT_BLOCK1, block1_value(num, more)))
    return o


def status(link):
    code, p = link.request(GET, fw_options(), timeout_s=10)
    if code not in ("2.05", "2.5"):
        raise Fail(f"GET b/fw: {code} {p!r}")
    return p.decode(errors="replace")


# --- ECDSA on P-256 with SHA-256, so that the tool needs Python alone ------------
# FIPS 186-4 D.1.2.3, with the deterministic k of RFC 6979 3.2.
P = 2**256 - 2**224 + 2**192 + 2**96 - 1
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
G = (0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296,
     0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5)


def _add(a, b):
    """Two points of the curve; None is the point at infinity."""
    if a is None or b is None:
        return a or b
    (x1, y1), (x2, y2) = a, b
    if x1 == x2 and (y1 + y2) % P == 0:
        return None
    if a == b:
        m = 3 * (x1 * x1 - 1) * pow(2 * y1, -1, P)  # the curve's a is -3
    else:
        m = (y2 - y1) * pow(x2 - x1, -1, P)
    x = (m * m - x1 - x2) % P
    return x, (m * (x1 - x) - y1) % P


def _mul(s):
    """s times the base point."""
    q, b = None, G
    while s:
        if s & 1:
            q = _add(q, b)
        b = _add(b, b)
        s >>= 1
    return q


def on_curve(pub):
    """Whether 64 bytes are a public key: a point (x, y) on the curve, as G is."""
    x, y = int.from_bytes(pub[:32], "big"), int.from_bytes(pub[32:], "big")

    def b(x, y):
        return (y * y - x * x * x + 3 * x) % P
    return len(pub) == 64 and x < P and y < P and b(x, y) == b(*G)


def _ks(d, h):
    """The candidates for k, RFC 6979 3.2, from the key and the hash."""
    def mac(k, *parts):
        return hmac.new(k, b"".join(parts), hashlib.sha256).digest()
    x = d.to_bytes(32, "big") + (int.from_bytes(h, "big") % N).to_bytes(32, "big")
    v = b"\1" * 32
    k = mac(bytes(32), v, b"\0", x)
    v = mac(k, v)
    k = mac(k, v, b"\1", x)
    v = mac(k, v)
    while True:
        v = mac(k, v)
        yield int.from_bytes(v, "big")
        k = mac(k, v, b"\0")
        v = mac(k, v)


def ecdsa(key, msg=None):
    """The public key (x, y) of a 32-byte private key, or with msg its signature (r, s)."""
    d = int.from_bytes(key, "big")
    if msg is None:
        pair = _mul(d)
    else:
        h = hashlib.sha256(msg).digest()
        for k in _ks(d, h):
            if 0 < k < N:
                r = _mul(k)[0] % N
                s = pow(k, -1, N) * (int.from_bytes(h, "big") + r * d) % N
                if r and s:
                    break
        pair = r, s
    return b"".join(v.to_bytes(32, "big") for v in pair)


# --- The bridge itself, with no server (src/update_direct/coord_update.h) -----------
DIRECT_PORT = 47110
DIRECT_MAGIC = b"TBU1"
OK, DONE, REFUSED = 0, 1, 2
DEFAULT_KEY = os.path.join(os.path.expanduser("~"), ".config", "tado-bridge", "update-key")


def read_key(path):
    try:
        with open(path) as f:
            key = bytes.fromhex(f.read().strip())
    except (OSError, ValueError) as e:
        raise Fail(f"key file {path}: {e} (make one with keygen)") from e
    if len(key) != 32 or not 0 < int.from_bytes(key, "big") < N:
        raise Fail(f"key file {path}: not a key of keygen's")
    return key


class Refused(Fail):
    pass


class Direct:
    """One connection: a signed request and its answers."""

    def __init__(self, host, port, key, cmd, hdr):
        self.s = socket.create_connection((host, port), timeout=10)
        try:
            hello = self.take(len(DIRECT_MAGIC) + 32)
            if hello[:4] != DIRECT_MAGIC:
                raise Fail(f"{host}:{port} is not a bridge that takes updates")
            c = cmd + bytes(3)
            self.s.sendall(c + hdr + ecdsa(key, DIRECT_MAGIC + c + hello[4:] + hdr))
        except BaseException:
            self.s.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.s.close()

    def take(self, n):
        b = b""
        while len(b) < n:
            k = self.s.recv(n - len(b))
            if not k:
                raise ConnectionError("the bridge closed the connection")
            b += k
        return b

    def answer(self, timeout):
        self.s.settimeout(timeout)
        code, n = self.take(2)
        text = self.take(n).decode(errors="replace")
        if code not in (OK, DONE):
            raise Refused(f"the bridge refused: {text}")
        return code, text


def sign_in(a, key, hdr=bytes(HDR_LEN)):
    with Direct(a.host, a.port, key, b"S", hdr) as d:
        return d.answer(10)[1]


def cmd_keygen(a):
    if os.path.exists(a.key):
        print(f"{a.key} exists and is kept; its public key:")
    else:
        os.makedirs(os.path.dirname(os.path.abspath(a.key)), exist_ok=True)
        fd = os.open(a.key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "w") as f:
            f.write((secrets.randbelow(N - 1) + 1).to_bytes(32, "big").hex() + "\n")
        print(f"private key written to {a.key}: keep a copy somewhere safe, and out of git")
    print(f"UPDATE_KEY={ecdsa(read_key(a.key)).hex()}")


def cmd_check_key(a):
    try:
        ok = on_curve(bytes.fromhex(a.pub))
    except ValueError:
        ok = False
    if not ok:
        raise Fail("not a public key: copy the UPDATE_KEY that keygen prints again")
    # The curve's own point is a valid key whose private half is the number 1.
    if int(a.pub[:64], 16) == G[0]:
        raise Fail("a well known test key: anyone could sign an update for it. Use keygen's")


def cmd_direct_status(a):
    print(sign_in(a, read_key(a.key)))


def cmd_direct(a):
    img = open(a.image, "rb").read()
    bl, sha = blocks(img)
    key = read_key(a.key)
    hdr, new_id = bl[0][:HDR_LEN], sha[:ID_LEN].hex()
    ours = ecdsa(key).hex().encode() in img
    if not ours and not a.other_key:
        raise Fail("the image was not built with this key (make UPDATE_KEY=...). One with no server "
                   "would be taken back out, and one for a server cannot be updated this way "
                   "again. --other-key sends it all the same")
    print(f"image {len(img)} bytes, id {new_id}, {len(bl) - 1} blocks")
    if a.watch_only:
        watch_direct(a, key, hdr, new_id)
        return
    print(f"before: {sign_in(a, key)}")
    t0 = time.time()
    with Direct(a.host, a.port, key, b"U", hdr) as d:
        # The first answer may follow a save of the running image, the last
        # one a check of both slots: as cmd_upload().
        print(f"  {d.answer(180)[1]} ({time.time() - t0:.1f} s)")
        for n, b in enumerate(bl[1:], 1):
            d.s.sendall(b)
            code, text = d.answer(180 if n == len(bl) - 1 else 35)
            if n % 32 == 0 or code == DONE:
                print(f"  block {n}/{len(bl) - 1} ({time.time() - t0:.1f} s) {text}")
    if code != DONE:
        raise Fail("the bridge did not finish the update")
    if not ours:
        print("sent. The image has another key or none, so what follows cannot be seen from here")
        return
    print("sent; the bridge restarts. Leave this running until it says the image is kept")
    watch_direct(a, key, hdr, new_id)


def watch_direct(a, key, hdr, new_id):
    # On trial: the bridge keeps it a minute after the sign-in below, or goes
    # back after 3 starts of 10 minutes each (src/fwupd.h).
    t1, last = time.time(), ""
    while time.time() - t1 < a.watch_s:
        time.sleep(a.poll_s)
        try:
            st = sign_in(a, key, hdr)
        except (OSError, Refused) as e:
            st = f"no sign-in yet ({e})"
        runs_new = st.startswith(f"run {new_id} ")
        if runs_new and " boot confirmed " in st:
            print(f"kept: the new image runs and can be updated again ({time.time() - t1:.0f} s)")
            return
        if any(f" boot {s} " in st for s in ("rolled_back", "rejected", "no_rollback")):
            raise Fail(f"the new image was not kept: {st}")
        if st != last:
            print(f"  {time.time() - t1:5.0f} s: {st}")
            last = st
    raise Fail("the new image was neither kept nor taken back within the time given")


# --- Commands -------------------------------------------------------------------
def cmd_info(a):
    img = open(a.image, "rb").read()
    bl, sha = blocks(img)
    print(f"image {a.image}: {len(img)} bytes, {len(bl) - 1} image blocks + header block")
    print(f"id {sha[:ID_LEN].hex()} (SHA-256 {sha.hex()})")
    print(f"header {bl[0][:HDR_LEN].hex()}")


def cmd_body(a):
    bl, _ = blocks(open(a.image, "rb").read())
    open(a.out, "wb").write(b"".join(bl))


def cmd_frames(a):
    bl, _ = blocks(open(a.image, "rb").read())
    ipv6 = ipaddress.IPv6Address(a.ipv6).packed
    out = b""
    for n, b in enumerate(bl):
        f = frame(ipv6, coap(CON, POST, MID_LO + n, bytes([n & 0xFF, 1, 2, 3]),
                             fw_options(n, n < len(bl) - 1), b))
        out += struct.pack(">H", len(f)) + f
    open(a.out, "wb").write(out)


def cmd_status(a):
    link = Link(Api(a), a.bridge, False)
    print(status(link))


def wait_restart(api, link, timeout_s):
    t0 = time.time()
    seen_gone = False
    while time.time() - t0 < timeout_s:
        time.sleep(3)
        try:
            serial, ipv6, at = api.bridge(link.serial)
        except Fail:
            seen_gone = True
            continue
        if seen_gone or at != link.connected_at:
            link.ipv6, link.connected_at = ipv6, at
            return True
    return False


def cmd_upload(a):
    img = open(a.image, "rb").read()
    bl, sha = blocks(img)
    api = Api(a)
    link = Link(api, a.bridge, a.blind)
    new_id = sha[:ID_LEN].hex()
    print(f"bridge {link.serial}; image {len(img)} bytes, id {new_id}, {len(bl)} blocks")
    if not a.blind:
        print(f"status before: {status(link)}")
    t0 = time.time()
    for n, b in enumerate(bl):
        last = n == len(bl) - 1
        # Block 0 may first save the running image (448 KB at most: about
        # 100 s at the datasheet maxima); the last one hashes both slots.
        timeout = 180 if n == 0 or last else 35
        while True:
            code, p = link.request(POST, fw_options(n, not last), b, timeout_s=timeout)
            if code != "5.03":
                break
            time.sleep(1)  # the bridge is still writing the block before
        if a.blind:
            time.sleep(a.pace0 if n == 0 else a.pace)
            if n % 32 == 0 or last:
                print(f"  block {n}/{len(bl) - 1} sent (blind)")
            continue
        want = "2.04" if last else "2.31"
        if code != want:
            raise Fail(f"block {n}: {code} {p.decode(errors='replace')}")
        if n == 0 or n % 32 == 0 or last:
            print(f"  block {n}/{len(bl) - 1}: {code} ({time.time() - t0:.1f} s)"
                  + (f" {p.decode(errors='replace')}" if p else ""))
    print(f"sent in {time.time() - t0:.1f} s; waiting for the restart")
    if not wait_restart(api, link, 180):
        raise Fail("the bridge did not reconnect within 180 s")
    print(f"bridge reconnected ({link.connected_at})")
    if a.blind:
        print("blind mode: no status available; check the RTT log ('update:' lines)")
        return
    st = status(link)
    print(f"status after: {st}")
    if not a.watch:
        return
    # Under test: confirmed after 60 s healthy (FWUPD_CONFIRM_MS), or rolled
    # back after 3 restarts without a confirmation (10 min each at most).
    t1 = time.time()
    while time.time() - t1 < a.watch_s:
        time.sleep(10)
        try:
            link.serial, link.ipv6, link.connected_at = api.bridge(link.serial)
            st = status(link)
        except Fail as e:
            print(f"  {time.time() - t1:5.0f} s: {e}")
            continue
        print(f"  {time.time() - t1:5.0f} s: {st}")
        if " boot confirmed " in st and st.startswith(f"run {new_id}"):
            print("confirmed: the new image runs")
            return
        if " boot rolled_back " in st or " boot rejected " in st or " boot no_rollback " in st:
            raise Fail(f"not installed: {st}")
    raise Fail("no confirmation within the watch time")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--api", default="http://127.0.0.1:3111", help="tanoclo's command API")
    ap.add_argument("--docker", metavar="CONTAINER",
                    help="run the API requests inside this container (tanoclo-ws on the bench)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("info")
    p.add_argument("image")
    p = sub.add_parser("body")
    p.add_argument("image")
    p.add_argument("out")
    p = sub.add_parser("frames")
    p.add_argument("image")
    p.add_argument("out")
    p.add_argument("--ipv6", required=True)
    p = sub.add_parser("status")
    p.add_argument("--bridge")
    p = sub.add_parser("upload")
    p.add_argument("image")
    p.add_argument("--bridge")
    p.add_argument("--blind", action="store_true",
                   help="tanoclo without waitAck (#38): fixed pace, no answers seen")
    p.add_argument("--pace", type=float, default=1.5, help="blind: seconds per block")
    p.add_argument("--pace0", type=float, default=120.0, help="blind: seconds after block 0")
    p.add_argument("--watch", action="store_true", help="follow the test until CONFIRMED")
    p.add_argument("--watch-s", type=float, default=2400.0)
    for name in ("keygen", "direct", "direct-status"):
        p = sub.add_parser(name)
        p.add_argument("--key", default=DEFAULT_KEY, help=f"the private key file ({DEFAULT_KEY})")
        if name == "direct":
            p.add_argument("image")
            p.add_argument("--other-key", action="store_true",
                           help="send an image that was not built with this key")
            p.add_argument("--watch-only", action="store_true",
                           help="send nothing: sign in to this image until it is kept, after an "
                                "interrupted 'direct' or an update through tanoclo")
            p.add_argument("--watch-s", type=float, default=2700.0)
            p.add_argument("--poll-s", type=float, default=5.0)
        if name != "keygen":
            p.add_argument("host", help="the bridge's address on the home network")
            p.add_argument("--port", type=int, default=DIRECT_PORT)
    p = sub.add_parser("check-key")
    p.add_argument("pub", help="the UPDATE_KEY")
    a = ap.parse_args()
    try:
        {"info": cmd_info, "body": cmd_body, "frames": cmd_frames, "status": cmd_status,
         "upload": cmd_upload, "keygen": cmd_keygen, "check-key": cmd_check_key, "direct": cmd_direct,
         "direct-status": cmd_direct_status}[a.cmd](a)
    except (Fail, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()

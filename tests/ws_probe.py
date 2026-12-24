#!/usr/bin/env python3
"""Minimal wstunnel UDP client, the same bytes the ESP32 sends. Exit 0 only if every UDP echo comes back intact."""
import argparse, base64, json, os, socket, ssl, sys, time
from urllib.parse import urlparse


def b64(b):
    return base64.urlsafe_b64encode(b).rstrip(b"=").decode()


def token(proto, host, port):
    p = {"Udp": {"timeout": None}} if proto == "udp" else {"Tcp": {"proxy_protocol": False}} if proto == "tcp" \
        else {"ReverseUdp": {"timeout": None}}
    body = {"id": "00000000-0000-4000-8000-000000000001", "p": p, "r": host, "rp": port}
    return ".".join([b64(b'{"typ":"JWT","alg":"HS256"}'), b64(json.dumps(body, separators=(",", ":")).encode()), b64(b"x")])


class WS:
    def __init__(self, url, proto, host, port, headers):
        u = urlparse(url)
        self.s = socket.create_connection((u.hostname, u.port or (443 if u.scheme == "wss" else 80)), 10)
        if u.scheme == "wss":
            self.s = ssl.create_default_context().wrap_socket(self.s, server_hostname=u.hostname)
        self.s.settimeout(10)
        lines = [f"GET {u.path} HTTP/1.1", f"Host: {u.netloc}", "Connection: Upgrade", "Upgrade: websocket",
                 "Sec-WebSocket-Version: 13", "Sec-WebSocket-Key: " + base64.b64encode(os.urandom(16)).decode(),
                 "Sec-WebSocket-Protocol: v1, authorization.bearer." + token(proto, host, port), *headers]
        self.s.sendall(("\r\n".join(lines) + "\r\n\r\n").encode())
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            d = self.s.recv(4096)
            if not d:
                raise SystemExit("closed during upgrade")
            self.buf += d
        head, self.buf = self.buf.split(b"\r\n\r\n", 1)
        self.status = int(head.split()[1])

    def send(self, data, op=2):
        n = len(data)
        h = bytes([0x80 | op, 0x80 | n]) if n < 126 else bytes([0x80 | op, 0x80 | 126]) + n.to_bytes(2, "big")
        m = os.urandom(4)
        self.s.sendall(h + m + bytes(c ^ m[i & 3] for i, c in enumerate(data)))

    def _read(self, n):
        while len(self.buf) < n:
            d = self.s.recv(4096)
            if not d:
                raise EOFError("connection closed")
            self.buf += d
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def recv(self):
        while True:
            h = self._read(2)
            n = h[1] & 127
            if n == 126:
                n = int.from_bytes(self._read(2), "big")
            data, op = self._read(n), h[0] & 15
            if op == 8:
                raise EOFError(f"server sent close {data!r}")
            if op == 2:
                return data
            print(f"control frame op={op} len={n}")


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--url", required=True)
    a.add_argument("--target", required=True)
    a.add_argument("--proto", choices=["udp", "tcp", "reverse"], default="udp")
    a.add_argument("--idle", type=int, default=0)
    a.add_argument("--header", action="append", default=[])
    a.add_argument("--upgrade-only", action="store_true", help="print the HTTP status and stop")
    o = a.parse_args()
    host, port = o.target.rsplit(":", 1)
    ws = WS(o.url, o.proto, host, int(port), o.header)
    print("status", ws.status)
    if o.upgrade_only or ws.status != 101:
        return 0 if ws.status == 101 else 1
    for n in (1, 148, 1452):
        d = os.urandom(n)
        ws.send(d)
        assert ws.recv() == d, f"{n} bytes came back changed"
    if o.idle:
        time.sleep(o.idle)
        ws.send(b"after idle")
        assert ws.recv() == b"after idle"
    print("echo ok")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, EOFError, AssertionError) as e:
        print("FAIL", type(e).__name__, e)
        sys.exit(1)

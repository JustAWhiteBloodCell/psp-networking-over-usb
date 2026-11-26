#!/usr/bin/env python3
"""pnou-peer: test servers for psp-nou (component R, DOC-60 section 4).

Services (port = base + offset, base default 7000):
  +0  tcp-echo     returns each received byte
  +1  tcp-source   reads a u32 N (little-endian), sends N bytes, then closes
  +2  tcp-sink     counts bytes until the client shuts down write, then sends the count (u64) and closes
  +3  tcp-rst      accepts, then closes with RST
  +4  tcp-slow     reads a u32 D (ms), waits D ms, then echoes
  +10 udp-echo     returns each datagram to its sender

Not built yet: tcp-connect-back, udp-bcast, http, dns, control (DOC-60 section 4).
"""
import argparse
import socket
import struct
import sys
import threading
import time


def log(msg):
    sys.stderr.write("%.6f peer %s\n" % (time.time(), msg))
    sys.stderr.flush()


def serve_tcp(addr, port, handler, name):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((addr, port))
    srv.listen(16)
    log("%s on %s:%d" % (name, addr, port))

    def loop():
        while True:
            conn, peer = srv.accept()
            log("%s: connection from %s:%d" % (name, peer[0], peer[1]))  # TEST-10
            threading.Thread(target=run, args=(conn, peer), daemon=True).start()

    def run(conn, peer):
        try:
            handler(conn)
        except OSError as e:
            log("%s: %s:%d %s" % (name, peer[0], peer[1], e))
        finally:
            try:
                conn.close()
            except OSError:
                pass
            log("%s: closed %s:%d" % (name, peer[0], peer[1]))

    threading.Thread(target=loop, daemon=True).start()


def recv_exact(conn, n):
    data = b""
    while len(data) < n:
        chunk = conn.recv(n - len(data))
        if not chunk:
            raise OSError("peer closed early")
        data += chunk
    return data


def h_echo(conn):
    while True:
        data = conn.recv(65536)
        if not data:
            return
        conn.sendall(data)


def h_source(conn):
    (n,) = struct.unpack("<I", recv_exact(conn, 4))
    block = bytes(i & 0xFF for i in range(65536))
    sent = 0
    while sent < n:
        chunk = block[: min(len(block), n - sent)]
        conn.sendall(chunk)
        sent += len(chunk)


def h_sink(conn):
    total = 0
    while True:
        data = conn.recv(65536)
        if not data:
            break
        total += len(data)
    conn.sendall(struct.pack("<Q", total))


def h_rst(conn):
    conn.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))


def h_slow(conn):
    (ms,) = struct.unpack("<I", recv_exact(conn, 4))
    time.sleep(ms / 1000.0)
    h_echo(conn)


def serve_udp_echo(addr, port):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind((addr, port))
    log("udp-echo on %s:%d" % (addr, port))

    def loop():
        while True:
            data, peer = s.recvfrom(65536)
            log("udp-echo: %d bytes from %s:%d" % (len(data), peer[0], peer[1]))  # TEST-10
            s.sendto(data, peer)

    threading.Thread(target=loop, daemon=True).start()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bind", default="127.0.0.1", help="address to listen on (the host LAN address for L3 tests)")
    ap.add_argument("--base", type=int, default=7000, help="base port")
    args = ap.parse_args()
    b = args.base
    serve_tcp(args.bind, b + 0, h_echo, "tcp-echo")
    serve_tcp(args.bind, b + 1, h_source, "tcp-source")
    serve_tcp(args.bind, b + 2, h_sink, "tcp-sink")
    serve_tcp(args.bind, b + 3, h_rst, "tcp-rst")
    serve_tcp(args.bind, b + 4, h_slow, "tcp-slow")
    serve_udp_echo(args.bind, b + 10)
    print("ready", flush=True)
    try:
        while True:
            time.sleep(3600)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()

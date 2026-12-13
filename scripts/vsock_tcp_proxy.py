#!/usr/bin/env python3
"""TCP -> guest vsock proxy for the vhost-user-vsock workaround on WSL2.

vhost_device_vsock exposes guest vsock ports through a unix socket: a host client
connects to the socket, sends "CONNECT <port>\\n", reads "OK <n>\\n", then the
stream is the guest connection. This script listens on a local TCP port and
bridges each connection to a guest vsock port that way.

Usage: vsock_tcp_proxy.py [--listen 6620] [--uds /tmp/cf_vhu_vsock_3/vm.vsock] [--port 5555]
Then: adb connect 127.0.0.1:6620
"""
import argparse, socket, threading, sys

def pump(a, b):
    try:
        while True:
            d = a.recv(65536)
            if not d:
                break
            b.sendall(d)
    except OSError:
        pass
    finally:
        for s in (a, b):
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass

def handle(c, uds, port):
    try:
        g = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        g.connect(uds)
        g.sendall(f"CONNECT {port}\n".encode())
        line = b""
        while not line.endswith(b"\n"):
            ch = g.recv(1)
            if not ch:
                raise OSError("guest closed during handshake")
            line += ch
        if not line.startswith(b"OK"):
            raise OSError(f"handshake failed: {line!r}")
    except OSError as e:
        print(f"connect failed: {e}", file=sys.stderr, flush=True)
        c.close()
        return
    threading.Thread(target=pump, args=(c, g), daemon=True).start()
    pump(g, c)
    c.close(); g.close()

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--listen", type=int, default=6620)
    p.add_argument("--uds", default="/tmp/cf_vhu_vsock_3/vm.vsock")
    p.add_argument("--port", type=int, default=5555)
    a = p.parse_args()
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", a.listen)); s.listen(16)
    print(f"listening 127.0.0.1:{a.listen} -> {a.uds} vsock port {a.port}", file=sys.stderr, flush=True)
    while True:
        c, _ = s.accept()
        threading.Thread(target=handle, args=(c, a.uds, a.port), daemon=True).start()

if __name__ == "__main__":
    main()

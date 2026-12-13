#!/usr/bin/env python3
"""The running device's screen in a browser, with the mouse as a finger.

Usage: scripts/screen_view.py [--port 8600] [--vnc-port 6444]
Then open http://localhost:8600 (also from Windows: WSL2 forwards localhost).

Cuttlefish's own web client shows no picture with QEMU: the screen leaves QEMU through its
VNC server only (127.0.0.1:6444), and the pointer QEMU offers there is a relative mouse,
which does not follow the pointer of a VNC viewer. So this script
  - reads the screen from the VNC server (raw frames, kept up to date in the background),
  - serves a page that shows it, and
  - turns what the mouse and keyboard do on the page into "input" commands over adb:
      click            tap                    drag           swipe (sent when released)
      hold 0.6 s       long press             wheel          scroll
      typing           text, Enter, Backspace, arrows; Esc is Back
      buttons          Back, Home, Recents, Power, Unlock (wake, dismiss the lock screen)
Nothing is changed in the device. It listens on 127.0.0.1 only. Standard library only.
"""
import argparse, http.server, json, shlex, socket, struct, subprocess, sys, threading, time, zlib, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repository
ADB = [ROOT + "/cf/arm64/bin/adb", "-s", "127.0.0.1:6620"]

PAGE = r"""<!doctype html><html><head><meta charset="utf-8"><title>msoc device</title>
<style>
 body{margin:0;background:#1b1d21;color:#d7dae0;font:13px/1.4 system-ui,sans-serif;display:flex;gap:16px;padding:12px}
 #s{height:calc(100vh - 24px);cursor:crosshair;user-select:none;-webkit-user-drag:none;background:#000;outline:1px solid #3a3d44}
 #side{display:flex;flex-direction:column;gap:8px;min-width:190px}
 button{font:inherit;padding:7px 10px;background:#2b2e35;color:inherit;border:1px solid #454953;border-radius:5px;cursor:pointer}
 button:hover{background:#363a43} #st{color:#9aa0ab;white-space:pre-line} kbd{background:#2b2e35;padding:0 4px;border-radius:3px}
</style></head><body>
<img id="s" draggable="false" alt="device screen">
<div id="side">
 <button data-k="4">Back</button><button data-k="3">Home</button><button data-k="187">Recents</button>
 <button data-k="26">Power</button><button id="unlock">Unlock</button>
 <div id="st">connecting</div>
 <div>click: tap<br>drag: swipe<br>hold: long press<br>wheel: scroll<br>keys go to the device<br><kbd>Esc</kbd>: Back</div>
</div>
<script>
const img = document.getElementById('s'), st = document.getElementById('st');
let ver = 0, frames = 0, last = '';
async function loop() {
  for (;;) {
    try {
      const r = await fetch('/frame.png?v=' + ver, {cache: 'no-store'});
      if (r.status === 200) {
        ver = +r.headers.get('X-Version'); frames++;
        const u = URL.createObjectURL(await r.blob()), old = img.src;
        img.src = u; if (old.startsWith('blob:')) setTimeout(() => URL.revokeObjectURL(old), 1000);
        st.textContent = 'frame ' + frames + (last ? '\n' + last : '');
      } else if (r.status !== 204) { st.textContent = 'no picture: ' + await r.text(); await new Promise(f => setTimeout(f, 1000)); }
    } catch (e) { st.textContent = 'server not reachable'; await new Promise(f => setTimeout(f, 1000)); }
  }
}
async function send(o) {
  last = JSON.stringify(o);
  try { const r = await fetch('/input', {method: 'POST', body: JSON.stringify(o)}); if (!r.ok) last += ' -> ' + await r.text(); }
  catch (e) { last += ' -> not sent'; }
}
function pos(e) {
  const b = img.getBoundingClientRect();
  return [Math.round((e.clientX - b.left) * img.naturalWidth / b.width), Math.round((e.clientY - b.top) * img.naturalHeight / b.height)];
}
let down = null;
img.addEventListener('mousedown', e => { if (e.button === 0) { down = {p: pos(e), t: performance.now()}; e.preventDefault(); } });
window.addEventListener('mouseup', e => {
  if (!down) return;
  const p = pos(e), d = Math.round(performance.now() - down.t), a = down.p; down = null;
  if (Math.hypot(p[0] - a[0], p[1] - a[1]) < 12) send(d > 600 ? {t: 'hold', x: a[0], y: a[1], ms: d} : {t: 'tap', x: a[0], y: a[1]});
  else send({t: 'swipe', x: a[0], y: a[1], x2: p[0], y2: p[1], ms: Math.max(80, Math.min(d, 1500))});
});
let wheel = 0, wt = null, wp = null;
img.addEventListener('wheel', e => {
  e.preventDefault(); wheel += e.deltaY; wp = pos(e);
  clearTimeout(wt); wt = setTimeout(() => {
    const dy = Math.max(-600, Math.min(600, -wheel)); wheel = 0;
    send({t: 'swipe', x: wp[0], y: wp[1], x2: wp[0], y2: wp[1] + dy, ms: 200});
  }, 120);
}, {passive: false});
const KEYS = {Enter: 66, Backspace: 67, Escape: 4, Tab: 61, Delete: 112, ArrowUp: 19, ArrowDown: 20, ArrowLeft: 21, ArrowRight: 22};
let text = '', tt = null;
window.addEventListener('keydown', e => {
  if (e.ctrlKey || e.metaKey || e.altKey) return;
  if (KEYS[e.key]) { flush(); send({t: 'key', k: KEYS[e.key]}); e.preventDefault(); }
  else if (e.key.length === 1 && e.key >= ' ' && e.key <= '~') { text += e.key; clearTimeout(tt); tt = setTimeout(flush, 350); e.preventDefault(); }
});
function flush() { clearTimeout(tt); if (text) { send({t: 'text', s: text}); text = ''; } }
document.querySelectorAll('button[data-k]').forEach(b => b.onclick = () => send({t: 'key', k: +b.dataset.k}));
document.getElementById('unlock').onclick = () => send({t: 'unlock'});
loop();
</script></body></html>
"""


class Screen:
    """One RFB (VNC) connection kept open; the latest frame as RGB rows."""

    def __init__(self, port):
        self.port, self.lock, self.cond = port, threading.Lock(), None
        self.cond = threading.Condition(self.lock)
        self.w = self.h = 0
        self.fb = None
        self.version = 0
        self.error = "not connected yet"
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                self.session()
            except (OSError, ValueError) as e:
                with self.lock:
                    self.error = "VNC 127.0.0.1:%d: %s" % (self.port, e)
            time.sleep(1.0)

    def session(self):
        s = socket.create_connection(("127.0.0.1", self.port), timeout=10)
        s.settimeout(None)

        def rd(n):
            b = bytearray()
            while len(b) < n:
                c = s.recv(min(n - len(b), 1 << 20))
                if not c:
                    raise ValueError("connection closed")
                b += c
            return bytes(b)

        rd(12)
        s.sendall(b"RFB 003.008\n")
        n = rd(1)[0]
        if n == 0:
            raise ValueError("refused: " + rd(struct.unpack(">I", rd(4))[0]).decode(errors="replace"))
        if 1 not in rd(n):
            raise ValueError("the server asks for a password")
        s.sendall(b"\x01")
        if struct.unpack(">I", rd(4))[0] != 0:
            raise ValueError("security handshake failed")
        s.sendall(b"\x01")                                    # shared with other viewers
        w, h = struct.unpack(">HH", rd(4))
        rd(16)
        rd(struct.unpack(">I", rd(4))[0])
        # 32 bits a pixel, little endian, red in the lowest byte: memory order R G B x
        s.sendall(struct.pack(">BxxxBBBBHHHBBBxxx", 0, 32, 24, 0, 1, 255, 255, 255, 0, 8, 16))
        s.sendall(struct.pack(">BxHi", 2, 1, 0))              # raw encoding only
        fb = bytearray(w * h * 4)
        s.sendall(struct.pack(">BBHHHH", 3, 0, 0, 0, w, h))
        while True:
            t = rd(1)[0]
            if t == 0:
                rd(1)
                for _ in range(struct.unpack(">H", rd(2))[0]):
                    x, y, rw, rh, enc = struct.unpack(">HHHHi", rd(12))
                    if enc != 0:
                        raise ValueError("unexpected encoding %d" % enc)
                    data = rd(rw * rh * 4)
                    if x == 0 and rw == w:
                        fb[y * w * 4:(y + rh) * w * 4] = data
                    else:
                        for r in range(rh):
                            o = ((y + r) * w + x) * 4
                            fb[o:o + rw * 4] = data[r * rw * 4:(r + 1) * rw * 4]
                with self.cond:
                    self.w, self.h, self.fb, self.error = w, h, bytes(fb), None
                    self.version += 1
                    self.cond.notify_all()
                time.sleep(0.05)                              # at most about 20 frames a second
                s.sendall(struct.pack(">BBHHHH", 3, 1, 0, 0, w, h))
            elif t == 1:
                rd(1)
                rd(2)
                rd(struct.unpack(">H", rd(2))[0] * 6)
            elif t == 2:
                pass
            elif t == 3:
                rd(3)
                rd(struct.unpack(">I", rd(4))[0])
            else:
                raise ValueError("unexpected message %d" % t)

    def png(self, after, wait=2.0):
        """(version, png) of a frame newer than `after`, (version, None) if there is none yet."""
        with self.cond:
            if self.version <= after:
                self.cond.wait(wait)
            if self.fb is None:
                return 0, self.error
            if self.version <= after:
                return self.version, None
            w, h, fb, v = self.w, self.h, self.fb, self.version
        rgb = bytearray(w * h * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = fb[0::4], fb[1::4], fb[2::4]
        raw = b"".join(b"\x00" + rgb[r * w * 3:(r + 1) * w * 3] for r in range(h))

        def chunk(k, d):
            return struct.pack(">I", len(d)) + k + d + struct.pack(">I", zlib.crc32(k + d))
        return v, (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                   + chunk(b"IDAT", zlib.compress(raw, 1)) + chunk(b"IEND", b""))


def adb_input(o):
    """The device command for one action of the page; numbers and text are checked here."""
    def n(k, lo=0, hi=10000):
        v = int(o[k])
        if not lo <= v <= hi:
            raise ValueError(k)
        return str(v)
    t = o.get("t")
    if t == "tap":
        cmd = "input tap %s %s" % (n("x"), n("y"))
    elif t == "hold":
        cmd = "input swipe %s %s %s %s %s" % (n("x"), n("y"), n("x"), n("y"), n("ms", 100, 5000))
    elif t == "swipe":
        cmd = "input swipe %s %s %s %s %s" % (n("x"), n("y"), n("x2", -2000), n("y2", -2000), n("ms", 50, 5000))
    elif t == "key":
        cmd = "input keyevent %s" % n("k", 1, 400)
    elif t == "text":
        s = str(o["s"])[:200]
        if not all(" " <= c <= "~" for c in s):
            raise ValueError("text")
        cmd = "input text %s" % shlex.quote(s.replace(" ", "%s"))
    elif t == "unlock":
        cmd = "input keyevent 224; wm dismiss-keyguard; input keyevent 82"
    else:
        raise ValueError("unknown action")
    r = subprocess.run(ADB + ["shell", cmd], capture_output=True, text=True, timeout=30)
    if r.returncode != 0:
        raise RuntimeError((r.stderr or r.stdout).strip()[:200] or "adb failed (scripts/s1_adb_connect.sh?)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8600)
    ap.add_argument("--vnc-port", type=int, default=6444)
    a = ap.parse_args()
    screen = Screen(a.vnc_port)
    serial = threading.Lock()                                 # device commands one at a time, in order

    class H(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *args):
            pass

        def reply(self, code, body, ctype="text/plain; charset=utf-8", extra=()):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            for k, v in extra:
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            if self.path == "/":
                self.reply(200, PAGE.encode(), "text/html; charset=utf-8")
            elif self.path.startswith("/frame.png"):
                try:
                    after = int(self.path.split("v=")[1]) if "v=" in self.path else 0
                except ValueError:
                    after = 0
                v, png = screen.png(after)
                if isinstance(png, str):
                    self.reply(503, png.encode())
                elif png is None:
                    self.reply(204, b"")
                else:
                    self.reply(200, png, "image/png", [("X-Version", str(v))])
            else:
                self.reply(404, b"not found")

        def do_POST(self):
            if self.path != "/input":
                return self.reply(404, b"not found")
            try:
                o = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length", 0)), 4096)))
                with serial:
                    adb_input(o)
                self.reply(200, b"ok")
            except (ValueError, KeyError, TypeError) as e:
                self.reply(400, ("bad request: %s" % e).encode())
            except (RuntimeError, subprocess.TimeoutExpired) as e:
                self.reply(502, str(e).encode())

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", a.port), H)
    srv.daemon_threads = True
    print("screen of the device: http://localhost:%d  (VNC 127.0.0.1:%d, adb %s)  Ctrl-C to stop"
          % (a.port, a.vnc_port, ADB[2]), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())

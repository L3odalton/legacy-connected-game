"""Time from a key press to the first changed picture, measured from outside: works on any game.

A key (default Enter = Start: the pause menu) is pressed with SendInput at a known moment; the
game window is sampled as a 24x24 thumbnail off the screen as fast as GDI allows. Play itself
is bright (ice); the pause menu darkens the whole picture. The delay is the time until the first
sample clearly darker than play was in the half second before. The same key is pressed
again to leave the menu. Needs the window visible and in front.
  latency.py --exe NHLLegacy.exe [--trials 25] [--key 0x0D] [--csv out.csv]
"""
import argparse, ctypes, random, statistics, subprocess, sys, time
from ctypes import wintypes as w

u32, gdi = ctypes.WinDLL("user32", use_last_error=True), ctypes.WinDLL("gdi32")
N = 24

class BMI(ctypes.Structure):
    _fields_ = [("biSize", w.DWORD), ("biWidth", w.LONG), ("biHeight", w.LONG), ("biPlanes", w.WORD),
                ("biBitCount", w.WORD), ("biCompression", w.DWORD), ("biSizeImage", w.DWORD),
                ("a", w.LONG), ("b", w.LONG), ("c", w.DWORD), ("d", w.DWORD), ("pal", w.DWORD * 3)]

class KI(ctypes.Structure):
    _fields_ = [("wVk", w.WORD), ("wScan", w.WORD), ("dwFlags", w.DWORD), ("time", w.DWORD), ("extra", ctypes.c_void_p)]
class INPUT(ctypes.Structure):
    class U(ctypes.Union):
        _fields_ = [("ki", KI), ("pad", ctypes.c_byte * 32)]
    _fields_ = [("type", w.DWORD), ("u", U)]

def window_of(exe):
    out = subprocess.run(["tasklist", "/FI", "IMAGENAME eq " + exe, "/FO", "CSV", "/NH"], capture_output=True).stdout.decode("mbcs", "replace")
    pids = {int(l.split('","')[1]) for l in out.splitlines() if l.lower().startswith('"' + exe.lower())}
    if not pids: raise SystemExit("latency.py: %s is not running" % exe)
    best = [0, 0]
    def cb(h, _):
        pid = w.DWORD(); u32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value in pids and u32.IsWindowVisible(h):
            r = w.RECT(); u32.GetClientRect(h, ctypes.byref(r))
            if r.right * r.bottom > best[1]: best[0], best[1] = h, r.right * r.bottom
        return True
    u32.EnumWindows(ctypes.WINFUNCTYPE(ctypes.c_bool, w.HWND, w.LPARAM)(cb), 0)
    if not best[0]: raise SystemExit("latency.py: no window of %s" % exe)
    return best[0]

class Grab:
    def __init__(self, hwnd):
        ctypes.windll.shcore.SetProcessDpiAwareness(2)
        r = w.RECT(); u32.GetClientRect(hwnd, ctypes.byref(r))
        p = w.POINT(0, 0); u32.ClientToScreen(hwnd, ctypes.byref(p))
        # the middle 60 % of the picture: no scoreboard corner, no window frame
        self.x, self.y = p.x + r.right // 5, p.y + r.bottom // 5
        self.cx, self.cy = r.right * 3 // 5, r.bottom * 3 // 5
        self.scr = u32.GetDC(0); self.mem = gdi.CreateCompatibleDC(self.scr)
        bi = BMI(); bi.biSize = 40; bi.biWidth = N; bi.biHeight = -N; bi.biPlanes = 1; bi.biBitCount = 32
        self.bits = ctypes.c_void_p()
        gdi.CreateDIBSection.restype = w.HANDLE
        self.bmp = gdi.CreateDIBSection(self.mem, ctypes.byref(bi), 0, ctypes.byref(self.bits), None, 0)
        gdi.SelectObject(self.mem, w.HANDLE(self.bmp)); gdi.SetStretchBltMode(self.mem, 3)   # COLORONCOLOR: no filtering cost
        self.buf = (ctypes.c_ubyte * (N * N * 4)).from_address(self.bits.value)
    def shot(self):
        gdi.StretchBlt(self.mem, 0, 0, N, N, self.scr, self.x, self.y, self.cx, self.cy, 0x00CC0020)
        return bytes(self.buf)[::2]          # every second byte is enough to see a change

def diff(a, b):
    return sum(abs(x - y) for x, y in zip(a, b)) / len(a)

def key(vk, up):
    i = INPUT(); i.type = 1; i.u.ki.wVk = vk; i.u.ki.wScan = u32.MapVirtualKeyW(vk, 0); i.u.ki.dwFlags = 2 if up else 0
    u32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))

class XS(ctypes.Structure):
    _fields_ = [("packet", w.DWORD), ("buttons", w.WORD), ("lt", ctypes.c_ubyte), ("rt", ctypes.c_ubyte),
                ("lx", ctypes.c_short), ("ly", ctypes.c_short), ("rx", ctypes.c_short), ("ry", ctypes.c_short)]

def pad_mode(a, g):
    """The player presses Start on the controller; XInput gives the moment, the screen the answer.
    Same input path as in play, same for every game. Every press counts whose picture changes
    level clearly within 1.5 s (pausing darkens, resuming brightens)."""
    xi = ctypes.WinDLL("xinput1_4"); st = XS(); pc = time.perf_counter
    slot = next((i for i in range(4) if xi.XInputGetState(i, ctypes.byref(st)) == 0), None)
    if slot is None: raise SystemExit("latency.py: no XInput controller")
    mean = lambda b: sum(b) / len(b)
    print("controller %d: press Start to pause, wait a moment, press Start to resume; %d presses" % (slot, a.trials), flush=True)
    res = {"pause": [], "resume": []}; was = True; ring = []
    while len(res["pause"]) + len(res["resume"]) < a.trials:
        xi.XInputGetState(slot, ctypes.byref(st)); down = bool(st.buttons & 0x0010)
        lv = mean(g.shot()); ring.append(lv); ring = ring[-60:]
        if down and not was and len(ring) >= 30:
            t0 = pc(); m = statistics.mean(ring[-30:]); sd = statistics.pstdev(ring[-30:]); step = max(8.0, 6.0 * sd); hit = None
            while pc() - t0 < 1.5:
                lv = mean(g.shot())
                if abs(lv - m) > step: hit = ((pc() - t0) * 1000, "pause" if lv < m else "resume"); break
            if hit:
                res[hit[1]].append(hit[0]); print("  %-6s %4.0f ms" % (hit[1], hit[0]), flush=True)
            else: print("  no change", flush=True)
            time.sleep(0.5); ring = []
            xi.XInputGetState(slot, ctypes.byref(st)); down = bool(st.buttons & 0x0010)
        was = down
    for k, v in res.items():
        if v:
            v.sort(); print("%s: median %.0f ms, quartiles %.0f / %.0f, min %.0f, max %.0f (%d)" % (k, statistics.median(v), v[len(v) // 4], v[len(v) * 3 // 4], v[0], v[-1], len(v)))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="NHLLegacy.exe")
    ap.add_argument("--trials", type=int, default=25)
    ap.add_argument("--key", type=lambda s: int(s, 0), default=0x0D)
    ap.add_argument("--resume-key", type=lambda s: int(s, 0), default=0x4B, help="second key tried to leave the menu (K = cross)")
    ap.add_argument("--bright", type=float, default=110, help="picture level above which play is assumed (ice)")
    ap.add_argument("--hold", type=float, default=0.15, help="seconds the key stays down: a game that polls the pad at 30 Hz misses a short tap")
    ap.add_argument("--pad", action="store_true", help="the player presses Start on the controller instead of a key being sent")
    ap.add_argument("--window", type=float, default=1.5, help="seconds to wait for the picture to change")
    ap.add_argument("--csv")
    a = ap.parse_args()
    h = window_of(a.exe); u32.SetForegroundWindow(h); time.sleep(1.0)
    u32.GetForegroundWindow.restype = w.HWND
    def in_front():
        return u32.GetForegroundWindow() == h
    if not in_front():      # Windows lets a background program take the focus only sometimes; keys would go elsewhere
        print("click into the game window, waiting up to 180 s ...", flush=True)
        t = time.perf_counter()
        while not in_front():
            if time.perf_counter() - t > 180: raise SystemExit("latency.py: the game window is not in front")
            time.sleep(0.2)
        time.sleep(1.5)
    g = Grab(h); pc = time.perf_counter
    t = pc(); n = 0
    while pc() - t < 1.0: g.shot(); n += 1
    print("window %dx%d, %d samples per second" % (g.cx * 5 // 3, g.cy * 5 // 3, n), flush=True)
    if a.pad: return pad_mode(a, g)
    mean = lambda b: sum(b) / len(b)
    def level(secs):
        v = []; t = pc()
        while pc() - t < secs: v.append(mean(g.shot()))
        return v
    def press(kk):
        key(kk, False); time.sleep(a.hold); key(kk, True)
    # Calibrate on this game: level in play, level in the pause menu, and that the keys do what is assumed.
    t = pc()
    while statistics.mean(level(0.5)) < a.bright:      # a dark scene or a fade: wait for the ice
        if pc() - t > 400: raise SystemExit("latency.py: the picture stays dark; is play running?")
        time.sleep(1.0)
    time.sleep(2.0)
    play = statistics.mean(level(0.5)); press(a.key); time.sleep(a.window); menu = statistics.mean(level(0.3))
    if menu > 0.85 * play: raise SystemExit("latency.py: the key does not pause (level %.0f -> %.0f); is play running?" % (play, menu))
    thr = (play + menu) / 2
    press(a.resume_key); time.sleep(1.5)
    if statistics.mean(level(0.3)) < thr: raise SystemExit("latency.py: the resume key does not leave the pause menu")
    print("level in play %.0f, in the pause menu %.0f" % (play, menu), flush=True)
    st = {"paused": False}       # known from our own presses, not guessed from the picture: play has dark scenes too
    def resume():
        if st["paused"]:
            for _ in range(3):
                press(a.resume_key); time.sleep(1.5)
                if mean(g.shot()) > thr: st["paused"] = False; break
            if st["paused"]: return False
        t = pc()
        while mean(g.shot()) < thr:              # a dark scene in play: wait, press nothing
            if pc() - t > 40: return False
            time.sleep(0.5)
        return True
    res, rows = [], []
    for k in range(a.trials):
        if not in_front(): raise SystemExit("latency.py: the game window lost the focus, stopped")
        if not resume(): raise SystemExit("latency.py: cannot get back into play, stopped")
        time.sleep(0.8 + random.random())          # play runs; not in step with anything
        base = level(0.6)
        m, sd = statistics.mean(base), statistics.pstdev(base)
        if m < thr or sd > 6: print("  %2d  skipped: scene changing (level %.0f +- %.1f)" % (k, m, sd), flush=True); continue
        lim = m - max(6.0, 6.0 * sd)               # the menu darkens the picture: first sample clearly below play
        t0 = pc(); key(a.key, False); hit = None; up = False
        while pc() - t0 < a.window:
            lv = mean(g.shot()); t1 = pc()
            if not up and t1 - t0 > a.hold: key(a.key, True); up = True
            if lv < lim and hit is None: hit = (t1 - t0) * 1000
            if hit is not None and up: break
        key(a.key, True)
        time.sleep(1.0)
        paused = mean(g.shot()) < thr              # counts only if the menu really is up a second later
        st["paused"] = paused
        rows.append((k, hit if paused else None, lim, m))
        print("  %2d  %s  (play level %.0f +- %.1f)" % (k, ("%.0f ms" % hit) if hit and paused else "no pause", m, sd), flush=True)
        if hit and paused: res.append(hit)
    resume()
    if res:
        res.sort()
        print("delay key -> picture: median %.0f ms, quartiles %.0f / %.0f, min %.0f, max %.0f  (%d of %d)" % (
            statistics.median(res), res[len(res) // 4], res[len(res) * 3 // 4], res[0], res[-1], len(res), a.trials))
    if a.csv:
        open(a.csv, "w").write("trial,ms,limit,play\n" + "".join("%d,%s,%.2f,%.2f\n" % (k, "%.1f" % hh if hh else "", l, b) for k, hh, l, b in rows))

if __name__ == "__main__":
    sys.exit(main())

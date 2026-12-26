"""Sample where the busy threads of a running process spend their time.

Runs outside the game. Once a second it ranks the process's threads by CPU
time, then, during the next second, briefly suspends the busiest ones in turn
and reads their instruction pointer (user-mode RIP). Each sample is attributed
to a module (NHLLegacy.exe, igd12umd64.dll, ntdll.dll, ...) and, inside the
exe, to a function from the linker map. That answers "how much of the render
thread's time is in the GPU driver" without any profiler installed.

Limits to keep in mind when reading the numbers:
  - Samples are taken on wall-clock time, so a waiting thread is sampled too
    (its RIP is then the return address of the system call in ntdll/win32u).
  - Only the leaf address is exact. For a leaf inside a Windows module the
    stack is scanned for the first address in a non-Windows module ("via");
    only words that follow a call instruction count. A heuristic for "who called
    into Windows", not a real unwind.

Output (in --out):
  ticks.csv     sec, unix_begin, unix_end                    (wall clock of each sampling window)
  threads.csv   sec, tid, cpu_pct, start, description        (every thread above 1 %)
  samples.csv   sec, tid, module, symbol, via, count         (sampled threads only)
  hz_clock.csv  t, unix_seen                                 (with --hz-log: when each "[HZ] t=" line appeared)
  meta.json     pid, wall-clock start, process creation time, settings

Usage:
  python -I rip_sampler.py --pid <pid> --out <dir> [--map NHLLegacy.map] [--hz-log game.err.log]
                           [--threads 8] [--rate 200] [--seconds 0]
"""
import argparse
import bisect
import csv
import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import struct
import sys
import threading
import time

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
ntdll = ctypes.WinDLL("ntdll")

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
SYNCHRONIZE = 0x00100000
THREAD_SUSPEND_RESUME = 0x0002
THREAD_GET_CONTEXT = 0x0008
THREAD_QUERY_INFORMATION = 0x0040
TH32CS_SNAPTHREAD = 0x00000004
LIST_MODULES_ALL = 0x03
CONTEXT_CONTROL = 0x00100001          # CONTEXT_AMD64 | CONTEXT_CONTROL
CONTEXT_SIZE = 1232                   # sizeof(CONTEXT) on x64
CTX_FLAGS_OFS = 0x30
CTX_RSP_OFS = 0x98
CTX_RIP_OFS = 0xF8
ThreadQuerySetWin32StartAddress = 9
STACK_SCAN_BYTES = 4096
# Leaf modules that say nothing about who is responsible; look up the stack for the caller.
OS_PREFIXES = ("ntdll", "kernel", "win32u", "user32", "ucrtbase", "vcruntime", "msvcp", "combase", "gdi32")


class THREADENTRY32(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD),
                ("th32OwnerProcessID", wt.DWORD), ("tpBasePri", wt.LONG), ("tpDeltaPri", wt.LONG),
                ("dwFlags", wt.DWORD)]


class MODULEINFO(ctypes.Structure):
    _fields_ = [("lpBaseOfDll", ctypes.c_void_p), ("SizeOfImage", wt.DWORD), ("EntryPoint", ctypes.c_void_p)]


k32.OpenProcess.restype = wt.HANDLE
k32.OpenThread.restype = wt.HANDLE
k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.Thread32First.argtypes = [wt.HANDLE, ctypes.c_void_p]
k32.Thread32Next.argtypes = [wt.HANDLE, ctypes.c_void_p]
k32.SuspendThread.argtypes = [wt.HANDLE]
k32.SuspendThread.restype = wt.DWORD
k32.ResumeThread.argtypes = [wt.HANDLE]
k32.ResumeThread.restype = wt.DWORD
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
                                  ctypes.POINTER(ctypes.c_size_t)]
k32.GetThreadContext.argtypes = [wt.HANDLE, ctypes.c_void_p]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k32.GetThreadTimes.argtypes = [wt.HANDLE] + [ctypes.POINTER(ctypes.c_uint64)] * 4
k32.GetProcessTimes.argtypes = [wt.HANDLE] + [ctypes.POINTER(ctypes.c_uint64)] * 4
psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.POINTER(ctypes.c_void_p), wt.DWORD,
                                       ctypes.POINTER(wt.DWORD), wt.DWORD]
psapi.GetModuleInformation.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.POINTER(MODULEINFO), wt.DWORD]
psapi.GetModuleBaseNameW.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.LPWSTR, wt.DWORD]
ntdll.NtQueryInformationThread.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.ULONG, ctypes.c_void_p]
try:
    k32.GetThreadDescription.argtypes = [wt.HANDLE, ctypes.POINTER(wt.LPWSTR)]
    HAVE_DESC = True
except AttributeError:
    HAVE_DESC = False


def load_map(path):
    """lld-link /MAP: '0001:048585a0  d3d12_draw_indexed  00000001448595a0  lib:obj'.
    Returns sorted RVAs and names of code symbols (section 0001)."""
    syms = {}
    base = 0x140000000
    with open(path, "r", errors="replace") as f:
        for line in f:
            if "Preferred load address is" in line:
                base = int(line.split()[-1], 16)
                continue
            p = line.split()
            if len(p) < 3 or not p[0].startswith("0001:") or len(p[2]) != 16:
                continue
            try:
                va = int(p[2], 16)
            except ValueError:
                continue
            name = p[1]
            if name.endswith((".dbg", ".n")):
                continue
            syms.setdefault(va - base, name)
    rvas = sorted(syms)
    return rvas, [syms[r] for r in rvas]


class Modules:
    def __init__(self, hproc):
        self.hproc = hproc
        self.bases, self.ends, self.names = [], [], []
        self.refresh()

    def refresh(self):
        arr = (ctypes.c_void_p * 1024)()
        need = wt.DWORD()
        if not psapi.EnumProcessModulesEx(self.hproc, arr, ctypes.sizeof(arr), ctypes.byref(need), LIST_MODULES_ALL):
            return
        mods = []
        for i in range(min(need.value // ctypes.sizeof(ctypes.c_void_p), 1024)):
            mi = MODULEINFO()
            if not psapi.GetModuleInformation(self.hproc, arr[i], ctypes.byref(mi), ctypes.sizeof(mi)):
                continue
            buf = ctypes.create_unicode_buffer(260)
            psapi.GetModuleBaseNameW(self.hproc, arr[i], buf, 260)
            mods.append((mi.lpBaseOfDll or 0, mi.SizeOfImage, buf.value))
        mods.sort()
        self.bases = [m[0] for m in mods]
        self.ends = [m[0] + m[1] for m in mods]
        self.names = [m[2] for m in mods]

    def find(self, addr):
        i = bisect.bisect_right(self.bases, addr) - 1
        if i >= 0 and addr < self.ends[i]:
            return self.names[i], addr - self.bases[i]
        return "?", 0


def tail_hz(path, out_path, stop):
    """Note the wall-clock time at which each '[HZ] t=<n>s' line appears in the game's
    log (stderr is unbuffered), so the report can align sampler seconds with game seconds."""
    pat = re.compile(rb"^\[HZ\] t=(\d+)s ")
    pos, rest = 0, b""
    with open(out_path, "w", newline="") as out:
        w = csv.writer(out)
        w.writerow(["t", "unix_seen"])
        while not stop.is_set():
            try:
                with open(path, "rb") as f:
                    f.seek(pos)
                    data = f.read()
            except OSError:
                data = b""
            now = time.time()
            if data:
                pos += len(data)
                lines = (rest + data).split(b"\n")
                rest = lines.pop()
                for line in lines:
                    m = pat.match(line)
                    if m:
                        w.writerow([int(m.group(1)), f"{now:.3f}"])
                out.flush()
            stop.wait(0.02)


def list_threads(pid):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    out = []
    te = THREADENTRY32()
    te.dwSize = ctypes.sizeof(te)
    ok = k32.Thread32First(snap, ctypes.byref(te))
    while ok:
        if te.th32OwnerProcessID == pid:
            out.append(te.th32ThreadID)
        ok = k32.Thread32Next(snap, ctypes.byref(te))
    k32.CloseHandle(snap)
    return out


def thread_cpu_100ns(h):
    c, e, kt, ut = (ctypes.c_uint64() for _ in range(4))
    if not k32.GetThreadTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut)):
        return None
    return kt.value + ut.value


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--map")
    ap.add_argument("--exe-name", default="NHLLegacy.exe")
    ap.add_argument("--threads", type=int, default=8, help="busiest threads sampled each second")
    ap.add_argument("--rate", type=int, default=200, help="samples per second per sampled thread")
    ap.add_argument("--min-cpu", type=float, default=5.0, help="only sample threads above this CPU %%")
    ap.add_argument("--seconds", type=int, default=0, help="stop after this many seconds (0 = until exit)")
    ap.add_argument("--hz-log", help="game .err.log to watch for [HZ] lines (time alignment)")
    a = ap.parse_args()

    os.makedirs(a.out, exist_ok=True)
    rvas, names = load_map(a.map) if a.map else ([], [])
    hproc = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, False, a.pid)
    if not hproc:
        sys.exit(f"cannot open process {a.pid} (error {ctypes.get_last_error()})")
    c, e, kt, ut = (ctypes.c_uint64() for _ in range(4))
    k32.GetProcessTimes(hproc, ctypes.byref(c), ctypes.byref(e), ctypes.byref(kt), ctypes.byref(ut))
    created_unix = c.value / 1e7 - 11644473600.0
    mods = Modules(hproc)

    def symbol(addr):
        mod, rva = mods.find(addr)
        if mod.lower() == a.exe_name.lower() and rvas:
            i = bisect.bisect_right(rvas, rva) - 1
            return mod, names[i] if i >= 0 else f"rva_{rva:x}"
        return mod, ""

    raw = ctypes.create_string_buffer(CONTEXT_SIZE + 16)
    ctx = (ctypes.addressof(raw) + 15) & ~15
    stack_buf = ctypes.create_string_buffer(STACK_SCAN_BYTES)
    nread = ctypes.c_size_t()

    handles, start_sym, desc = {}, {}, {}

    def thread_handle(tid):
        h = handles.get(tid)
        if h is None:
            h = k32.OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, False, tid)
            handles[tid] = h or 0
            if h:
                sa = ctypes.c_uint64()
                ntdll.NtQueryInformationThread(h, ThreadQuerySetWin32StartAddress, ctypes.byref(sa), 8, None)
                m, s = symbol(sa.value) if sa.value else ("?", "")
                start_sym[tid] = f"{m}!{s}" if s else m
                d = ""
                if HAVE_DESC:
                    p = wt.LPWSTR()
                    if k32.GetThreadDescription(h, ctypes.byref(p)) >= 0 and p.value:
                        d = p.value
                desc[tid] = d
        return h

    def sample(h):
        """Stop the thread just long enough to read RIP (and, for a leaf inside a
        Windows module, the top of its stack). Returns (rip, stack bytes or None)."""
        if k32.SuspendThread(h) == 0xFFFFFFFF:
            return None, None
        stack = None
        try:
            ctypes.c_uint32.from_address(ctx + CTX_FLAGS_OFS).value = CONTEXT_CONTROL
            if not k32.GetThreadContext(h, ctypes.c_void_p(ctx)):
                return None, None
            rip = ctypes.c_uint64.from_address(ctx + CTX_RIP_OFS).value
            if mods.find(rip)[0].lower().startswith(OS_PREFIXES):
                rsp = ctypes.c_uint64.from_address(ctx + CTX_RSP_OFS).value
                for size in (STACK_SCAN_BYTES, 512):   # the big read fails near the top of the stack
                    if k32.ReadProcessMemory(hproc, ctypes.c_void_p(rsp), stack_buf, size, ctypes.byref(nread)):
                        stack = stack_buf.raw[:nread.value & ~7]
                        break
        finally:
            k32.ResumeThread(h)
        return rip or None, stack

    code_buf = ctypes.create_string_buffer(8)
    after_call = {}

    def is_return_address(v):
        """True if the bytes before v are a call instruction (E8 rel32, or FF /2 in one of
        its lengths). Stale pointers left on the stack rarely pass; real return addresses do."""
        r = after_call.get(v)
        if r is None:
            r = False
            if k32.ReadProcessMemory(hproc, ctypes.c_void_p(v - 7), code_buf, 7, ctypes.byref(nread)):
                b = code_buf.raw[:7]
                r = b[2] == 0xE8 or any(b[7 - n] == 0xFF and (b[8 - n] >> 3) & 7 == 2 for n in (2, 3, 4, 6, 7))
            after_call[v] = r
        return r

    def caller(stack):
        """First stack word that is a return address into a non-Windows module:
        'module' or 'module!symbol'."""
        if not mods.bases:
            return ""
        lo, hi = mods.bases[0], mods.ends[-1]
        for (v,) in struct.iter_unpack("<Q", stack):
            if lo <= v < hi:
                m, s = symbol(v)
                if m != "?" and not m.lower().startswith(OS_PREFIXES) and is_return_address(v):
                    return f"{m}!{s}" if s else m
        return ""

    t_start = time.time()
    meta = {"pid": a.pid, "sampler_start_unix": t_start, "process_created_unix": created_unix,
            "threads": a.threads, "rate": a.rate, "min_cpu": a.min_cpu, "map": a.map, "hz_log": a.hz_log}
    with open(os.path.join(a.out, "meta.json"), "w") as f:
        json.dump(meta, f, indent=1)

    stop = threading.Event()
    if a.hz_log:
        threading.Thread(target=tail_hz, args=(a.hz_log, os.path.join(a.out, "hz_clock.csv"), stop),
                         daemon=True).start()

    ftk = open(os.path.join(a.out, "ticks.csv"), "w", newline="")
    fth = open(os.path.join(a.out, "threads.csv"), "w", newline="")
    fsm = open(os.path.join(a.out, "samples.csv"), "w", newline="")
    wtk, wth, wsm = csv.writer(ftk), csv.writer(fth), csv.writer(fsm)
    wtk.writerow(["sec", "unix_begin", "unix_end"])
    wth.writerow(["sec", "tid", "cpu_pct", "start", "description"])
    wsm.writerow(["sec", "tid", "module", "symbol", "via", "count"])

    prev_cpu, prev_t, chosen = {}, None, []
    sec = 0
    try:
        while k32.WaitForSingleObject(hproc, 0) != 0:
            # about one second of round-robin sampling over the chosen threads
            w_begin = time.time()
            deadline = time.perf_counter() + 1.0
            counts = {}
            if chosen:
                interval = 1.0 / (a.rate * len(chosen))
                i = 0
                while time.perf_counter() < deadline:
                    tid = chosen[i % len(chosen)]
                    i += 1
                    h = handles.get(tid)
                    rip, stack = sample(h) if h else (None, None)
                    if rip:
                        key = (tid,) + symbol(rip) + (caller(stack) if stack else "",)
                        counts[key] = counts.get(key, 0) + 1
                    time.sleep(interval)
            else:
                time.sleep(1.0)
            wtk.writerow([sec, f"{w_begin:.3f}", f"{time.time():.3f}"])
            for (tid, mod, sym, via), n in counts.items():
                wsm.writerow([sec, tid, mod, sym, via, n])

            # CPU per thread since the last measurement, pick the next ones to sample
            if sec % 5 == 0:
                mods.refresh()
            now = time.perf_counter()
            elapsed = now - prev_t if prev_t else 0.0
            prev_t = now
            live = set(list_threads(a.pid))
            for tid in [t for t in handles if t not in live]:   # exited: free the handle, the id may be reused
                if handles[tid]:
                    k32.CloseHandle(handles[tid])
                del handles[tid]
                prev_cpu.pop(tid, None)
            cpu = {}
            for tid in live:
                h = thread_handle(tid)
                if not h:
                    continue
                v = thread_cpu_100ns(h)
                if v is None:
                    continue
                if tid in prev_cpu and elapsed > 0:
                    cpu[tid] = (v - prev_cpu[tid]) / 1e7 / elapsed * 100.0
                prev_cpu[tid] = v
            for tid, pct in cpu.items():
                if pct >= 1.0:
                    wth.writerow([sec, tid, f"{pct:.1f}", start_sym.get(tid, ""), desc.get(tid, "")])
            chosen = [t for t, p in sorted(cpu.items(), key=lambda x: -x[1]) if p >= a.min_cpu][:a.threads]
            for f in (ftk, fth, fsm):
                f.flush()
            sec += 1
            if a.seconds and sec >= a.seconds:
                break
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        for f in (ftk, fth, fsm):
            f.close()
        for h in handles.values():
            if h:
                k32.CloseHandle(h)
    print(f"rip_sampler: {sec} s sampled -> {a.out}")


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""XHG Turbo X V0.52 full hardware regression on a fresh floppy image.

Rebuilt from scratch this round (the V0.50-era scripts in .tmp were lost
to a sandbox reset). Lives in tests/ on purpose: persistent, and meant
to be committed alongside the source so it can't vanish again.

Usage:  python3 tests/test_v51.py [--boot-only N]
Expects imgbuild/floppy.img to be freshly rebuilt (run rebuild_v04.sh
twice for a truly blank image before the full pass).
"""
import os
import socket
import subprocess
import sys
import time

BASE = "/root/workspace/turbo-x-dev"
IMG = f"{BASE}/imgbuild/floppy.img"
TMP = f"{BASE}/.tmp"
KEY_DELAY = 0.08          # seconds between sendkey strokes
POLL = 0.5

os.makedirs(TMP, exist_ok=True)

results = []              # (name, ok, detail)


def record(name, ok, detail=""):
    results.append((name, ok, detail))
    print(("PASS " if ok else "FAIL ") + name + (" :: " + detail if detail else ""))
    sys.stdout.flush()


class VM:
    def __init__(self, boot):
        self.boot = boot
        self.serial = f"{TMP}/serial_b{boot}.log"
        self.sock = f"{TMP}/qmon_b{boot}.sock"
        self.pcap = f"{TMP}/dump_b{boot}.pcap"
        for p in (self.serial, self.sock, self.pcap):
            if os.path.exists(p):
                os.remove(p)
        cmd = [
            "qemu-system-x86_64", "-cpu", "core2duo", "-m", "128M",
            "-drive", f"format=raw,file={IMG},if=ide",
            "-display", "none",
            "-serial", f"file:{self.serial}",
            "-monitor", f"unix:{self.sock},server,nowait",
            "-netdev", "user,id=n0",
            "-device", "e1000,netdev=n0",
            "-object", f"filter-dump,id=fd0,netdev=n0,file={self.pcap}",
        ]
        self.proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.DEVNULL)
        # wait for the monitor socket
        for _ in range(100):
            if os.path.exists(self.sock):
                break
            time.sleep(0.1)
        time.sleep(1.0)

    def kill(self):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()

    # ---- monitor input -------------------------------------------------
    def _sock(self):
        s = socket.socket(socket.AF_UNIX)
        s.connect(self.sock)
        s.settimeout(0.2)
        try:
            s.recv(65536)
        except Exception:
            pass
        return s

    def type_line(self, line, tries=2, base=0):
        """Type a shell line via sendkey, one key at a time. The very
        first line after boot can be swallowed as unknown input; if the
        command never echoes back (searching from `base`), send a bare
        ret and retype it."""
        for t in range(tries):
            s = self._sock()
            if t > 0:
                s.send(b"sendkey ret\n")     # flush a half-typed line
                time.sleep(0.3)
            for ch in line:
                key = {"\n": "ret", " ": "spc"}.get(ch, ch)
                s.send(f"sendkey {key}\n".encode())
                time.sleep(KEY_DELAY)
                try:
                    s.recv(65536)
                except Exception:
                    pass
            s.send(b"sendkey ret\n")
            time.sleep(0.3)
            try:
                s.recv(65536)
            except Exception:
                pass
            s.close()
            if self.wait_marker(line, timeout=5, quiet=True, start=base):
                return True
        return False

    def log_size(self):
        try:
            return os.path.getsize(self.serial)
        except OSError:
            return 0

    def send_key(self, key):
        """Inject a single key through the monitor (for interactive demos)."""
        s = self._sock()
        s.send(f"sendkey {key}\n".encode())
        time.sleep(0.2)
        try:
            s.recv(65536)
        except Exception:
            pass
        s.close()

    # ---- serial log polling ---------------------------------------------
    def wait_marker(self, marker, timeout=120, quiet=False, start=0):
        deadline = time.time() + timeout
        size = 0
        if os.path.exists(self.serial):
            size = os.path.getsize(self.serial)
        if start:
            size = start
        while time.time() < deadline:
            try:
                if os.path.exists(self.serial):
                    with open(self.serial, "rb") as f:
                        f.seek(max(0, size - 4096) if quiet else start)
                        data = f.read().decode(errors="replace")
                    if marker in data:
                        return True
            except OSError:
                pass
            time.sleep(POLL)
        return False

    def wait_prompt(self, timeout=120):
        return self.wait_marker("xhg> ", timeout=timeout)


# ---- test definitions ----------------------------------------------------
# (kind, name, marker) — marker must appear in the serial log after the
# command finishes. "receipt" means the generic shell completion line.
BOOT1_RUN = [
    # demos with their own ok-markers
    # bigfile must be the first disk demo: its boot1 branch formats the
    # fresh disk via xdfs_probe; after notes has formatted it, bigfile
    # would take its boot2 branch and fail on missing mid.bin
    ("run", "bigfile", "[bigfile] ok: v7 indirect blocks verified"),
    ("run", "notes",   "[notes] ok: user-space library verified"),
    ("run", "dirs",    "[dirs] ok: v7 directories verified"),
    ("run", "mv",      "[mv] ok: v7 rename and move verified"),
    ("run", "log",     "[app] ok: v7 append verified"),
    ("run", "wr",      "[wr] ok: v7 write verified"),
    ("run", "trunc",   "[trunc] ok: v7 truncate verified"),
    ("run", "ed",      "[ed] ok: buffered stdio over XDFS verified"),
    ("run", "wc",      "[wc] ok: x_fgets + x_printf verified"),
    ("run", "report",  "[report] ok: x_fprintf + x_ungetc verified"),
    ("run", "bench",   "[bench] ok: write-combining verified"),
    ("run", "nic",     "[nic] ok: e1000 tx verified"),
    ("run", "nic",     "[nic] ok: e1000 rx verified (arp reply from 10.0.2.2)"),
    ("run", "nic",     "[nic] ok: user-space net stack verified (arp + icmp ping 10.0.2.2)"),
    # bigpipe forks, so it needs the multitask path — `run` is the
    # single-run mode where the scheduler is off and fork returns -1
    ("tasks", "bigpipe", "[bigpipe] ok: 20000 bytes"),
    # demos without ok-markers: assert the shell receipt
    ("run", "hello",   "run: back in kernel, user exit code = 42"),
    ("run", "crash",   "*** ring-3 crash"),
    ("run", "grow",    "run: back in kernel, user exit code = "),
    ("run", "brk",     "run: back in kernel, user exit code = "),
    ("run", "fs",      "run: back in kernel, user exit code = "),
    ("run", "args",    "run: back in kernel, user exit code = "),
    ("run", "hotp",    "run: back in kernel, user exit code = "),
    ("run", "gfx",     "run: back in kernel, user exit code = "),
]

BOOT1_TASKS = [
    "fork", "wait", "kill", "sig", "pipeb", "ping", "alarm", "prio",
    "schedstat", "fsdir", "disk", "dfs", "sigq", "pipewb", "eofpipe",
    # bench stays out of the tasks group: run as a task it would take its
    # boot2 branch (files exist) and append +700B, breaking the real
    # boot2 persistence verify (size 34100 != expected 33400)
]

BOOT2_PERSIST = [
    ("log",     "reboot append verified"),
    ("bench",   "reboot persistence verified"),
    ("bigfile", "reboot persistence verified"),
    ("dirs",    "reboot persistence verified"),
    ("ed",      "reboot persistence verified"),
    ("mv",      "reboot persistence verified"),
    ("trunc",   "reboot truncate verified"),
    ("wr",      "reboot write verified"),
]


def run_boot1():
    vm = VM(1)
    try:
        ok = vm.wait_prompt(timeout=90)
        record("boot1: kernel banner", vm.wait_marker("XHG Turbo X V0.52", timeout=30))
        record("boot1: shell prompt", ok)
        if not ok:
            return vm
        for kind, name, marker in BOOT1_RUN:
            base = vm.log_size()
            typed = vm.type_line(f"{kind} {name}", base=base)
            if name == "gfx":
                # gfxdemo is interactive: it spins in its event loop
                # until a 'q' keypress exits with code 42
                vm.wait_marker("REDRAW MODE=", timeout=60, start=base)
                vm.send_key("q")
            got = vm.wait_marker(marker, timeout=180, start=base)
            record(f"boot1 {kind} {name}: {marker[:44]}", typed and got)
        for name in BOOT1_TASKS:
            base = vm.log_size()
            typed = vm.type_line(f"tasks {name}", base=base)
            got = vm.wait_marker("tasks: all tasks done, back in kernel",
                                 timeout=180, start=base)
            record(f"boot1 tasks {name}", typed and got)
        base = vm.log_size()
        typed = vm.type_line("runbg", base=base)
        got = vm.wait_marker("runbg: background task finished, back in kernel",
                             timeout=180, start=base)
        record("boot1 runbg", typed and got)
    finally:
        pass
    return vm


def run_boot2():
    vm = VM(2)
    try:
        ok = vm.wait_prompt(timeout=90)
        record("boot2: shell prompt", ok)
        if not ok:
            return
        for name, marker in BOOT2_PERSIST:
            base = vm.log_size()
            typed = vm.type_line(f"run {name}", base=base)
            got = vm.wait_marker(marker, timeout=180, start=base)
            record(f"boot2 run {name}: {marker}", typed and got)
    finally:
        vm.kill()


def main():
    t0 = time.time()
    vm1 = run_boot1()
    if vm1:
        vm1.kill()
        time.sleep(2)
    run_boot2()
    time.sleep(1)

    passed = sum(1 for _, ok, _ in results if ok)
    total = len(results)
    print(f"\n{'=' * 60}")
    print(f"RESULT: {passed}/{total} " + ("ALL GREEN" if passed == total else "FAILURES PRESENT"))
    print(f"elapsed: {time.time() - t0:.0f}s")
    return 0 if passed == total else 1


if __name__ == "__main__":
    sys.exit(main())

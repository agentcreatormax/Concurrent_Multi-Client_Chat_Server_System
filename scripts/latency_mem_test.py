#!/usr/bin/env python3
"""
latency_mem_test.py — Chat-server benchmark.

TEST 1 (latency): 10 simultaneous clients; all 10 rotate as broadcast senders
  (ROUNDS probes each); every other client records t_recv − t_send in ms.
  Total samples = 10 × 9 × ROUNDS.  Username pool: lu1..lu10.

TEST 2 (stress): n = 1..10 clients (pool: mu1..mu10, completely separate from
  the latency pool to eliminate "already logged in" races); clients actively
  broadcast during the CPU-sampling window so CPU% is non-zero.

Usage:
    python3 scripts/latency_mem_test.py          # full  (ROUNDS = 15)
    python3 scripts/latency_mem_test.py --quick  # fast  (ROUNDS = 4)
"""

import csv, os, socket, statistics, struct, subprocess, sys
import threading, time, uuid
from pathlib import Path

# ── Config ─────────────────────────────────────────────────────────────────────
# Use the discovery server port your discovery_server.c uses (your file uses 9090)
DS_PORT      = 9090

# Servers metadata: names are keys used throughout the script (we map them to exe names)
# port in this list is ignored for binding (your servers are hardcoded to PORT 8080).
SERVERS      = [("fork", 8080), ("thread", 8080), ("nonblocking", 8080)]

BASE_PW      = "pass1234"
MAX_N        = 10
ROUNDS       = 15           # probes per sender; --quick → 4
STEADY_WAIT  = 1.2
CPU_SAMPLE_S = 2.0          # window for active-traffic CPU measurement
LOGOUT_WAIT  = 0.6          # per-client gap after logout

# Separate cport ranges and username pools prevent cross-test "already logged in"
LAT_PFXU  = "lu"            # lu1..lu10
MEM_PFXU  = "mu"            # mu1..mu10
LAT_CPORT = 7100            # lu1→7100, lu2→7101, …
MEM_CPORT = 7300            # mu1→7300, mu2→7301, …

PROJECT_ROOT = Path(__file__).resolve().parent.parent
BIN     = PROJECT_ROOT / "target"   # <--- executables are in target/
METRICS = PROJECT_ROOT / "metrics"
METRICS.mkdir(exist_ok=True)

MSG_DS_REGISTER = 0x01
MSG_LOGIN = 0x10; MSG_LOGOUT = 0x11; MSG_BROADCAST = 0x12
MSG_DELIVER = 0x30; MSG_ACK = 0xF0; MSG_ERROR = 0xFF
PROBE_PREFIX = "BENCH_"

# Because your servers are hardcoded to bind to 8080 in the C source,
# tests run them sequentially and expect them to bind to this port:
SERVER_BIND_PORT = 8080

# Map the test-name to your actual executable filename in target/
EXE_MAP = {
    "fork": "fork_server",
    "thread": "thread_server",
    "nonblocking": "select_server",   # your select_server is the nonblocking implementation
}


# ── Wire protocol ──────────────────────────────────────────────────────────────
def _recvall(sock, n):
    buf = bytearray()
    while len(buf) < n:
        try:
            d = sock.recv(n - len(buf))
        except OSError:
            return None
        if not d:
            return None
        buf.extend(d)
    return bytes(buf)

def _send_msg(sock, t, pl=b""):
    try:
        sock.sendall(struct.pack(">BI", t, len(pl)) + pl)
        return True
    except OSError:
        return False

def _recv_msg(sock):
    h = _recvall(sock, 5)
    if not h:
        return None, None
    t, n = struct.unpack(">BI", h)
    pl = _recvall(sock, n) if n else b""
    return (t, pl) if pl is not None else (None, None)

def _pack(*ss):
    return b"".join(s.encode() + b"\0" for s in ss)

def _fields(pl):
    return [p.decode(errors="replace") for p in pl.split(b"\0") if p]


# ── DS registration ────────────────────────────────────────────────────────────
def ds_register(user, pw, cport):
    try:
        s = socket.create_connection(("127.0.0.1", DS_PORT), 5)
    except OSError:
        return False
    _send_msg(s, MSG_DS_REGISTER, _pack(user, pw, str(cport)))
    t, r = _recv_msg(s)
    s.close()
    if t == MSG_ACK:
        return True
    if t == MSG_ERROR and r:
        txt = r.rstrip(b"\0").decode(errors="replace").lower()
        if "taken" in txt or "already" in txt:
            return True
    return False

def register_pool(prefix, cport_base, n=MAX_N):
    print(f"  Registering {prefix}1..{prefix}{n} ...", flush=True)
    ok = sum(ds_register(f"{prefix}{i}", BASE_PW, cport_base + i - 1)
             for i in range(1, n + 1))
    print(f"  Done ({ok}/{n})", flush=True)


# ── ChatClient ─────────────────────────────────────────────────────────────────
class ChatClient:

    def __init__(self, chat_port, user, pw, cport):
        self.port = chat_port
        self.user = user
        self.sock = None
        self.logged_in = False
        self.probes = {}
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._th = None

    def login(self, timeout=5.0):
        try:
            self.sock = socket.create_connection(("127.0.0.1", self.port), timeout)
        except OSError as e:
            print(f"    [{self.user}] connect: {e}", flush=True)
            return False
        # send LOGIN command
        msg = f"LOGIN {self.user}\n".encode()
        self.sock.sendall(msg)
        self.logged_in = True
        # start reader thread
        self._th = threading.Thread(target=self._reader, daemon=True)
        self._th.start()
        return True

    def _reader(self):
        while not self._stop.is_set():
            try:
                data = self.sock.recv(4096)
            except:
                break
            if not data:
                break
            txt = data.decode(errors="ignore")
            if PROBE_PREFIX in txt:
                pid = txt.split(PROBE_PREFIX)[1].split()[0]
                with self._lock:
                    self.probes.setdefault(pid, time.perf_counter())

    def broadcast(self, txt):
        try:
            self.sock.sendall(f"BROADCAST {txt}\n".encode())
            return True
        except:
            return False

    def send_probe(self):
        pid = uuid.uuid4().hex[:12]
        t0 = time.perf_counter()
        self.broadcast(f"{PROBE_PREFIX}{pid}")
        return pid, t0

    def wait_probe(self, pid, timeout=3.0):
        deadline = time.time() + timeout
        while time.time() < deadline:
            with self._lock:
                if pid in self.probes:
                    return self.probes[pid]
            time.sleep(0.005)
        return None

    def logout(self):
        if not self.logged_in:
            return
        try:
            self.sock.sendall(b"DISCONNECT\n")
        except:
            pass
        self._stop.set()
        try:
            self.sock.close()
        except:
            pass
        self.logged_in = False
# ── /proc helpers ──────────────────────────────────────────────────────────────
def _child_pids(pid):
    res = []
    try:
        for e in os.scandir("/proc"):
            if not e.name.isdigit():
                continue
            try:
                with open(f"/proc/{e.name}/stat") as f:
                    if int(f.read().split()[3]) == pid:
                        res.append(int(e.name))
            except OSError:
                pass
    except OSError:
        pass
    return res

def _all_pids(pid):
    visited, front = [], [pid]
    while front:
        p = front.pop()
        visited.append(p)
        front.extend(_child_pids(p))
    return visited

def _rss(pid):
    try:
        with open(f"/proc/{pid}/status") as f:
            for l in f:
                if l.startswith("VmRSS:"):
                    return int(l.split()[1])
    except OSError:
        pass
    return 0

def _pss(pid):
    for path in (f"/proc/{pid}/smaps_rollup", f"/proc/{pid}/smaps"):
        try:
            total = 0
            with open(path) as f:
                for l in f:
                    if l.startswith("Pss:"):
                        total += int(l.split()[1])
            return total
        except OSError:
            pass
    return 0

def _ticks(pids):
    t = 0
    for p in pids:
        try:
            with open(f"/proc/{p}/stat") as f:
                parts = f.read().split()
            t += int(parts[13]) + int(parts[14])
        except OSError:
            pass
    return t

def measure_mem(srv_pid):
    """Sum VmRSS and PSS over the full process tree (catches fork children)."""
    pids = _all_pids(srv_pid)
    return sum(_rss(p) for p in pids), sum(_pss(p) for p in pids)

def measure_cpu_active(srv_pid, clients, sample_s=CPU_SAMPLE_S):
    """
    Measure CPU% over sample_s while clients broadcast continuously.
    Idle measurement always returns 0 — active traffic is required.
    """
    hz   = os.sysconf(os.sysconf_names["SC_CLK_TCK"])
    stop = threading.Event()

    def _load():
        while not stop.is_set():
            for c in clients:
                if c.logged_in:
                    c.broadcast("cpu_load_msg")
            time.sleep(0.02)

    th = threading.Thread(target=_load, daemon=True)
    th.start()

    pids = _all_pids(srv_pid)
    c0, t0 = _ticks(pids), time.time()
    time.sleep(sample_s)
    stop.set()

    pids = _all_pids(srv_pid)   # re-scan to include newly forked children
    c1, t1 = _ticks(pids), time.time()
    dt = t1 - t0
    return max(0.0, (c1 - c0) / hz / dt * 100.0) if dt > 0 else 0.0


# ── Port / process helpers ─────────────────────────────────────────────────────
def wait_port(port, timeout=12.0):
    dl = time.time() + timeout
    while time.time() < dl:
        try:
            socket.create_connection(("127.0.0.1", port), 0.4).close()
            return True
        except OSError:
            time.sleep(0.2)
    return False

def kill_port(port):
    os.system(
        f"ss -ltnp 2>/dev/null | grep ':{port} '"
        f" | grep -oP 'pid=\\K[0-9]+'"
        f" | xargs -r sudo kill -9 2>/dev/null || true"
    )
    time.sleep(0.3)

def start_server(name, port):
    kill_port(SERVER_BIND_PORT)
    exe = EXE_MAP.get(name, f"{name}_server")
    exe_path = BIN / exe
    if not exe_path.exists():
        print(f"  [!] missing executable: {exe_path}", flush=True)
        return None
    # start server (your servers bind to 8080 internally)
    p = subprocess.Popen([str(exe_path)],
                         stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    if not wait_port(SERVER_BIND_PORT, timeout=8.0):
        print(f"  [!] {name} failed to start and bind on {SERVER_BIND_PORT}", flush=True)
        try:
            p.kill()
        except:
            pass
        return None
    print(f"  {name} started (pid={p.pid} bound_port={SERVER_BIND_PORT})", flush=True)
    return p

def stop_server(proc, port):
    proc.terminate()
    try:
        proc.wait(timeout=4)
    except subprocess.TimeoutExpired:
        proc.kill()
    # ensure the bind port is freed
    kill_port(SERVER_BIND_PORT)
    time.sleep(0.4)

def logout_all(clients):
    for c in clients:
        c.logout()
        time.sleep(LOGOUT_WAIT)

def login_n(chat_port, prefix, cport_base, n):
    clients = []
    for i in range(1, n + 1):
        c = ChatClient(chat_port, f"{prefix}{i}", BASE_PW, cport_base + i - 1)
        if c.login():
            clients.append(c)
        else:
            print(f"    [!] {prefix}{i} login failed", flush=True)
    return clients


# ── TEST 1: Latency (all clients rotate as senders) ───────────────────────────
def run_latency_test(name, port, rounds):
    print(f"\n  [Latency] Logging in {MAX_N} clients ...", flush=True)
    clients = login_n(port, LAT_PFXU, LAT_CPORT, MAX_N)

    if len(clients) < 2:
        print("  [Latency] Need >= 2 clients — skipping.", flush=True)
        logout_all(clients)
        return []

    time.sleep(0.5)   # let server-notice storm settle

    all_lats = []
    total = len(clients)
    print(f"  [Latency] {total} active — each of {total} clients sends {rounds} probes ...", flush=True)

    for sender in clients:
        receivers = [c for c in clients if c is not sender]
        for _ in range(rounds):
            pid, t0 = sender.send_probe()
            for rcv in receivers:
                t = rcv.wait_probe(pid, timeout=3.0)
                if t is not None:
                    all_lats.append((t - t0) * 1000.0)
            time.sleep(0.04)

    print(f"  [Latency] {len(all_lats)} delivery samples collected.", flush=True)
    logout_all(clients)
    return all_lats


# ── TEST 2: Memory + CPU stress ────────────────────────────────────────────────
def run_stress(name, port, srv_pid):
    """
    n = 1..MAX_N; separate username pool (mu*) eliminates "already logged in".
    CPU measured under active broadcast load to produce non-zero values.
    """
    rows = []
    print(f"\n  [Stress] n=1..{MAX_N} ...", flush=True)

    for n in range(1, MAX_N + 1):
        clients = login_n(port, MEM_PFXU, MEM_CPORT, n)
        n_ok = len(clients)
        time.sleep(STEADY_WAIT)

        rss, pss = measure_mem(srv_pid)
        cpu      = measure_cpu_active(srv_pid, clients)   # active traffic → non-zero

        rows.append({"n": n, "n_ok": n_ok, "vmrss_kb": rss, "pss_kb": pss, "cpu_pct": cpu})
        print(
            f"    n={n:2d} ok={n_ok}  RSS={rss:,}kB ({rss/1024:.1f}MB)"
            f"  PSS={pss:,}kB ({pss/1024:.1f}MB)  CPU={cpu:.2f}%",
            flush=True
        )

        logout_all(clients)
        time.sleep(0.6)

    return rows


# ── CSV helpers ───────────────────────────────────────────────────────────────
def save_lat_raw(srv, lats):
    p = METRICS / f"{srv}_latency_raw.csv"
    with open(p, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["sample", "delivery_ms"])
        for i, v in enumerate(lats, 1):
            w.writerow([i, round(v, 4)])

def save_lat_summary(srv, lats):
    n = len(lats)
    avg = statistics.mean(lats) if lats else 0
    med = statistics.median(lats) if lats else 0
    mn, mx = (min(lats), max(lats)) if lats else (0, 0)
    std = statistics.stdev(lats) if n > 1 else 0
    p95 = sorted(lats)[int(0.95 * n) - 1] if n >= 20 else mx
    p = METRICS / f"{srv}_latency_summary.csv"
    with open(p, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["server","n_samples","avg_ms","median_ms","min_ms","max_ms","std_ms","p95_ms"])
        w.writerow([srv, n, round(avg,3), round(med,3), round(mn,3), round(mx,3), round(std,3), round(p95,3)])

def save_mem_csv(srv, rows):
    p = METRICS / f"{srv}_memory.csv"
    with open(p, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["n", "vmrss_kb", "pss_kb", "cpu_pct"])
        for r in rows:
            w.writerow([r["n"], r["vmrss_kb"], r["pss_kb"], round(r["cpu_pct"], 3)])


# ── Summary report ─────────────────────────────────────────────────────────────
def build_report(lat_data, mem_data, rounds):
    lines = ["=" * 72, "  CHAT SERVER BENCHMARK — SUMMARY REPORT", "=" * 72, "",
             "  TEST 1: DELIVERY LATENCY",
             f"  10 clients, all rotate as senders, {rounds} rounds each.",
             f"  Total samples per server = {MAX_N} × {MAX_N-1} × {rounds} = {MAX_N*(MAX_N-1)*rounds}", ""]
    hdr = f"  {'Server':<16}{'Samples':>8}{'Avg ms':>8}{'Median':>8}{'Min':>7}{'Max':>7}{'Std':>7}{'P95':>7}"
    lines += [hdr, "  " + "-" * 67]
    for srv, lats in lat_data.items():
        if not lats:
            lines.append(f"  {srv:<16}  (no data)")
            continue
        n = len(lats); s = sorted(lats)
        avg = statistics.mean(lats); med = statistics.median(lats)
        std = statistics.stdev(lats) if n > 1 else 0
        p95 = s[int(0.95 * n) - 1] if n >= 20 else s[-1]
        lines.append(f"  {srv:<16}{n:>8}{avg:>8.3f}{med:>8.3f}{min(lats):>7.3f}"
                     f"{max(lats):>7.3f}{std:>7.3f}{p95:>7.3f}")

    lines += ["", "", "  TEST 2: MEMORY + CPU vs NUMBER OF CLIENTS",
              "  (fork aggregates full process tree; nonblocking pre-allocates, so RSS is flat)"]
    for srv, rows in mem_data.items():
        lines += [f"\n  [{srv.upper()}]",
                  f"  {'n':>4}  {'VmRSS kB':>10}  {'PSS kB':>10}  {'VmRSS MB':>10}  {'PSS MB':>10}  {'CPU%':>7}",
                  "  " + "-" * 60]
        for r in rows:
            lines.append(
                f"  {r['n']:>4d}  {r['vmrss_kb']:>10,d}  {r['pss_kb']:>10,d}"
                f"  {r['vmrss_kb']/1024:>10.2f}  {r['pss_kb']/1024:>10.2f}"
                f"  {r['cpu_pct']:>7.2f}"
            )
    lines.append("\n" + "=" * 72)
    return "\n".join(lines)


# ── Per-server suite ───────────────────────────────────────────────────────────
def run_suite(name, port, rounds):
    print(f"\n{'='*60}\n  SERVER: {name.upper()}  port={port}\n{'='*60}", flush=True)
    proc = start_server(name, port)
    if not proc:
        return [], []

    # print("  Skipping discovery registration (not required for this server)")

    lats = run_latency_test(name, port, rounds)
    save_lat_raw(name, lats)
    save_lat_summary(name, lats)

    time.sleep(1.5)   # extra buffer (different pool anyway — belt and braces)

    mem = run_stress(name, port, proc.pid)
    save_mem_csv(name, mem)

    stop_server(proc, port)
    return lats, mem


# ── main ───────────────────────────────────────────────────────────────────────
def main():
    rounds = 4 if "--quick" in sys.argv else ROUNDS
    print("==> Starting discovery server ...", flush=True)
    kill_port(DS_PORT)
    for db in ("discovery.db", "credentials.db"):
        if os.path.exists(db):
            os.remove(db)

    # Start discovery server from target/ (no CLI arg; discovery_server.c uses #define PORT)
    ds = subprocess.Popen([str(BIN / "discovery_server")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if not wait_port(DS_PORT):
        print("[!] Discovery server failed to start."); sys.exit(1)
    print(f"    DS ready (pid={ds.pid})", flush=True)

    all_lats, all_mem = {}, {}
    try:
        for name, port in SERVERS:
            lats, mem = run_suite(name, port, rounds)
            all_lats[name] = lats
            all_mem[name]  = mem
    finally:
        ds.terminate()
        try:
            ds.wait(timeout=3)
        except subprocess.TimeoutExpired:
            ds.kill()

    txt = build_report(all_lats, all_mem, rounds)
    print("\n" + txt)
    (METRICS / "summary_report.txt").write_text(txt)
    print(f"\nCSVs  → {METRICS}/")
    print("Plots → python3 scripts/plot_results.py")


if __name__ == "__main__":
    main()
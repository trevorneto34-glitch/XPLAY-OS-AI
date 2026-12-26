#!/usr/bin/env python3
"""Parallel runner for tools/build-test.sh (Wave L rewrite, 2026-12-22).

The serial script remains the definition of green: default invocation of
build-test.sh is unchanged. With GATE_PARALLEL=1 build-test.sh execs this
runner, which parses the CURRENT build-test.sh into its `# --- N.` sections
and runs them in three phases:

  foundation (serial): 0a, 0, 1, 2, 5 -- libtrt.a, guest PEs, kernel32/
      user32 import libs + guest_game.exe that later sections read.
  pool: every other section, up to GATE_JOBS at once. True dependencies
      run as sequential chains inside one job; write-write collisions on
      tests/out files are renamed in the generated per-section copy only
      (serial bodies untouched).
  exclusive (serial, after pool): corpus execution, WASAPI/winmm/timer
      pacing, memory-ceiling/governor, Mono/FNA stack builds.

Fail-closed: if the section map no longer matches the script (a dep-chain
or rename target missing, or a NEW write collision / read-after-write the
map does not cover), the runner refuses and tells you to run serial.
Pass/fail semantics match serial: exit 0 iff every section passes; on the
first failure remaining jobs are killed, the failing section is named with
its header and log, and the gate exits with that section's code. With
several broken sections parallel reports the first OBSERVED failure,
serial the first in file order; rerun serial or GATE_ONLY=<id> to isolate.

Hard-cap interaction (mineplex, Ben 2026-12-22): ONE compile job, pause
load>4, resume load<3, desktop first. Proof runs used GATE_JOBS=1 and
TRT_JOBS=1 (pool width 1 = capped). The runner additionally caps the
foundation precompile fan-out (TRT_JOBS) to the pool width and will not
launch a new job while 1-minute load > GATE_LOAD_PAUSE (default 4) until
it falls below GATE_LOAD_RESUME (default 3); set either to 0 to disable.
Width > 1 is for boxes without the cap. One gate per worktree still
stands: sections share tests/out/ by design.

Env: GATE_JOBS, GATE_LIST/--list, GATE_ONLY=<substr>, GATE_SKIP=<substr>
(comma lists; either makes the run PARTIAL, never a green by itself),
GATE_VERBOSE=1 (dump each log as its job finishes).
"""
import os, re, signal, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(ROOT, "tools", "build-test.sh")
OUT = os.path.join(ROOT, "tests", "out")
LOGDIR = os.path.join(OUT, "gate-logs")
SECDIR = os.path.join(OUT, "gate-sections")

FOUNDATION = ["0a.", "0.", "1.", "2.", "5. THE"]
EXCLUSIVE = ["6b.", "6c.", "8b. WASAPI", "12.", "40.", "41.", "41a.", "41a2.",
             "41b.", "45.", "46.", "57."]
# Sequential chains (true read-after-write deps), by header prefix.
CHAINS = [["10. the engine", "8b. STAGE 7"],
          ["11c.", "11d."],
          ["13.", "16e.", "16f."],
          ["14.", "64. Wine audio"]]
# Colliding tests/out writes renamed in the generated copy of the LATER
# writer only: (header prefix, old, new). Import-lib file names do not
# affect guest imports (DLL name comes from the .def LIBRARY line).
RENAMES = [("9. the registry", "advapi32.lib", "advapi32_reg.lib"),
           ("9. the registry", "$out/drive_c", "$out/drive_c_reg"),
           ("36.", "dxgi.lib", "dxgi_gfx.lib"),
           ("15.", "gdi32.lib", "gdi32_ddraw.lib"),
           ("31.", "gdi32.lib", "gdi32_gl.lib"),
           ("64. Wine audio", "ole32.lib", "ole32_wa.lib"),
           ("64. Wine audio", "winmm.lib", "winmm_wa.lib"),
           ("33.", "wx_miniz", "wx33_miniz")]

WRITE_PATS = [r'-o\s+"\$out/([^"]+)"', r'/[Oo][Uu][Tt]:"\$out/([^"]+)"',
              r'>\s*"?\$out/([A-Za-z0-9_./-]+)',
              r'rm\s+-\w+\s+"\$out/([^"]+)"',
              r'mkdir\s+-p\s+"\$out/([^"]+)"', r'tee\s+"\$out/([^"]+)"']


class Section:
    def __init__(self, idx, line, header, body):
        self.idx, self.line, self.header, self.body = idx, line, header, body
        slug = re.sub(r'[^A-Za-z0-9]+', '_', header).strip('_')[:48]
        self.id = f"s{idx:03d}_{slug}"
        self.phase = "pool"

    def writes(self, body=None):
        body = self.body if body is None else body
        found = set()
        for p in WRITE_PATS:
            found.update(re.findall(p, body))
        if 'DRIEC="$out/' in body:
            found.add(re.search(r'DRIEC="\$out/([^"]+)"', body).group(1))
        return found

    def mentions(self):
        return set(re.findall(r'\$out/([A-Za-z0-9_.-]+)', self.body))


def parse(text):
    lines = text.splitlines()
    secs, cur = [], None
    for i, l in enumerate(lines, 1):
        if l.startswith("# --- ") and i > 20:  # skip toolchain header
            cur = Section(len(secs), i, l[6:].strip(" -"), [])
            secs.append(cur)
        elif cur is not None:
            cur.body.append(l)
    for s in secs:
        s.body = "\n".join(s.body) + "\n"
    return secs


def find(secs, prefix):
    hits = [s for s in secs if s.header.startswith(prefix)]
    if len(hits) != 1:
        raise SystemExit(f"gate-parallel: section map stale: prefix "
                         f"{prefix!r} matches {len(hits)} sections; "
                         f"run the serial gate and update the map")
    return hits[0]


def build_plan(secs):
    foundation = [find(secs, p) for p in FOUNDATION]
    for s in foundation:
        s.phase = "foundation"
    exclusive = []
    for p in EXCLUSIVE:
        s = find(secs, p)
        if s.phase == "pool":
            s.phase = "exclusive"
            exclusive.append(s)
    exclusive.sort(key=lambda s: s.idx)
    # Renamed bodies (generated copies only).
    bodies = {s.idx: s.body for s in secs}
    for prefix, old, new in RENAMES:
        s = find(secs, prefix)
        if old not in bodies[s.idx]:
            raise SystemExit(f"gate-parallel: rename target {old!r} not in "
                             f"section {s.id}; run serial, update the map")
        bodies[s.idx] = bodies[s.idx].replace(old, new)
    # Chains among pool sections.
    chained, jobs = set(), []
    for chain in CHAINS:
        members = [find(secs, p) for p in chain]
        for s in members:
            if s.phase != "pool" or s.idx in chained:
                raise SystemExit(f"gate-parallel: chain member {s.id} not "
                                 f"an unchained pool section; run serial")
            chained.add(s.idx)
        jobs.append(members)
    jobs += [[s] for s in secs if s.phase == "pool" and s.idx not in chained]
    jobs.sort(key=lambda j: j[0].idx)
    # Fail-closed audit on renamed bodies.
    writers, mentions = {}, {}
    for s in secs:
        for f in s.writes(bodies[s.idx]):
            writers.setdefault(f, set()).add(s.idx)
        mentions[s.idx] = set(re.findall(r'\$out/([A-Za-z0-9_.-]+)',
                                         bodies[s.idx]))
    job_of = {}
    for ji, job in enumerate(jobs):
        for s in job:
            job_of[s.idx] = ji
    problems = []
    for f, ws in sorted(writers.items()):
        if len(ws) > 1:
            phases = {secs[i].phase for i in ws}
            if phases == {"pool"} and len({job_of[i] for i in ws}) > 1:
                problems.append(f"write collision {f}: "
                                + ", ".join(secs[i].id for i in sorted(ws)))
            elif "pool" in phases and phases != {"pool"}:
                problems.append(f"write collision {f} across phases: "
                                + ", ".join(secs[i].id for i in sorted(ws)))
        readers = {i for i in range(len(secs))
                   if f in mentions[i]} - ws
        for r in readers:
            for w in ws:
                if secs[w].phase == "foundation":
                    continue
                if secs[r].phase == "exclusive" and secs[w].phase == "pool":
                    continue  # pool finishes before exclusive starts
                if (secs[r].phase == secs[w].phase == "pool"
                        and job_of[r] == job_of[w]
                        and secs[w].idx < secs[r].idx):
                    continue  # same chain, writer first
                problems.append(f"read-after-write {f}: {secs[w].id} -> "
                                f"{secs[r].id} not covered by map")
    if problems:
        raise SystemExit("gate-parallel: section map does not cover:\n  "
                         + "\n  ".join(problems)
                         + "\nrun the serial gate and update the map")
    return foundation, jobs, exclusive, bodies


PRELUDE = """#!/usr/bin/env bash
set -euo pipefail
cd "{root}"
here="{root}"
out=tests/out
mkdir -p "$out"
LLVM_BIN="/usr/lib/llvm-19/bin"
CLANG="$LLVM_BIN/clang"
LLD_LINK="$HOME/.local/bin/lld-link"
LLVM_DLLTOOL="$LLVM_BIN/llvm-dlltool"
[[ -x "$CLANG" ]] || CLANG="$HOME/.local/bin/clang-19"
[[ -x "$CLANG" ]] || {{ echo "ERROR: clang 19 not found" >&2; exit 1; }}
objdir="$out/trt_objs"
"""


def load1():
    return os.getloadavg()[0]


def launch_gate():
    pause = float(os.environ.get("GATE_LOAD_PAUSE", "4"))
    resume = float(os.environ.get("GATE_LOAD_RESUME", "3"))
    if pause <= 0 or resume <= 0 or load1() <= pause:
        return
    print(f"gate-parallel: load {load1():.2f} > {pause}, holding new "
          f"jobs until load < {resume}", flush=True)
    while load1() >= resume:
        time.sleep(5)
    print(f"gate-parallel: load {load1():.2f}, resuming", flush=True)


class Runner:
    def __init__(self, bodies, width):
        self.bodies, self.width = bodies, width
        self.failed = None  # (section, rc)
        self.passed = 0
        self.running = {}   # pid -> Popen
        os.makedirs(LOGDIR, exist_ok=True)
        os.makedirs(SECDIR, exist_ok=True)

    def run_section(self, s):
        path = os.path.join(SECDIR, s.id + ".sh")
        with open(path, "w") as fh:
            fh.write(PRELUDE.format(root=ROOT))
            fh.write(f"# --- {s.header}\n")
            fh.write(self.bodies[s.idx])
        log = os.path.join(LOGDIR, s.id + ".log")
        t0 = time.time()
        with open(log, "w") as lf:
            lf.write(f"# {s.id} line {s.line}: {s.header}\n")
            lf.flush()
            p = subprocess.Popen(["bash", path], cwd=ROOT, stdout=lf,
                                 stderr=subprocess.STDOUT,
                                 start_new_session=True)
            self.running[p.pid] = p
            rc = p.wait()
            self.running.pop(p.pid, None)
        dt = time.time() - t0
        if rc == 0:
            self.passed += 1
            print(f"gate-parallel: PASS {s.id} ({dt:.0f}s)", flush=True)
            if os.environ.get("GATE_VERBOSE"):
                print(open(log).read(), flush=True)
        else:
            print(f"gate-parallel: FAIL {s.id} rc={rc} ({dt:.0f}s) "
                  f"header: {s.header}", flush=True)
            if self.failed is None:
                self.failed = (s, rc)
        return rc

    def run_job(self, job):
        for s in job:
            if self.failed:
                return 1
            launch_gate()
            rc = self.run_section(s)
            if rc != 0:
                return rc
        return 0

    def kill_running(self):
        for p in list(self.running.values()):
            try:
                os.killpg(p.pid, signal.SIGTERM)
            except (ProcessLookupError, PermissionError):
                pass
        deadline = time.time() + 10
        for p in list(self.running.values()):
            try:
                p.wait(timeout=max(0.1, deadline - time.time()))
            except subprocess.TimeoutExpired:
                try:
                    os.killpg(p.pid, signal.SIGKILL)
                except (ProcessLookupError, PermissionError):
                    pass


def main(argv):
    secs = parse(open(SCRIPT).read())
    foundation, jobs, exclusive, bodies = build_plan(secs)
    width = int(os.environ.get("GATE_JOBS", "0")) or max(
        1, min(os.cpu_count() or 1, int((os.cpu_count() or 1) - load1()) + 1))
    only = [x for x in os.environ.get("GATE_ONLY", "").split(",") if x]
    skip = [x for x in os.environ.get("GATE_SKIP", "").split(",") if x]
    partial = bool(only or skip)
    def keep(s):
        if only and not any(o in s.id or o in s.header for o in only):
            return False
        if skip and any(o in s.id or o in s.header for o in skip):
            return False
        return True
    if "--list" in argv or os.environ.get("GATE_LIST"):
        print(f"sections={len(secs)} foundation={len(foundation)} "
              f"pool_sections={sum(len(j) for j in jobs)} pool_jobs={len(jobs)} "
              f"exclusive={len(exclusive)} width={width} load1={load1():.2f}")
        for s in foundation:
            print(f"foundation {s.id} {s.header[:70]}")
        for job in jobs:
            print("pool " + " -> ".join(s.id for s in job))
        for s in exclusive:
            print(f"exclusive {s.id} {s.header[:70]}")
        return 0
    # Cap foundation precompile fan-out to pool width.
    trt = int(os.environ.get("TRT_JOBS", "4"))
    os.environ["TRT_JOBS"] = str(max(1, min(trt, width)))
    print(f"gate-parallel: {len(secs)} sections, width={width}, "
          f"TRT_JOBS={os.environ['TRT_JOBS']}, load1={load1():.2f}"
          + (" PARTIAL gate (GATE_ONLY/GATE_SKIP) -- not a green by itself"
             if partial else ""), flush=True)
    r = Runner(bodies, width)
    t0 = time.time()
    for s in foundation:  # foundation always runs (split-gate rule)
        launch_gate()
        if r.run_section(s) != 0:
            break
    if not r.failed:
        pool_jobs = [[s for s in job if keep(s)] for job in jobs]
        pool_jobs = [j for j in pool_jobs if j]
        if width == 1:
            for job in pool_jobs:
                if r.failed:
                    break
                r.run_job(job)
        else:
            with ThreadPoolExecutor(max_workers=width) as ex:
                futs = [ex.submit(r.run_job, job) for job in pool_jobs]
                for f in futs:
                    f.result()
                    if r.failed:
                        r.kill_running()
    if not r.failed:
        for s in exclusive:
            if keep(s):
                launch_gate()
                if r.run_section(s) != 0:
                    break
    wall = time.time() - t0
    if r.failed:
        s, rc = r.failed
        log = os.path.join(LOGDIR, s.id + ".log")
        print(f"\nGATE PARALLEL FAIL section={s.id} rc={rc} "
              f"line={s.line} header: {s.header}\nlog: {log}\n"
              f"--- failing log tail ---\n"
              + "\n".join(open(log).read().splitlines()[-60:]), flush=True)
        return rc if rc > 0 else 1
    print(f"gate-parallel: {'PARTIAL ' if partial else ''}ALL PASS "
          f"({r.passed} sections, width={width}, {wall:.0f}s)", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))

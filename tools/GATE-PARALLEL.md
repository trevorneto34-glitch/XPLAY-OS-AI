# Gate parallelization (tools/build-test.sh) — Wave L rewrite

2026-12-22. Port of `fix/gate-parallel-2026-12-22` (c7cee0a, stub-tested
only, 156 commits stale, build-test.sh changed 38x since its base) onto
master 05f4423. The stale script was NOT merged; the runner was rewritten
against the current 1887-line / 140-section script.

**Serial stays the definition of green.** Default `tools/build-test.sh`
is byte-for-byte the old behavior. `GATE_PARALLEL=1 tools/build-test.sh`
execs `tools/gate_parallel.py`, which parses the current script into its
`# --- N.` sections (no section bodies are copied into the runner, so the
map cannot drift from the bodies) and runs:

- **Foundation, serial**: 0a, 0, 1, 2, 5 — `libtrt.a`, guest PEs,
  `kernel32.lib`/`user32.lib`/`guest_game.exe` later sections read.
- **Pool**: all other sections, up to `GATE_JOBS` jobs at once, each
  section a generated script (preamble vars + verbatim body) logging to
  `tests/out/gate-logs/<id>.log`. True dependencies run as sequential
  chains in one job: 10→8b-SEH (`guest_engine.exe`), 11c→11d
  (`test_steamworks_full`), 13→16e/16f (`d3d9.lib`), 14→64-Wine-audio
  (`dsound.lib`). Write-write collisions are renamed in the generated
  copy of the later writer only: `advapi32_reg.lib` + `drive_c_reg/`
  (9-registry), `dxgi_gfx.lib` (36), `gdi32_ddraw.lib` (15),
  `gdi32_gl.lib` (31), `ole32_wa.lib`/`winmm_wa.lib` (64),
  `wx33_miniz*.o` (33). Import-lib names don't affect guest imports
  (DLL name comes from the .def `LIBRARY` line).
- **Exclusive, serial after pool**: 6b/6c corpus execution, 8b WASAPI,
  12 winmm, 57 timers (pacing), 40/41/41a/41a2/41b memory/governor,
  45/46 Mono/FNA (shared `third_party/*/out` stack builds, xvfb).

**Fail-closed**: before running anything the runner audits the parsed
script; a missing chain/rename target, a new write collision, or a
read-after-write the map doesn't cover makes it refuse and tell you to
run serial. Adding a section that collides therefore breaks parallel
loudly, never silently races.

**Semantics**: exit 0 iff every section passes. First failure kills the
remaining jobs (own process groups), prints
`GATE PARALLEL FAIL section=<id> rc=<n> header: ...` plus the log tail,
and exits with that section's code. With several broken sections,
parallel reports the first *observed* failure, serial the first in file
order — rerun serial or `GATE_ONLY=<id>` to isolate. `GATE_ONLY`/
`GATE_SKIP` (comma substrings) run a partial gate (foundation always
runs) and print PARTIAL; a partial is never a green by itself.
`--list`/`GATE_LIST=1` prints the section map and runs nothing.
One gate per worktree still stands (sections share `tests/out/`).

## Hard cap (mineplex) interaction

Ben's cap: ONE compile job, pause load>4, resume load<3, desktop first.
The Wave L proof therefore ran **pool width 1** (`GATE_JOBS=1`,
`TRT_JOBS=1`, nice19/ionice-idle, flock, external auto-pause of the
gate's own PGID) — parallel machinery proven, compiles never uncapped
on mineplex. The runner also caps the foundation precompile fan-out
(`TRT_JOBS`) to the pool width and won't launch a new job while
1-minute load > `GATE_LOAD_PAUSE` (4) until < `GATE_LOAD_RESUME` (3).
Width > 1 is for boxes without the cap (or if Ben lifts it); expected
speedup there is bounded by the exclusive tail (Mono/FNA, memory) and
the longest pool chain.

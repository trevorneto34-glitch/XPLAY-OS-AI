#!/usr/bin/env python3
"""Unit tests for tools/gate_parallel.py section parsing / plan audit.
Run: python3 tests/py_tools/test_gate_parallel.py"""
import importlib.util, os, sys
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
spec = importlib.util.spec_from_file_location(
    "gate_parallel", os.path.join(ROOT, "tools", "gate_parallel.py"))
gp = importlib.util.module_from_spec(spec); spec.loader.exec_module(gp)

# Pad past line 20 so the toolchain-header skip does not eat sections.
PAD = "\n".join("# pad" for _ in range(25)) + "\n"
SYNTH = PAD + """# --- 0a. a ---
true
# --- 0. b ---
true
# --- 1. c ---
true
# --- 2. d ---
true
# --- 5. THE e ---
true
# --- 6b. corpus ---
true
# --- 6c. corpus run ---
true
# --- 8b. WASAPI x ---
true
# --- 12. winmm ---
true
# --- 40. mem ---
true
# --- 41. gov ---
true
# --- 41a. esram ---
true
# --- 41a2. profile ---
true
# --- 41b. views ---
true
# --- 45. mono ---
true
# --- 46. fna ---
true
# --- 57. timers ---
true
# --- 10. the engine x ---
clang++ a.cpp -o "$out/guest_engine.exe"
# --- 8b. STAGE 7 seh ---
"$out/test_engine" "$out/guest_engine.exe"
# --- 11c. steam full ---
clang++ a.cpp -o "$out/test_steamworks_full"
# --- 11d. steam wave2 ---
"$out/test_steamworks_full"
# --- 13. d3d9 ---
"$LLD_LINK" /out:"$out/d3d9.lib"
# --- 16e. font ---
clang++ a.cpp "$out/d3d9.lib" -o "$out/test_font"
# --- 16f. surface ---
clang++ a.cpp "$out/d3d9.lib" -o "$out/test_surf"
# --- 14. dsound ---
"$LLD_LINK" /out:"$out/dsound.lib"
# --- 64. Wine audio x ---
clang++ a.cpp "$out/dsound.lib" -o "$out/test_wa"
"$LLD_LINK" /out:"$out/ole32.lib"
"$LLD_LINK" /out:"$out/winmm.lib"
# --- 22. ole ---
"$LLD_LINK" /out:"$out/ole32.lib"
# --- 9. the registry x ---
"$LLD_LINK" /out:"$out/advapi32.lib"
DRIEC="$out/drive_c"; rm -rf "$DRIEC"
# --- 6. realload ---
"$LLD_LINK" /out:"$out/advapi32.lib"
# --- 8. gfx ---
"$LLD_LINK" /out:"$out/dxgi.lib"
# --- 36. triangle ---
"$LLD_LINK" /out:"$out/dxgi.lib"
# --- 26. gdi ---
"$LLD_LINK" /out:"$out/gdi32.lib"
# --- 15. ddraw ---
"$LLD_LINK" /out:"$out/gdi32.lib"
# --- 31. gl ---
"$LLD_LINK" /out:"$out/gdi32.lib"
# --- 7. guestdll ---
clang -c x.c -o "$out/wx_miniz.o"
# --- 33. webxfer ---
clang -c x.c -o "$out/wx_miniz.o"
# --- 78. https ---
clang++ a.cpp "$out/libtrt.a" -o "$out/test_https"
"""

def plan(text):
    return gp.build_plan(gp.parse(text))

def expect_refusal(text, needle):
    try:
        plan(text)
    except SystemExit as e:
        assert needle in str(e), f"{needle!r} not in {e}"
        return
    raise AssertionError(f"expected refusal containing {needle!r}")

def main():
    secs = gp.parse(SYNTH)
    foundation, jobs, exclusive, bodies = plan(SYNTH)
    assert [s.header[:3] for s in foundation] == ["0a.", "0. ", "1. ", "2. ", "5. "]
    assert len(exclusive) == 12, [s.id for s in exclusive]
    pool = [s for j in jobs for s in j]
    assert len(foundation) + len(pool) + len(exclusive) == len(secs)
    chains = [[s.header.split(".")[0] for s in j] for j in jobs if len(j) > 1]
    assert ["10", "8b"] in chains and ["13", "16e", "16f"] in chains, chains
    # Renames applied to later writers only.
    by_head = {s.header: bodies[s.idx] for s in secs}
    assert "advapi32_reg.lib" in by_head["9. the registry x"]
    assert "drive_c_reg" in by_head["9. the registry x"]
    assert "dxgi_gfx.lib" in by_head["36. triangle"]
    assert "gdi32_ddraw.lib" in by_head["15. ddraw"]
    assert "gdi32_gl.lib" in by_head["31. gl"]
    assert "ole32_wa.lib" in by_head["64. Wine audio x"]
    assert "wx33_miniz.o" in by_head["33. webxfer"]
    assert "advapi32.lib" in by_head["6. realload"]
    # New unhandled collision -> refuse (fail-closed).
    bad = SYNTH + '# --- 79. new ---\nclang++ a.cpp -o "$out/test_https"\n'
    expect_refusal(bad, "write collision test_https")
    # New uncovered read-after-write -> refuse.
    bad2 = SYNTH + '# --- 79. new ---\n"$out/test_font"\n'
    expect_refusal(bad2, "read-after-write test_font")
    # Stale map (missing chain member) -> refuse.
    expect_refusal(SYNTH.replace("# --- 11d. steam wave2 ---",
                                 "# --- 11x. renamed ---"), "11d.")
    print("test_gate_parallel: ALL PASS")
    return 0

if __name__ == "__main__":
    sys.exit(main())

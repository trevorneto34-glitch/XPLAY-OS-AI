# UWP toolchain plan

## What is isolated

- The existing `.github/workflows/offline-tests.yml` remains on LLVM 19.
- `.github/workflows/uwp-toolchain-preflight.yml` is a separate, manual-only check for the UWP compiler toolchain using LLVM 22.
- The preflight pins `gianlucamazza/uwp-crossbuild` to commit `c11db254a4acd96f714a32ea7872303966894582` so the inspected upstream scripts do not silently change between runs.

## What this workflow proves

A successful run verifies that the runner can install and invoke the LLVM 22 MSVC-ABI compiler/linker tools used by the UWP toolchain, and prints the upstream dependency report.

It is **not** a UWP application build. The hosted runner does not automatically have the configured xwin Windows SDK, the expected SDK tools, a Wine prefix with MSXML6 configured, or the packaging tools. Missing items are reported as a notice rather than misrepresented as a compiler failure.

## Next requirements before a real UWP build

1. Provision the exact xwin Windows SDK layout and SDK tools expected by the pinned upstream tool.
2. Provision Wine and configure the MSXML6 override required by the upstream `makepri` step.
3. Install the remaining UWP build and packaging dependencies, including `makemsix`.
4. Run the repository's `tools/build-host.sh` only after its preflight requirements are satisfied.
5. Treat a successful host build, MSIX packaging, installation, and actual Xbox/device execution as separate verification milestones.

Do not change the LLVM 19 offline-test workflow to satisfy the UWP toolchain.

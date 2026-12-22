# UWP toolchain plan

## What is isolated

- The existing `.github/workflows/offline-tests.yml` remains on LLVM 19.
- `.github/workflows/uwp-toolchain-preflight.yml` is a separate, manual-only check for LLVM 22 and the pinned UWP cross-build scripts.
- `.github/workflows/uwp-sdk-bootstrap.yml` is a separate, manual-only SDK bootstrap check. It installs xwin 0.9.0, splats Windows SDK 10.0.22621 for x86_64, and normalizes C++/WinRT header casing.
- The upstream `gianlucamazza/uwp-crossbuild` scripts are pinned to commit `c11db254a4acd96f714a32ea7872303966894582`.

## What has been verified

The LLVM 22 preflight passed on 2026-12-22. It verified `clang-cl`, `lld-link`, and the required LLVM utilities.

That preflight also reported that Wine, xwin, winetricks, and the MSXML6 override were not present on its runner. This was an expected dependency report, not a compiler failure.

The SDK bootstrap workflow is the next isolated check. It downloads the xwin SDK layout in the temporary GitHub Actions runner; it does not yet build the XPLAY OS application or create an installable MSIX.

## Remaining requirements before a real UWP build

1. Verify the xwin SDK bootstrap workflow succeeds and the SDK headers/libraries are present.
2. Provision Wine with the 32-bit components and configure the MSXML6 override required by the upstream `makepri` step. The upstream README warns that this is a manual/fragile setup on Ubuntu 24.04.
3. Install the SDK tools via the upstream `fetch-sdk.sh` script and verify their versions/layout.
4. Provide the `uwp-crossbuild` wrapper at the path expected by `tools/build-host.sh`.
5. Provide `makemsix` and any other packaging dependencies before running `tools/release.sh`.
6. Run `tools/build-host.sh` only after its prerequisites are satisfied.
7. Treat a successful host build, MSIX packaging, installation, and actual Xbox/device execution as separate verification milestones.

Do not change the LLVM 19 offline-test workflow to satisfy the UWP toolchain.

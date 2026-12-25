# Tiramisu provenance and release integrity

Tiramisu is an original, clean-room runtime. This document records how
releases are proven to come from this repository, so users can tell an
official build from a rebranded fork. It changes no license terms:
Tiramisu stays open source under the license in `LICENSE`, and the
Wine-derived components keep their LGPL obligations (see
`THIRD_PARTY_NOTICES.md`).

## Official source

- Repository: `xanstomper/Tiramisu` on GitHub, default branch `master`.
- Official releases are published only as GitHub Releases on that
  repository, tagged `v<version>`, built from the tagged commit.
- A build that does not come from that repository and tag is not an
  official Tiramisu release, whatever it calls itself.

## Verifying a release

Each release should ship, alongside the `.msix` packages:

1. `SHA256SUMS.txt` — SHA-256 of every release asset, generated at
   packaging time from the exact files uploaded.
2. The source commit hash the packages were built from, in the release
   notes.
3. The gate result for that commit (`tools/build-test.sh` RC and the
   telemetry/conformance counts), in the release notes.

Verify with `sha256sum -c SHA256SUMS.txt` before installing. If a
checksum does not match, the file is not the published asset.

## Signed releases (planned)

Code-signing the MSIX with a publisher certificate whose subject is
recorded here, once available, will let Windows/Xbox show the real
publisher. Until then, the checksum + commit record above is the
integrity proof. Signing is about provenance, not about restricting
use: the source remains open and buildable by anyone.

## Telemetry privacy

Telemetry is opt-in. Records contain crash signatures, module/export
names, and counts — never game files, credentials, file contents, or
guest paths (leaf module names only). The private telemetry endpoint
and its data are not part of the public release; the client-side
collection code is in this repository for audit.

## Name

"Tiramisu" is the project name. Forks are welcome under the license;
please do not present a fork's builds as official Tiramisu releases.
Attribution in `README.md` and the license notices must be preserved
as the license requires.

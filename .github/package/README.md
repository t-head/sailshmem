# Native sailSHMEM distribution packages

`build-packages.yml` builds the 14 native OS/HGGCRT combinations from
`comm_pipelines` master `b0a8fc9c8b0e35e864dcb29c4a1aecae11aefdba`, independently
of the HGGCRT 13 hardware check-in. `targets.csv` maps each OS to its PCCL
Docker base image, the OS-specific HPN SDK 2.1.3, and both SAIL 2.2.1-184ee6
installers. Installers are checksum-verified on the CPU runner, then mounted
read-only into the target OS; build and test dependencies are not shipped.

On AliOS 7u2 the package build pins CMake's interpreter to the distribution's
Python 3.6 without changing yum's Python 2. The EL7 build links SDK libraries
against the same checksum-pinned `libstdc++.so.6` used to run `hgcc`, rather
than the older system library. It does not ship this CI library or embed its
path: EL7 runtime hosts need a `libstdc++.so.6` compatible with their SDK.
AliOS 8u2 and AFA3 use the signed
ALinux 3 `python38:3.8` module plus `libnl3-devel` and `systemd` to satisfy
the HPN RPM dependencies before installing the SDK. No service start is needed.

As in PCCL, the daily slot is 19:00 UTC+8; manual dispatch accepts OS and
HGGCRT filters (`all` by default). Package-related pushes to main and the
custom validation branch also build the matrix. Each successful row publishes
one GitHub Actions artifact named `sailSHMEM_hggcrt{12|13}_<os>`, retained for
14 days. OS suffixes: `ubuntu2004`, `ubuntu2204`, `ubuntu2404`, `alios7u2`,
`alios8u2`, `afa3`, `afa4`. The Docker runner is `x86-ubuntu2404-8-32`;
`RELEASE_USERNAME` / `RELEASE_TOKEN` authenticate both base-image pulls and
the internal transfer-back. Each successful package is published through
`t-head/ci-infra/.github/workflows/upload-artifact-properties.yml@main` to
`github_generic/nightly/t-head/sailshmem/comm.<ref>-<timestamp>/` as its existing
Actions zip, including the tarball and SHA-256 sidecar. Regular packages use the
`standard` edition and `for_test` uses `test`; OS, HGGCRT, run identity and the
source/SDK comment are attached as item properties. There is no nvshmem-wrapper
checkout, CUDA header conversion, or separate nvshmem package.

After the Ubuntu 24.04 / HGGCRT 13 row uploads its SDK-free `for_test`
artifact, it dispatches `sailshmem-fulltest.yml` with that artifact ID. The
fulltest workflow verifies the originating build and downloads the bundle once
to NAS for all M890P and OAM-810E/EIC hardware jobs; it does not rebuild the
package or run from an independent schedule.

Unzip the downloaded Actions artifact, run `sha256sum -c *.tar.gz.sha256`, then
extract its tarball. `sailSHMEM/` contains the native libraries (including
symlinks), headers, examples, perftests, `bin/sailshmem-info`, `envsetup.sh`,
licenses and a `BUILD-INFO` record with the checkout SHA and SDK installers.
The `nvshmem.h` compatibility header belongs to the native API; it is not a
separate package. Load the matching SAIL SDK and source `sailSHMEM/envsetup.sh`.

### HGGCRT 13 / Ubuntu 24.04 test bundle

This row uploads a second, independently downloadable artifact named
`sailSHMEM_hggcrt13_ubuntu2404_for_test`. It uses the same build as the native
release; no other row emits it. The full matrix therefore has 14 builds and
15 package artifacts. Unzip the artifact, verify the SHA-256 sidecar and unpack
its `.tar.gz`. It contains two sibling directories:

* `sailSHMEM_build/`: native libraries, headers, tools, examples, perftests and `BUILD-INFO`.
* `sailSHMEM/`: source and test scripts from the exact Git revision, plus runnable
  outputs under `build/` for source-tree test consumers. Relative links resolve
  inside the unpacked bundle; keep both directories together.

**No `PPU_SDK/`, SDK installer, or nvshmem wrapper is shipped.** On the test
host, load the matching external SDK (see `sailSHMEM_build/BUILD-INFO`), then
source `sailSHMEM_build/envsetup.sh`.

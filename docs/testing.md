# Build, tests and source archives

## CPU checks

On Linux with a C11 compiler, Make, Python 3.10+, pytest and rdma-core headers:

```sh
make -j2 all emu
make check
make check-release
```

`make all` builds the core static library and dynamic-loader object, the
real-NIC plugin and the packet marker. `make emu` builds the shared-memory
test plugin. `make check` runs:

- transport-core: three C test executables for concurrent window arithmetic, abort/progress
  callbacks, emulated verbs and barrier-controlled executor/mapping lifetimes,
  plus seven Python discovery/topology tests, including what the topology parser
  refuses and accepts.
- net-sircl: Python tests, including multiprocess transfer, window, lane,
  teardown, peer-loss, deadline, stray-connection and deep-window tests, peers that
  are late rather than lost, strict settings, fixed topology expectations and
  the real-NIC library's v7–v12 export check, ABI layout calls, route/ACK
  capacity oracle, oldest-first credit, partial completions and profiling checks. That export check needs rdma-core
  headers and `nm`; CI installs both.
- fabric-tool: standalone pytest cases for topology, plans, facts, exact
  command forms, marker ownership/digest and log-parent refusals, boot previews
  and mocked boot operations. Security tests use synthetic host observations
  and local Bash checks without privileged host changes. No external
  checkout or full-network simulator is used. These do not exercise real
  apply/verify/remove across hosts or restoration after an actual reboot.
- Topology conformance: the plugin's C parser and fabric-tool's Python parser
  read one corpus of topology files and must agree on which are valid, on the
  cables and on every lane.
- Release contracts: shipped C/C++/header hashes, example routes, embedded core
  identity, and archive reproducibility/completeness, extracted-source privacy scanning and
  complete distributed C/C++/header inventory. The archive test creates
  an untracked file under docs and checks that the archive still contains
  exactly `git ls-files`. This test skips in an extracted archive without Git
  metadata; the other three release tests run there.

External-project comparison, adapter and host-simulator tests are not shipped.
CPU checks establish neither hardware qualification nor performance.

## Single-GPU NCCL emulation

`make check-e2e` requires CUDA-enabled PyTorch, a CUDA GPU and runtime NCCL
2.28.9, 2.31.2 or 2.32.3. Set `PYTHON` to the desired interpreter; if needed, set `LD_PRELOAD`
to a compatible unpatched NCCL library. The test queries the loaded runtime.

```sh
make check-e2e PYTHON=python3
make check-e2e-if-available PYTHON=python3
```

The first command fails if prerequisites are absent. The second prints `SKIP`
and exits zero for absent prerequisites; once available, test failures fail
the command. Two ranks share GPU 0 with P2P and NCCL shared-memory transport
disabled, forcing NCCL traffic through the emulated network plugin. Plain
and windowed/two-lane modes each verify all-reduce, all-gather and broadcast
at six sizes from 8 KiB to 64 MiB, plus 20 CUDA-graph replays at 64 KiB.
Graphs are released before process-group destruction. Each rank must select
sircl, report seven exact-result lines and exit successfully.

The launcher restricts CPU-staged emulation to LL and Simple. LL128 relies on
128-byte data/flag visibility that ordinary CPU copies do not guarantee; it
is not qualified by a passing run. A request that enables LL128 is rejected
before ranks start. `--allow-ll128` is an explicit diagnostic opt-in for the
launcher, including its Socket control; it may produce incorrect results.
This policy affects emulation subprocesses only. The production RDMA plugin's
tuner and the process-wide environment are unchanged.

Logs and JSON summaries go under `test-results/`, which Git ignores and
`make package` excludes. Logs contain this machine's host name; check them
before sharing. The emulator moves bytes in shared memory and models no NIC,
cable, physical relay queue or loss recovery.

## Native GPU backend

`net-sircl/tests/emulation/nccl_compat_e2e.cc` is an optional C++ backend
using public CUDA/NCCL APIs. Compile it with a C++ compiler and CUDA and NCCL
development headers/libraries, then pass its executable to
`net-sircl/tests/emulation/nccl_e2e.py --launch --native EXECUTABLE --plugin
ABSOLUTE_PLUGIN_PATH --out OUTPUT_DIRECTORY`. Add `--windowed` for relayed
credit emulation. `NET_SIRCL_TEST_LARGE_GRAPHS=1` adds 20 graph replays at each
size from 8 to 256 MiB, both in and out of place, with changing inputs and
exact checks; use `--timeout 900`. This backend is not required on CPU CI.

## CI

The GitHub Actions workflow runs two jobs:

1. `native` on `ubuntu-24.04` and `ubuntu-24.04-arm`:
   - Install build-essential, Python 3, pytest and libibverbs-dev.
   - Run `make -j2 all emu` and `make check check-release`.
   - Run `make check-e2e-if-available`; public CPU runners normally report an
     explicit prerequisite skip rather than running NCCL.
   - Build the source archive, extract it (verifying the versioned root
     directory `net-sircl-0.1.3/` and executable `fabric-tool/fabric-tool`),
     scan it for private data, build all components and emulation, and rerun
     `make check`. Only the Git-index archive test skips there.
   - Stage `make install` (verifying `libexec/fabric-tool/fabric-tool-marker`)
     and run the installed `fabric-tool` on the path-of-four example as an
     offline JSON plan.
2. `sanitizers` (`ASan + UBSan`) on `ubuntu-24.04`:
   - Run `transport-core` and `net-sircl` checks and build `fabric-tool-marker`
     with `-fsanitize=address,undefined -fno-omit-frame-pointer`.

CI does not access Sparks, run physical relay tests, install a boot unit on a
host or establish performance. See the [hardware procedure](../fabric-tool/HARDWARE-TEST-PLAN.md).

## Source archives and privacy

```sh
make package
python3 scripts/check_release_safety.py .
# For an extracted source archive without Git metadata:
python3 scripts/check_release_safety.py --tree EXTRACTED_DIRECTORY
```

The archive is `dist/net-sircl-0.1.3.tar.gz`, built from `git ls-files` in
this repository under a versioned root directory (`net-sircl-0.1.3/`), using
current tracked-file bytes, fixed timestamps and ownership, and normalized
modes (`0755` for tracked executables such as `fabric-tool/fabric-tool`, `0644`
for regular files). Stage added or deleted files before packaging; a release
should be built from a clean commit. Untracked files cannot ship. A tracked
generated/private path, missing file or symlink makes packaging fail. Extraction
needs no Git checkout to build or test; repackaging requires a checkout.

The scanner rejects default Spark host names (`spark-` plus four characters),
IPv4 addresses outside documentation/loopback ranges, user-home paths and
credential-like strings. It reports locations and rule names without matched
values. `--site-values FILE` adds literal host names or addresses, one per line;
keep the file untracked (`scripts/config/site-values.txt` is ignored and
excluded). The scanner checks Git-tracked text by default. `--tree` enumerates confined
regular files without Git metadata and refuses symbolic links. A tree with no
files to inspect is an error, not a clean result, and a file containing NUL
bytes is scanned like any other. CI scans the
extracted archive before building it, using the same rules.

## Source identity

The startup line `net-sircl transport-core 0.1.2 ABI 1 source <sha256>` contains
a digest of transport-core's C sources, headers, Python tools and VERSION.
It is not a compiled-library checksum. Removing Python adaptation tools and
changing packaging or the component version changes this digest.
[SOURCE.json](../SOURCE.json) separates distributed source checksums, upstream provenance
and immutable historical 0.1.0 measured hashes. They do not qualify this binary.
See [retained compatibility code](transport-core.md#retained-compatibility-code).

## Hardening regression checks

`make check-teardown` runs a four-rank path through PyTorch, with a 15-second
bound on destruction after releasing graphs. The optional
`scripts/check_teardown.py --negative-controls` reproduces retained-graph waits
with both sircl and NCCL Socket. `make check-channels` checks automatic path/cycle
limits, the direct-pair stock-tuner control, overrides and tuner disablement.
Use the site's GPU reservation for these commands.

[Compatibility](compatibility.md) documents the native runtime matrix and its
reproducer. CPU fault injection covers silent peers (waited for by default,
failed at the optional peer-wait bound), lost completion delivery, sticky errors
that hang the connection up, and bounded close. Fabric tests cover missing forwarding rules,
lost `in_hw`, unreachable relays and verify blockers without contacting a host.

The distributed source inventory is regenerated with
`python3 scripts/update_source_manifest.py`. Its test checks both hashes and
completeness, including `fabric-tool/mesh_marker.c`, private implementation
modules and C test harnesses. Updating hashes does not establish hardware
qualification; see [qualification evidence](qualification.md).

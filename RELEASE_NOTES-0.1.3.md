# net-sircl 0.1.3

Status: **research-only**. Release `0.1.3` (`fe6634c`, wire version **6**) has
been qualified on a **4-Spark DGX Spark (GB10) ring** with stock PyTorch
`2.14.1+cu132` and stock NVIDIA NCCL `2.30.7+cuda13.3` (direct and 1-hop
hardware-relayed collectives, multi-collective CUDA graphs, multi-communicator
split/teardown stress, accept stray-probe resilience, read-only `fabric-tool`
checks, and 16-function ConnectX-7 AArch64 `fabric-tool-marker` smoke).
Plugin and `fabric-tool` versions are `0.1.3`; bundled `transport-core` is
`0.1.2`, ABI `1`, with source identity
`ce10f308db0d632f5a22b299edc2d7d60a4ebd3ab173dbde26b3ac807221d13d`. The network
library exports ext-net v7–v12 and tuner v4. Wire version remains **6** and the
wire structures are unchanged (`_Static_assert`-checked); every host of a job
must run the same build.

Qualification on `0.1.3` (`fe6634c`) is bounded to that 4-Spark GB10 ring
(two ConnectX-7 functions per physical port). **8-Spark rings, 4-Spark
open-ended paths, single-function-per-port layouts, mutating `fabric-tool`
apply/boot/reboot recovery, and the broader framework matrix were not re-run in
this pass**; see [qualification scope](#qualification-scope-and-remaining-checks)
and the [qualification table](docs/qualification.md).

0.1.3 contains everything merged after the `v0.1.2` tag, in four steps:

1. **Resource ownership and recovery** (merged 2026-10 as `#3`): `fabric-tool`
   keeps resolved interface bindings and resource ownership across planning,
   apply, restoration and removal, and a local timer restores missing relay
   state after carrier resets; the transport uses a shared validated admission
   plan with explicit registration and request lifetimes; CPU-staged emulation
   selects LL/Simple and rejects unsafe LL128 requests. Revisions of this work
   ran on hardware, and they are tagged: `validation/2026-10-23-transport`,
   `validation/2026-10-23-resource-ownership`, `validation/2026-10-23-recovery`
   and `validation/2026-10-23-installer-coordination` (the last is later than
   the revision that ran). Their records are the
   [transport validation](docs/dgx-spark-validation.md), the
   [recovery validation](docs/recovery-validation.md) and the
   [qualification table](docs/qualification.md).
2. **Review fixes** (merged as `#4`): separates transport deadlines from waits
   for the peer application, validates all settings fail-closed, parses topology
   files strictly with shared C/Python conformance, drops stray listener
   connections, and hardens `fabric-tool` reads and ownership records.
3. **Single-function-per-port topologies** (merged as `#6`): `port0` and `port1`
   in topology files now accept one RDMA function per physical port (two HCAs
   per host) in addition to the default two-function-per-port layout, while
   preserving `transport-core` ABI `1` and wire version `6`. CPU/emulation-tested
   only; not yet qualified on physical hardware.
4. **P0/P1 hardening and dead-code removal** (merged as `#7`, `fe6634c`): fixes
   5 P0 and 8 P1 findings across `transport-core`, `net-sircl`, `fabric-tool`,
   packaging and CI, removes the unused `transport-core/src/fabric.c` and
   `transport-core/include/sircl_fabric.h` files, and adds an `ASan + UBSan` CI
   lane.

## Behaviour that changes for users

- **A rank that is late is waited for.** `NET_SIRCL_REQUEST_TIMEOUT_MS` now
  bounds only this host's own transport progress (a send from its
  clear-to-send to completion, and a receive's clear-to-send post). Waiting
  for the peer application to post its matching request has no deadline by
  default, as with NCCL's own transports; before, a rank more than 60 seconds
  late to a collective failed the job. `NET_SIRCL_PEER_WAIT_TIMEOUT_MS` adds
  an optional bound. A failed connection now shuts its socket down, so the
  peer's requests on it fail promptly.
  See [deadlines](docs/configuration.md#deadlines).
- **Settings fail closed.** `NET_SIRCL_CHUNK`, `NET_SIRCL_SPEED_MBPS`,
  `NET_SIRCL_TC`, `NET_SIRCL_RELAXED_ORDERING`, `NET_SIRCL_ROUTE_CHECK` and
  `NET_SIRCL_GID_INDEX` are validated like the other settings: an empty,
  malformed or out-of-range value fails initialization instead of selecting
  the default or being truncated. `NET_SIRCL_OOB_ADDR` must be an IPv4 address
  when set; when no address is found the plugin warns that it advertises
  127.0.0.1.
- **Topology files are read strictly, and identically by the plugin and
  fabric-tool.** A `cabling` line is required; extra words, a `port0`/`port1`
  line without one or two names (or with different counts on the two ports),
  over-long names, invalid host or device characters, `relay_budget` outside
  `65536..393216` bytes, more than 64 hosts, a host without a cable and cables
  that do not join every host are refused with a message, where the plugin used
  to guess, truncate or continue without routes. Arbitrary line lengths are
  supported via `getline()` so 64 long host names on one line parse identically
  in C and Python. A two-host `cabling ring` is one cable for both tools
  (`fabric-tool` used to read two); write a double-cabled pair with
  `cabling explicit`.
- **Single-function-per-port topologies (two-HCA hosts).** `port0` and `port1`
  may name one RDMA device per physical port instead of two, as shown in
  [examples/ring4-two-hca.topology](examples/ring4-two-hca.topology).
  `net-sircl` handles 1-lane routes from topologies and `NET_SIRCL_ROUTES`,
  and `fabric-tool` binds, plans and verifies 1-function or 2-function
  fabrics (defaulting single-function paths to same-function relay egress).
- **Stray connections no longer block or fail communicator setup (P0-3).** The
  listener binds the advertised address, accepts up to 32 concurrent
  non-blocking handshakes (`LISTEN_PENDING_MAX`) using an explicit
  non-blocking send/recv state machine (`P_SEND_META`/`P_WAIT_META`/
  `P_SEND_READY`/`P_WAIT_READY`), enables `SO_KEEPALIVE` on OOB sockets, and
  drops probes that close early, send invalid metadata or stall — preventing a
  silent TCP probe from head-of-line blocking legitimate peers.
- **Scoped relay-window recovery and refcounted finalization (P0-4).** Drained
  relay and direct windows clear stale error/abandoned state on fresh
  communicator initialization rather than permanently poisoning subsequent
  communicators in the process. `sircl_finalize` tracks per-init contexts and
  defers global PD/device/mutex teardown while communicators or listeners remain
  active.
- **`fabric-tool`**
  - Only processes run by root count as markers (`pgrep -U 0 -u 0`), and
    `marker_stop` only signals root-owned marker processes, so a non-root
    process that merely carries the marker's name cannot stand in for or be
    signalled as one.
  - A missing tool or a failed read on a host — including `tc -j qdisc show`
    and `tc -j filter show ... ingress` when an ingress qdisc is present — is a
    problem that blocks `apply`/`remove` and fails `verify`, instead of reading
    as "nothing installed" (P1-5).
  - `verify` rejects lane `ip route get` answers that route through an
    unexpected gateway (`via`) or wrong local source IPv4 address (`src`);
    `status` and `install-marker` now accept `--facts` (P1-5).
  - `install-boot` validates `--tool` against non-normalized and
    shared-writable paths (`/tmp`, `/var/tmp`, `/dev/shm`), enforces
    `root:root` non-group/other-writable directory/file ownership (`0755`
    directories/executables, `0644` files), and writes systemd units and input
    files atomically (P0-2).
  - `fabric-tool-marker` monitors `ibv_context->async_fd` via `poll()` for
    `IBV_EVENT_DEVICE_FATAL` and `IBV_EVENT_PORT_ERR` (exiting cleanly so the
    reconciliation timer can restore state), escapes JSON strings, and is
    installed by `make install` under `libexec/fabric-tool/` (P0-1, P1-1).
  - The ownership record's layout name is derived from the topology's content,
    not its file name, so a workstation and the boot unit agree. Each host
    shows one pending record write the first time.
  - `cabling explicit` in any order or port pairing can be planned.
  - `apply --boot` no longer stops marker processes the plan does not name.
  - `install-boot` starts the reconcile timer even when its immediate apply
    fails; `remove-boot` can be run twice; ingress qdiscs added by a run that
    failed later stay recorded as owned.
  - `remove` refuses a host whose interfaces have other names unless `--facts`
    is given, and a host whose record names a different marker executable
    unless `--marker` names it. `verify --adopt` is rejected (it never did
    anything).

## Hardening and internal fixes (`#4`, `#7`)

- **AArch64 alignment UB fixed in `fabric-tool/mesh_marker.c` (P0-1).**
  Modify-header action words are copied via `memcpy` into an aligned
  `uint64_t` instead of casting `uint32_t words[2]` to `uint64_t *`, and the
  marker builds with `-std=c11 -Wall -Wextra -Werror`.
- **Shared-memory emulator lock-order inversion and overflow fixed (P0-5).**
  `transport-core/src/shm_verbs.c` resolves an AB-BA lock-order inversion
  between `fab_lock` and the local mutex and hardens emulator accounting.
- **DSO symbol visibility and ELF hardening (P1-1).** `libnccl-net-sircl.so`
  compiles with `-fvisibility=hidden`, full RELRO (`-Wl,-z,relro,-z,now`), an
  explicit `SONAME`, and linker version script `net-sircl/net_sircl.map`
  exporting only the 10 public ABI and release-identity symbols
  (`ncclNetPlugin_v7`–`v12`, `ncclTunerPlugin_v4`, `net_sircl_release`,
  `net_sircl_core_release`, `net_sircl_core_source`).
- **Concurrency, MR bounds and profile output safety (P1-2).** `logger` and
  `profile_enabled` use acquire/release atomics; `nic_addr_checked` verifies
  every send/recv buffer range lies within its registered MR; profile snapshots
  are created with `O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC` and unlinked on
  write/rename failure.
- **Data-path and sysfs portability edge cases (P1-3, P1-4).** QP creation
  (`sircl_core_create_rc_qp_ex`) records the NIC-granted `max_inline_data` and
  falls back to registered control-buffer writes when `< 4` bytes; MR
  registration falls back cleanly without `IBV_ACCESS_RELAXED_ORDERING` on
  `EOPNOTSUPP`/`EINVAL`/`ENOTSUP`; direct window-table exhaustion logs an
  explicit warning; device discovery resolves netdev names via GID-indexed
  sysfs (`sircl_core_sysfs_gid_netdev`) with fallback to legacy lookup.
- **Dead code removed (P1-8).** Removed unused `transport-core/src/fabric.c`
  and `transport-core/include/sircl_fabric.h` (including the uncalled
  `sircl_protocol_*` declarations) and updated `SOURCE.json` and
  [docs/transport-core.md](docs/transport-core.md).
- **Reproducible packaging and CI sanitizers (P1-7).**
  `transport-core/tools/package.py` preserves tracked executable modes (`0755`
  on `fabric-tool/fabric-tool`, `0644` on regular files) and places archive
  members under a versioned root directory (`net-sircl-0.1.3/`). CI adds an
  `ASan + UBSan` job covering `transport-core`, `net-sircl` and
  `fabric-tool-marker`.
- **Additional `#4` transport fixes:**
  - Equally short lanes on an even ring cabled with `explicit` now follow the
    cables at the higher position instead of assuming port 1.
  - A direct peer capped with `NET_SIRCL_WINDOWS` above about 64 MiB no longer
    overflows the QP send queue; payload writes stop short and resume as
    completions arrive.
  - A forked child (such as a data-loader worker) no longer keeps the
    one-plugin-per-host claim alive after its parent finalizes or exits.
  - A connect toward a position with no topology route logs why.
  - The plugin build prefers the bundled `transport-core` over a sibling
    directory of the same name.
  - The release scanner fails on an empty or missing tree and scans files that
    contain NUL bytes.

## Tests added

Peers that are late rather than lost, concurrent stray connections and
non-blocking accept handshakes, multi-communicator finalize deferral and
drained relay-window recovery, `shm_verbs` lock-order stress, deep windows
exceeding the send queue, strict settings, fork handling, strict topology
acceptance/rejection (including single-function-per-port topologies, 64 long
host names on one line, hostname character rules and `relay_budget` bounds),
lane reciprocity on turned rings, C/Python topology conformance, 1-lane
emulated 4-rank progress, `install-boot` ownership/atomic-write checks,
`verify` gateway/source route checks, archive `+x`/versioned-root contracts,
and 64 additional `fabric-tool` cases.

## CPU and CI validation

GitHub Actions runs on `ubuntu-24.04` and `ubuntu-24.04-arm`, plus an
`ASan + UBSan` lane on `ubuntu-24.04`:

- `transport-core`: 3 C tests (`test_core`, `test_verbs`,
  `test_emulator_lifetime`) and 7 Python tests pass.
- `net-sircl`: 32 CPU/emulation tests pass.
- `fabric-tool`: 210 pytest tests pass.
- Top-level `tests/`: 20 release and topology-conformance tests pass in a Git
  checkout (19 pass and 1 Git-index archive test skips in an extracted source
  archive).
- Release-safety scanner (`scripts/check_release_safety.py`): 0 findings on
  both the repository checkout and the extracted source archive.

## Live hardware qualification (`fe6634c`, 4× DGX Spark GB10 ring)

Candidate `fe6634c7b95b6a6014088f56cde3c3e1b7984001` (`PR #7`) was qualified on
four directly cabled NVIDIA DGX Sparks (GB10, one GPU/rank per host, four
ConnectX-7 RoCE v2 functions per host / 16 functions total, Ubuntu 24.04.4 LTS,
Linux `6.17.0-1029-nvidia` aarch64, NVIDIA Driver `580.173.02`, CUDA `13.2`,
unlocked GPU clocks, ConnectX-7 `NVD0000000087` FW `28.45.4028`, MTU `4096`,
`rdma-core`/`libibverbs` `50.0-2ubuntu0.2`, GID index `3`, GCC `13.3.0`,
stock PyTorch `2.14.1+cu132`, stock NVIDIA NCCL `2.30.7+cuda13.3`):

- **Reproducible ARM64 builds & ELF hardening:** Building `make all` from a
  clean `git archive fe6634c` independently on all 4 Sparks produced
  byte-identical artifacts (`libnccl-net-sircl.so` SHA-256
  `22fbb4506ef1d65bba134a6fcaf9a3e460df73bd4afba09636a4f67378341602`,
  `fabric-tool-marker` SHA-256
  `3421f1664dd93548455f566f7f140012c8440d282f46348c751594ff2997efa3`,
  `libsircl-core.a` SHA-256
  `e8b1c3a2757d5ab8eb5c27d8dcf0d29d4e02e3f7c40c67c63b6d7ef218424b52`). `readelf`
  and `nm -D` verified Full RELRO (`GNU_RELRO` + `BIND_NOW`), non-executable
  `GNU_STACK`, `SONAME=libnccl-net-sircl.so`, exact 10-symbol export matching
  `net_sircl.map` (0 leaked internal symbols), and PIE + Full RELRO on
  `fabric-tool-marker`.
- **Native ARM64 unit suites on GB10:** `transport-core` (`3` C + `7` Python),
  `net-sircl` (`32`), `fabric-tool` (`210`), and top-level (`19`, with 1
  expected skip in an extracted archive without `.git`) all passed, with `0`
  release-safety findings across `204` scanned files.
- **Bit-exact PyTorch/NCCL collectives & P2P (`NCCL_ALGO=Ring`):** Verified
  plugin load (`sircl` v12 net plugin, `sircl` v4 tuner) and bit-exact outputs
  on all 4 ranks across every collective and size:
  - `all_reduce` (BF16, FP16, FP32; 8 KiB–256 MiB): **`23.38 GB/s`** peak bus
    bandwidth (BF16 256 MiB; FP16 `23.29 GB/s`, FP32 `23.28 GB/s`); 8 KiB
    latency **`39.89 µs`** (FP16) / **`40.47 µs`** (FP32) / **`47.50 µs`**
    (warm BF16).
  - `all_gather` (BF16 & FP32; 64 KiB–256 MiB): up to `22.09 GB/s` (BF16) /
    `22.13 GB/s` (FP32) busbw at 256 MiB.
  - `reduce_scatter` (BF16 & FP32; 64 KiB–256 MiB): up to `22.54 GB/s` (BF16) /
    `22.71 GB/s` (FP32) busbw at 256 MiB.
  - `broadcast` (BF16 & FP32; 64 KiB–256 MiB, all 4 roots verified): up to
    `23.97 GB/s` (BF16) / `24.00 GB/s` (FP32) at 256 MiB.
  - `all_to_all` (exercises 1-hop hardware relays `0↔2`, `1↔3`; BF16 & FP32;
    64 KiB–64 MiB): `25.34 µs` at 64 KiB, up to `20.00 GB/s` (BF16) /
    `19.94 GB/s` (FP32) busbw at 64 MiB.
  - P2P `send`/`recv` (BF16; 64 KiB–64 MiB): direct ring CW up to `23.65 GB/s`,
    direct ring bidirectional up to `25.21 GB/s`, opposite-host 1-hop relayed
    (`0↔2`, `1↔3`) up to `16.99 GB/s`.
  - **RDMA hardware error counters:** `Δ = 0` across all 16 ConnectX-7
    functions for `out_of_sequence`, `packet_seq_err`, `local_ack_timeout_err`
    and `implied_nak_seq_err`.
- **CUDA-graph capture, replay and teardown:** `examples/torch_teardown.py`
  passed all 8 eager BF16 sizes (`8 KiB`–`256 MiB`) + 20× `64 KiB` graph
  replays (`0.63 s` teardown). A 5-collective CUDA graph (`1 MiB` BF16
  `all_reduce`, `all_gather`, `reduce_scatter`, `broadcast`, and 1-hop relayed
  `all_to_all`) passed **25×** bit-exact replays with distinct per-iteration
  inputs (125 collective executions/rank, `1714–1756 µs` mean replay,
  `0.76–0.91 s` teardown after `graph.reset()`).
- **Multi-communicator & relayed split-teardown stress (P0-4):** 2 outer
  process runs × 6 inner cycles × 5 concurrent subgroups alongside `WORLD`
  (second 4-rank world, two 2-rank direct pairs, two 2-rank 1-hop relayed
  opposite pairs) = **60 subgroup lifecycles** plus `WORLD` destroy and
  immediate re-init passed 100% at steady `6.14–6.57 s/cycle` with zero
  relay-window poisoning and zero refcount/socket leaks (`0.58–0.71 s` `WORLD`
  teardown, `0.82–0.86 s` re-init).
- **Accept / stray-probe resilience (P0-3):** Against a live `ncclNetPlugin_v12`
  listener facing 4 simultaneous stray TCP probes (active silent hold-open
  connection, instant-close 0-byte probe, garbage 56-byte magic probe, and
  truncated 12-byte probe), the real peer connected in **`9 ms`** (`0.009 s`),
  transferred 65,536 bytes over ConnectX-7 RoCE RDMA with 0 mismatches, and
  finalized cleanly.
- **Read-only `fabric-tool` & 16-function ConnectX-7 AArch64 `mesh_marker`
  smoke (P0-1):** `fabric-tool facts` and merged 4-host `fabric-tool plan`
  (`cycle:0-1-2-3`, 16 routes, 16 `in_hw` filters, 16 markers; `8/8` lane
  destinations resolved over their lane's device) plus read-only
  `status`/`verify`/dry-run `apply` matched all 12 pre-existing live kernel
  objects and accurately reported foreign ownership and missing installed
  marker path as blockers (`rc=3`) with zero host mutations. Running
  `fabric-tool-marker` across all **16 ConnectX-7 functions** with a
  non-conflicting test destination (`--run-seconds 1`) plus `--managed` +
  `SIGTERM` graceful cleanup on all 4 hosts passed 16/16 + 4/4 with real
  `mlx5dv_create_flow` RDMA-TX creation/teardown, `async_fd` polling, exit code
  `0`, and zero alignment/SIGBUS faults.

## Qualification scope and remaining checks

The live hardware evidence above qualifies `0.1.3` (`fe6634c`) specifically on
a **4-Spark GB10 ring** (two functions per physical port) with PyTorch `2.14.1`
/ NCCL `2.30.7`. The following were **not** re-run on `0.1.3` (`fe6634c`) and
remain covered only by CPU tests or earlier tagged revisions:

- **8-Spark ring** and **4-Spark open-ended path** layouts (last qualified on
  the `2026-10-23` tagged revisions).
- **Single-function-per-port (two-HCA)** topologies
  ([examples/ring4-two-hca.topology](examples/ring4-two-hca.topology), `#6`) —
  CPU/emulation-tested only.
- **Mutating `fabric-tool` operations** (`apply --execute`, `remove --execute`,
  `install-boot --execute`, upgrading a `0.1.2` ownership record, and live
  reboot / periodic carrier-reset recovery) — last qualified on earlier
  `2026-10-23` revisions.
- **Deliberately late-rank deadline behaviour on physical hardware** (covered
  by CPU/emulation tests).
- **Broader framework matrix** (`nccl-tests`, DeepSpeed, JAX, vLLM, SGLang,
  TensorRT-LLM, Accelerate/TRL, ModelOpt, sparkrun) and other NCCL versions
  (`2.27.7`, `2.28.9`, `2.31.2`, `2.32.3`).

Before deploying `0.1.3` on any unqualified layout or enabling mutating
`fabric-tool` / boot-recovery workflows, run the
[hardware procedure](fabric-tool/HARDWARE-TEST-PLAN.md) and record the result
as the [qualification table](docs/qualification.md) requires.

## Documentation corrections

- The README previously said restoring relay tables at boot was not yet
  qualified. It was checked once on hardware with an earlier `fabric-tool`
  revision; the README now points to that record and its limits.
- The README, the 0.1.0 measurements and the ring-of-four example previously
  said a ring of four was CPU-tested only. It ran `nccl-tests` with the 0.1.0
  transport (as the 0.1.0 notes state) and has now been qualified on `0.1.3`
  (`fe6634c`) with PyTorch `2.14.1` / NCCL `2.30.7` (`nccl-tests` on a ring of
  four has not been rerun since 0.1.0).
- The 0.1.0 notes and the 0.1.0 measurements disagree on whether relaxed
  ordering disabled was measured and on which installer configured the
  path-of-four relays. No retained record settles either, and both documents
  now say so.

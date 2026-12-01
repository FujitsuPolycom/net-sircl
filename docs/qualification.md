# Qualification evidence

Product status: **research-only**. A qualified check applies to its source,
compiled artifact, runtime, topology and workload. Component version strings
alone do not identify the tested implementation.

## Release 0.1.3 (`fe6634c`) — 4-Spark GB10 ring

Release `0.1.3` at source commit `fe6634c7b95b6a6014088f56cde3c3e1b7984001`
(`PR #7`, wire version `6`, bundled `transport-core` `0.1.2` ABI `1` source
identity `ce10f308db0d632f5a22b299edc2d7d60a4ebd3ab173dbde26b3ac807221d13d`)
was qualified on a **4-Spark directly cabled ring** (four NVIDIA DGX Sparks,
one GB10 GPU/rank per host, two ConnectX-7 RoCE v2 functions per physical port
= 16 functions total).

- **Compiled aarch64 artifacts** (byte-identical across all 4 hosts built from
  clean `git archive fe6634c`, GCC `13.3.0`, `-Wall -Wextra -Werror`, 0
  warnings):
  - `net-sircl/libnccl-net-sircl.so`: SHA-256
    `22fbb4506ef1d65bba134a6fcaf9a3e460df73bd4afba09636a4f67378341602`
  - `fabric-tool/build/fabric-tool-marker`: SHA-256
    `3421f1664dd93548455f566f7f140012c8440d282f46348c751594ff2997efa3`
  - `transport-core/build/libsircl-core.a`: SHA-256
    `e8b1c3a2757d5ab8eb5c27d8dcf0d29d4e02e3f7c40c67c63b6d7ef218424b52`
- **Platform and runtime:** Ubuntu 24.04.4 LTS, Linux `6.17.0-1029-nvidia`
  (`aarch64`), NVIDIA GB10, Driver `580.173.02`, CUDA `13.2` (GPU clocks
  unlocked), ConnectX-7 (`NVD0000000087`) FW `28.45.4028`, MTU `4096`,
  `rdma-core` / `libibverbs` `50.0-2ubuntu0.2` (GID index `3`), stock PyTorch
  `2.14.1+cu132`, stock NVIDIA NCCL `2.30.7+cuda13.3` (`sircl` v12 net plugin,
  `sircl` v4 tuner).
- **Explicit scope boundary — NOT re-run on `0.1.3` (`fe6634c`):**
  8-Spark ring, 4-Spark open-ended path, single-function-per-port (two-HCA)
  layouts (`examples/ring4-two-hca.topology`), mutating `fabric-tool`
  `apply --execute` / `remove --execute` / `install-boot --execute` and live
  reboot or periodic carrier-reset recovery, deliberately late-rank hardware
  deadline tests, and the broader framework / `nccl-tests` matrix. See the
  [0.1.3 release notes](../RELEASE_NOTES-0.1.3.md).

## Historical `2026-10-23` validation records (pre-0.1.3)

The [recovery and protocol validation](recovery-validation.md) records periodic
restoration and safe emulation selection. The
[DGX Spark transport validation record](dgx-spark-validation.md) and its
[measurement artifact](evidence/dgx-spark-transport.json) identify source
revision `ddc39fa07cd57010769a77094d0a6aad1efb9fbb`, compiled-library hashes,
matched controls, results and limitations.

The revisions those earlier records name are tagged so they stay reachable:
`validation/2026-10-23-transport` (`ddc39fa`),
`validation/2026-10-23-resource-ownership` (`cf2301c`),
`validation/2026-10-23-recovery` (`748142f`) and
`validation/2026-10-23-installer-coordination` (`5c76ef4`, which is later than
the revision that ran on hardware). Every **Qualified** row below applies only
to the revision, artifact, topology and conditions it names.

## Qualification matrix

| Component | Revision / Scope | Conditions and measurement | Status and conclusion |
|---|---|---|---|
| Physical RDMA plugin collectives & P2P | **0.1.3 (`fe6634c`)**; 4-Spark GB10 ring (2 fn/port) | Stock PyTorch `2.14.1+cu132`, stock NCCL `2.30.7+cuda13.3`, `NCCL_ALGO=Ring`, unlocked clocks; `all_reduce` (BF16/FP16/FP32, 8 KiB–256 MiB), `all_gather`/`reduce_scatter`/`broadcast` (64 KiB–256 MiB), 1-hop relayed `all_to_all` & direct/relayed P2P `send`/`recv` (64 KiB–64 MiB) | **Qualified** for 4-Spark GB10 ring and artifact `22fbb450…1602`. 100% bit-exact across all 4 ranks; `23.38 GB/s` peak `all_reduce` busbw (256 MiB BF16), `39.89 µs` FP16 / `47.50 µs` warm BF16 @ 8 KiB; `Δ = 0` RDMA HW error counters across all 16 ConnectX-7 functions. No throughput guarantee; 8-Spark ring, 4-Spark path and 1-fn/port layouts not covered |
| Physical PyTorch CUDA graphs & teardown | **0.1.3 (`fe6634c`)**; 4-Spark GB10 ring | `examples/torch_teardown.py` (8 eager BF16 sizes + 20× 64 KiB graph replays) + 5-collective CUDA graph (`1 MiB` BF16 `all_reduce`/`all_gather`/`reduce_scatter`/`broadcast`/1-hop relayed `all_to_all`) replayed 25× with distinct inputs; graph references released before teardown | **Qualified** for 4-Spark GB10 ring. 100% bit-exact across all 4 ranks (125 multi-collective executions/rank); teardown `0.63 s` (`torch_teardown.py`) and `0.76–0.91 s` (multi-collective graph) |
| Multi-communicator teardown & accept resilience (P0-3, P0-4) | **0.1.3 (`fe6634c`)**; 4-Spark GB10 ring | 60 subgroup lifecycles (2 outer runs × 6 cycles × 5 concurrent subgroups including 1-hop relayed opposite pairs) + `WORLD` destroy & re-init; live `ncclNetPlugin_v12` ConnectX-7 accept test under 4 simultaneous stray TCP probes including an active silent hold-open connection | **Qualified** for 4-Spark GB10 ring. 100% pass at steady `6.14–6.57 s/cycle` with zero relay-window poisoning or refcount/socket leaks; real peer connected in `9 ms` unblocked by the active silent probe with 0 mismatches on 65,536-byte RoCE RDMA transfer |
| `fabric-tool` read-only checks & AArch64 `fabric-tool-marker` (P0-1) | **0.1.3 (`fe6634c`)**; 4-Spark GB10 ring | Read-only `facts`, merged 4-host `plan` (`8/8` lane routes resolved), `status`, `verify`, dry-run `apply` (0 host mutations); live `fabric-tool-marker` execution across all 16 ConnectX-7 functions (`--run-seconds 1`) + 4× `--managed` `SIGTERM` graceful cleanup | **Qualified** for read-only inspection and AArch64 ConnectX-7 `mlx5dv_create_flow` marker lifecycle (`16/16` + `4/4` pass, `async_fd` polling, zero alignment/SIGBUS errors). Mutating `apply`/`remove`/`install-boot` and reboot recovery were **not** re-run on `0.1.3` |
| Native ARM64 build, ELF hardening & unit suites | **0.1.3 (`fe6634c`)**; GB10 aarch64 | Clean `git archive fe6634c` built on all 4 Sparks; `readelf`/`nm -D` audit; `transport-core` (`3+7`), `net-sircl` (`32`), `fabric-tool` (`210`), top-level (`19`, 1 expected archive skip), release-safety scan (`--tree .`) | **Qualified** build/test contract: byte-identical artifacts across 4 hosts, Full RELRO + non-exec stack + `SONAME` + exact 10-symbol `net_sircl.map` export (0 leaks), 100% unit pass, 0 release-safety findings |
| Single-function-per-port topologies (two-HCA hosts) | **0.1.3 (`fe6634c`)**; `#6` | CPU/emulation 1-lane 4-rank progress, C/Python topology conformance and `fabric-tool` unit suites | **CPU-tested only**; not yet qualified on physical hardware |
| Physical RDMA plugin (pair, 4-host path, 8-host ring) | `2026-10-23` (`ddc39fa`, `cf2301c`, `748142f`) | Artifacts identified by the two validation records; NCCL 2.32.3; four collectives, eager and graphs, 8 KiB–256 MiB | **Qualified** for those tagged revisions and recorded topologies (72 transport sweeps + 16 recovery sweeps; zero correctness errors or error/drop growth). Does not cover `0.1.3` |
| Physical PyTorch graph lifetime (4-host path) | `2026-10-23` (`ddc39fa`, `748142f`) | Four hosts, one GPU/rank per host; NGC PyTorch 26.09 with NCCL 2.32.3; eight eager checks and 20 graph replays; graph references released before destruction | **Qualified** before reboot and after group reconciliation for those tagged revisions; nine exact-result lines per rank, destruction 0.32–0.36 seconds |
| Standalone fabric tool (mutating apply/remove) | `2026-10-23` (`cf2301c`, `748142f`) | Real four-host path and eight-host ring; apply, verify, idempotency, removal and unrelated-filter preservation | **Qualified** for those tagged revisions and operations; pre-existing clsact and unrelated filter retained. Not re-run on `0.1.3` |
| Local boot restoration | `2026-10-23` (`748142f`) | One middle path host rebooted; complete facts and independently persisted interface addresses; custom marker and relay limit | **Qualified** for restoration on that host at `748142f`; service applied and verified its local table. Not re-run on `0.1.3` |
| Periodic group recovery after carrier reset | `2026-10-23` (`748142f`) | Four-host path; local 15-second reconciliation timers; independently persisted addresses; middle-host reboot | **Qualified** for the recorded check at `748142f`: group verifies after 126.76 seconds without operator repair; unaffected marker PIDs retained; injected route/neighbor deletion converges in 12.88 seconds. Interrupted application jobs are not resumed. Not re-run on `0.1.3` |
| Shared-memory verbs emulator | `2026-10-23` (`ddc39fa`, `748142f`) | Eight local ranks and NCCL initialization pools; cached PyTorch 26.09 image, loaded NCCL 2.32.3 | **Qualified** for the seven-case channel matrix at those revisions. CPU tests on `0.1.3` additionally cover lock-order stress, admission, worker retirement, mapping leases and registry bounds. Physical loss recovery and NIC performance unsupported |
| Emulation protocol selection | `2026-10-23` (`748142f`) | CPU-staged transfers; NCCL 2.32.3; PyTorch 2.11.0+cu130 and NGC PyTorch 26.09 | **Qualified** for seven channel cases in each runtime using LL/Simple. LL128-enabling requests require diagnostic opt-in; otherwise rejected before ranks start |
| Raw LL128 through CPU-staged emulation | All revisions | Independent native NCCL probe and two PyTorch versions on GB10 | **Unsupported**. CPU copies lack the protocol's required visibility guarantee. Safe selection is a mitigation; physical RDMA protocol costs are unchanged |
| Distributed source manifest `SOURCE.json`, field `source_sha256` | `0.1.3` (`fe6634c`) | Every distributed C/C++ source and header, including marker and tests; inventory completeness and hash equality | **Implemented** provenance check; equality alone does not establish hardware qualification |

Historical plugin and framework measurements are retained in
[release 0.1.2](../RELEASE_NOTES-0.1.2.md),
[release 0.1.1](../RELEASE_NOTES-0.1.1.md) and
[0.1.0 measurements](measurements.md). They do not qualify different source
bytes. Operational requirements belong in [configuration](configuration.md),
[fabric setup](fabric.md) and [testing](testing.md).

A qualification record must identify source commit and manifest, compiled
library SHA-256, topology, GPU/NIC/driver/firmware/OS, runtime and framework,
environment, clock policy, workload, independent rank exits, correctness,
counter deltas and individual timing measurements. Keep site identifiers in
private logs; publish sanitized conditions and bounded conclusions.

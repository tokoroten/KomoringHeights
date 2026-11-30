# KomoringHeights fork for TSUME（rule-B re-judge）

This directory documents the `tsume/cert` branch of the fork of KomoringHeights 1.1.0 (GPLv3, upstream
`komori-n/KomoringHeights` f1627f48). Everything here and in `tsume-tools/` is GPLv3 like the rest of the fork.
TSUME uses the engine only as a separate process (JSONL over stdin/stdout or files); no code is shared.

Started 2026-11-30 (owner: 「普通にforkして開発を始めて良い」).

## Build

| Platform | Toolchain | Command | Output |
| --- | --- | --- | --- |
| Windows | llvm-mingw 20261117 ucrt x86_64 (clang 21, libc++), unpacked in `C:/tsume-data/toolchains/` | `tsume-tools/build.sh win <name>` (or `powershell -File tsume-tools/build-win-low.ps1 <name>` for BELOW_NORMAL) | `build/win-<name>/kh-tsume.exe` |
| Linux | docker image `kh-build:jammy` = Ubuntu 22.04 + `apt-get install g++ make` (g++ 11.4, libstdc++) | `tsume-tools/build.sh linux <name>` | `build/linux-<name>/kh-tsume` |

Both use the upstream Makefile (`normal`, `TARGET_CPU=AVX2`, `YANEURAOU_EDITION=USER_ENGINE`) with `OBJDIR` and
`TARGET` under `build/`. Never run the upstream `make clean` without `OBJDIR`: its default `OBJDIR` is `..`.
MSVC does not compile KomoringHeights (template overloads in `ranges.hpp`, and the `Entry` bit-field layout exceeds
64 bytes), so it is not used. On vast / any Ubuntu 22.04: `cd source && make -j normal COMPILER=g++ TARGET_CPU=AVX2
YANEURAOU_EDITION=USER_ENGINE OBJDIR=../build/obj TARGET=../build/kh-tsume`.

The docker image was made with `docker run` + `apt-get install -y --no-install-recommends g++ make` + `docker commit`
(BuildKit could not resolve the local base image by id).

## Determinism

- **Library-independent sort** (`portable_sort.hpp`). `LocalExpansion` sorted children with `std::sort`, whose order of
  equal elements is implementation-defined, so libc++ builds (llvm-mingw, macOS) explored in a different order from
  the official 1.1.0 binaries (MSYS2 mingw64, libstdc++): same verdicts, different node counts (15 of 95 sample
  positions). `PortableSort` reproduces the libstdc++ introsort step by step; it is used on every platform.
- **Exact node limit** (USI option `ExactNodesLimit`, always on in batch mode). 1.1.0 checks `NodesLimit` every ~100 ms
  (a periodic alarm), so the stop point varies. Now thread 0 compares the node count with the limit at every
  `ShouldStop()` call and never stops on time. One thread, the same budget: the same stop node (it can pass the
  budget by a few nodes, always by the same amount: budget 54,321 stops at 54,327 on Windows and Linux).
- **Checks** (`tsume-tools/test_batch.py`, `tsume-tools/cmp_ref.py`):
  - 3,575 questions of `tsume/reports/work/kh-verify-1130` (Threads 1, hash 1 GB, 20 M nodes): the Linux batch run
    equals the official 1.1.0 binary run (fresh process per question) on all 3,575: verdict, node count and PV
    (5 budget-outs compared by verdict only, since 1.1.0 stops at an approximate count).
  - The Windows build reproduces 1.1.0 on the 95-position sample and the 30 regression positions.
  - Windows and Linux batch outputs (including certificates) are byte-identical apart from wall times.

## Batch mode (`tsume-batch`)

```
kh-tsume "tsume-batch hash=1024 nodes=20000000 cert=1 in=questions.jsonl out=answers.jsonl" , quit
```

Arguments: `hash` (MB), `nodes` (default budget, 0 = unlimited), `post` (PostSearchLevel, default `None`), `in`/`out`
(default stdin/stdout; with stdout, non-JSON diagnostic lines may appear, so prefer `out=`), `cert` (0/1),
`certnodes` (extra node budget for building a certificate, default 10 M), `certsteps` (builder steps, default 1 M),
`certoracle` (nodes per oracle query of the nm2 builder, default 200 k). Input ends at EOF or a line `end`.

Each question runs with 1 thread, the exact node limit and a **cleared transposition table**, so its answer does not
depend on the questions before it (checked: the same batch reversed gives the same answers).

Question (one JSON object per line): `id` (any JSON value, echoed; `qid` also accepted), and either `sfen` plus
optional `moves` (array of USI moves) or `position` (`"<sfen> moves ..."`, `"sfen ..."` or `"startpos ..."`);
optional `nodes` and `cert`.

Answer: `id`, `verdict` (`mate` / `nomate` / `unknown` / `error`), `state` (root `proven` / `disproven` /
`repetition` / `unknown`), `nodes` (search nodes, without the certificate builder's), `rootOr`, `rootSfen` (the
position after `moves`), `mateLen` and `pv` (mate only), `ms` (wall time; not deterministic), `error`, and with
`cert`: `cert` = `{kind, built, certificate | reason, method, positions, choices, bytes, steps, searchNodes, maxDepth,
ms}`.

How the root is read is unchanged from 1.1.0 (`RootIsAndNodeIfChecked`): the side not to move is the attacker if the
side to move is in check (TSUME's questions: the position after a check, defender to move), else the side to move.
Positions without the attacker's king are the normal case and are in the regression set (26 of 30).

`error` answers: bad JSON, missing sfen, illegal move, and **more than 110 moves at one node** (1.1.0 generated moves
straight into a 110-element array and wrote past it; the fork generates into a `MAX_MOVES` scratch buffer, uses the
first 110 and reports the question as an error).

## Certificates

The format is TSUME's (`tools/tsume-solver/src/cdfpn/unbounded.rs`, section "Certificates", checked by
`verify_certificate`): `<tag>.<base64url>` of LEB128 varints of move indices; moves are the attacker's checks and the
defender's legal replies (all promotions and non-promotions, pawn-drop mate excluded) in USI byte order; positions are
compared whole (board, both hands, side to move). No converter is needed on the TSUME side.

- `nm2` (never mate at any length): a closed set S of attack positions; from a defence root, first the index of the
  reply entering S; then, members in breadth-first order, for each check the index of a reply back into S.
  Perpetual check is the attacker's failure, so cycles are fine.
- `m1` (mate): depth-first proof, the index of one check at each attack position not yet proved, every legal reply at
  defence positions; a position on the current walk may not be met again (no cycles).

How they are built (`source/engine/user-engine/certificate.cpp`, after the search, same thread, same TT):

- `m1`: depth-first over the proof: at an attack position the 1-ply mate first, then the checks by the TT's proven
  length; where the TT has no proof of any check, KomoringHeights searches that position again (the TT is kept). Then
  the choices are written in the checker's walk order.
- `nm2`: first a depth-first walk shaped like TSUME's `Checker` (positions admitted coinductively, rolled back when an
  obligation fails). At a defence position: a reply into S or to a position without a check; else replies whose exact
  position KomoringHeights disproved (TT entry with the same board and attacker hand, which fixes the whole position);
  else dominance / repetition-table (path key) disproofs; else unmarked replies (king moves and captures of the most
  valuable piece first, then the cheapest interpositions), each confirmed by a KomoringHeights search of that position
  (an "oracle" query, `certoracle` nodes) before it is walked. The walk gets half of `certnodes`; if it fails, a
  breadth-first fixpoint (each check gets one reply, positions with no viable reply turn bad and their parents choose
  again) uses the rest. The TT and the oracle only order the attempts; the certificate is what is checked.
- Repetition disproofs of KomoringHeights are path-dependent (kept in its repetition table, not as disproofs of a
  position), which is why the oracle is needed: positions on check cycles have no exact TT disproof.

`tsume-describe [verbose=1]` replays a certificate with this engine's move generation under the checker's rules
(reads `{"sfen","certificate"}` lines); it accepts TSUME's own certificates (e.g. kh2's 10,550-member nm2), which
confirms that the move order and identity rules match.

## Verification results (2026-11-30)

TSUME's checker was run as a separate process: `tsume/reports/work/cert-emit/target/release/cert-emit.exe verify`
(`{sfen, certificate}` → `rustVerify`). Files under `C:/tsume-data/kh-fork-1130/`.

- 30 regression positions (`tsume-tools/tests/cases.jsonl`: KomoringHeights' own repetition examples, a superior
  repetition pump mate, mates through cycles, the paper's Fig. A·1, pawn-drop-mate cases, double king): 30/30
  certificates built (21 m1, 9 nm2), **30/30 accepted** by `verify_certificate`.
- 23 tampered copies (truncated or one character changed): rejected by both `verify_certificate` and
  `tsume-describe`.
- Six hard nomate positions (kh1, kh2 and bench200's k0190, k0200, k0280, k0287): 6/6 built and accepted. Sizes vs
  TSUME's prover: kh1 354 B (TSUME 422 B), k0287 1.7 KB (1.1 KB), k0280 4.7 KB (3.4 KB), kh2 32 KB (15.5 KB),
  k0200 92 KB (14 KB), k0190 103 KB (54 KB).
- Full 3,575-question run (kh-verify-1130 inputs, Threads 1, hash 1024 MB, `cert=1`): the search part (verdict and
  nodes, certificate nodes subtracted) equals 1.1.0 on 3,575/3,575. 3,531 certificates built, **3,531/3,531
  accepted** (m1 161, nm2 3,370 of which 95 by the BFS fallback). Not built: 39 nm2 (certificate node budget of
  10 M), 5 unknown (search budget). Cost: search 418 M nodes / 548 s, certificates 1,021 M extra nodes / 1,554 s
  (3.84x wall). Sizes: m1 median 50 B (max 582 KB), nm2 median 64 B (max 186 KB); ratio to TSUME's prover median
  1.00, p90 1.47, max 64.

## Open issues

- Certificate size and cost: the nm2 builder needs extra KomoringHeights searches (oracle) for positions on check
  cycles; hard cases cost several times the main search (k0200: 8.7 M extra nodes after a 0.76 M main search) and
  certificates are up to ~6× TSUME's. Storing cycle-closed disproofs as position disproofs (as TSUME's prover does)
  would remove most oracle calls; not done (it changes the search).
- m1 certificates use the TT's shortest proven length per check, not a minimal proof; pump-mate's m1 is 431 KB
  (TSUME's 110 KB).
- More than 110 moves at a node is refused (error), not supported; no real position with more was found to test it.
- Multi-thread search is untouched (certificates and exact limits are single-thread only).
- Rule F (classical futile interposition) mode: not started.

## Measurements (2026-12-01 JST)

- Stage 1 table size and budget (bench200 wrong checks, 3,575 questions, 1 thread): the number of unresolved
  questions does not depend on USI_Hash (13 at 10 M nodes, 5 at 20 M for 256 MB, 1 GB and 4 GB); resident memory
  beyond the table is 16-17 MB; the per-question table clear dominated the cost for large tables. Adopted: 256 MB,
  20 M nodes. Details in TSUME's `reports/work/kh-fork-1130/STATUS.md`.
- `clearlog=1` (default): the per-question clear resets only the entries used since the last clear (UsedIndexLog;
  commit "perf: clear only the entries used since the last clear"). On the 3,575 questions at 256 MB / 20 M,
  verdicts, nodes, PVs and GC counts equal the full clear; process CPU 719 s -> 522 s, weighted CPU per 10,000
  catalog rows 5,920 s -> 2,473 s.

## threads=N (2026-12-01)

`tsume-batch threads=N` runs each question with N threads (shared table, KomoringHeights' own parallel search).
With N > 1 the used-entry log is off (full clear per question), certificates are refused ("certificates need
threads=1"), and results are not deterministic. The node limit is checked by thread 0 at every call; the other
threads stop at their next check, so a stopped search overshoots by a few nodes (at most 26 seen at 4 threads).
On the 40 heaviest bench200 questions at 20 M nodes, 4 threads gave no verdict that contradicts 1 thread; 4 of the
40 that 1 thread resolved were unknown with 4 threads at the same total budget (wall time 507 s -> 118 s).

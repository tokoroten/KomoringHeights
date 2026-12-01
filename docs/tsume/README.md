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
- Rule F: F2 only (`rulef=2`); F1 (capture-line pruning) is not implemented, so lengths can be longer than TSUME's
  (see "Rule F: KomoringHeights has F2 only" below).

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

## ufz=allow, MultiPV listing and the rule F2 recapture (branch `tsume/ufz-multipv`, 2026-12-01)

For TSUME's rule-B re-judge (owner 2026-12-01: KomoringHeights carries the re-judge, the uchifuzume marks and mate
shortening). Every new option is off by default; with the defaults every answer is byte-identical to `tsume/cert`
2f310445 apart from wall times (test_batch.py checks 1-11 unchanged).

### Rule F2 recapture from generated moves

`rule_f::IsFutileDrop` now takes the checker's recapture from `MoveList<LEGAL_ALL>` (source = checker square,
destination = the drop square, non-promotion first, then promotion, only moves that give check). The legal move
generator decides the promotion zone and forced promotions; the earlier code built the move by hand and needed an
explicit `canPromote` test (review-fi.md item 1, fixed by hand in 1db22d7e). There is no cache: each drop is judged
afresh (review item 2). The review's fixtures are unit tests: `RuleFTest.NoPromotionOutsideZone2`
(`9/9/9/9/9/9/6BR1/5K3/7kL w r 1`) and `RuleFTest.DependsOnInterposedPiece` (`9/9/9/9/9/8R/9/9/6K1k w np 1`);
`PawnDropMateTest.FutileRecaptureNeedsLegalPromotion` repeats the first under ufz=allow.

### ufz=allow (pawn-drop mate legal)

- `tsume-batch ufz=allow` or `"ufz": "allow"` / `true` in a question (the question wins); USI option
  `PawnDropMateLegal` (default false) for the normal USI path. Answers carry `"ufz":"allow"` only when allowed.
- Implementation: a global `g_pawn_drop_mate_legal` (position.h); `Position::legal_drop()` answers true under it. That
  function is the only place YaneuraOu tests 打ち歩詰め (`legal_pawn_drop`, used by `pseudo_legal`, the check-drop
  generator `GenerateCheckDropMoves<PAWN>` and the drop generator `generate_drops`), so a pawn drop is then legal
  unless it is 二歩 or on the last rank, for both sides. A position with no legal reply after such a drop is mate
  (KomoringHeights' AND node with an empty move list is proven).
- The 1-ply mate routine (`Mate::mate_1ply`, mate1ply_without_effect.cpp) never returns a pawn drop (it tries rook,
  lance, bishop, gold, silver, knight drops and board moves only). It is an accelerator: a pawn-drop mate in 1 is found
  by the full search (test: `PawnDropMateTest.Mate1PlyHasNoPawnDrop`, test_batch check 12 / 13: `P*1b` mate in 1).
- Hands: the proof/disproof hand code (hands.hpp `RemoveIfHandGivesOtherChecks`, `AddIfHandGivesOtherEvasions`,
  typedefs.hpp `DoesHaveMatePossibility`) treats a pawn drop as possible whenever the square and 二歩 allow it; it
  never assumes that a pawn drop is illegal because it would mate. Under both rules the legality of a pawn drop is a
  function of the board alone (二歩, rank, and under the real rule the 打ち歩詰め test, which reads the board), so a
  superior attacker hand / inferior defender hand keeps every proof and the hand dominance of the table stays sound.
- The table is tagged with the rule: `RuleTag` = 2 (RuleF2) | 4 (PawnDropMateLegal); a change clears the table and a
  saved table of the other rule is not loaded. tsume-batch clears the table for every question anyway.
- Certificates need ufz=forbid (TSUME's checker forbids 打ち歩詰め): `"reason":"certificates need ufz=forbid"`.

### multipv=N (listing of the root's checks)

`tsume-batch multipv=N [multipvnodes=T]` or `"multipv": N, "multipvNodes": T` in a question. The root must be an attack
node. The root's checks are KomoringHeights' own OR-node `MovePicker` (CHECKS_ALL then legality, so a board move and
its promotion are two checks; pawn, bishop and rook non-promotions are generated), sorted by USI byte order, and
searched in that order, each as a question of its own on the position after the check (an AND root, a cleared table,
the question's `nodes` as its budget, capped by what is left of T; the batch's `post`, `rulef`, `ufz`). Each entry is
therefore equal to a plain question on that child (verdict, nodes, PV, length), which test_batch check 13 verifies on
every entry. The listing stops after N mates (`"stop":"multipv"`), when T is spent (`"stop":"budget"`), or after the
last check (`"stop":"all"`).

Answer: `verdict` (mate if a mate is listed, nomate if all checks were searched and refuted, else unknown),
`multipv`, `rootOr`, `rootSfen`, `checks` (number of legal checks), `stop`, `nodes`, and

- `mates`: `move`, `mateLen` (from the root, the check included; only with a complete PV), `lenMinimal` (post=MinLength
  finished the shortening, or the check mates at once), `pvComplete`, `pv` (from the root), `hand` (the attacker's
  hand where the PV ends, SFEN hand letters, uppercase for black, `-` if empty; with rulef=2 the futile drops at the
  end are not played), `komaAmari` (hand not empty), `endsPawnDrop` (last PV move is a pawn drop: under ufz=allow a
  打ち歩詰め of the real rule), `twin` (the other promotion form of the move, when it is listed as a mate too; no
  merging is done here, TSUME's driver decides rule B's merged-twin exception from its own tree), `nodes`,
  `depthCutoff`.
- `refuted`, `unknown`: `move`, `nodes` (`depthCutoff` for unknown: a no-mate at the depth limit is not trusted).
- `unsearched` (after the stop), `errors`.

`multipv=all` (or `"multipv": "all"`) has no cap: every check is searched, so every check ends as mate, no-mate
(any length) or unknown (budget or depth cutoff); the answer then says `"multipv":"all"`.

**maxlen=L** (`"maxlen": L` in a question): L counts plies from the question's root position, **the root move
included** (the same count as `mateLen`). A plain question answers `"mate"` (a mate within L, then shortened as
usual) or `"notWithin"` (no mate within L; says nothing about longer mates). With multipv every check w is asked
"does w mate within L plies, w included?": the position after w is searched with the bound L - 1; mates are listed
under `mates`, checks without a mate within L under `notWithin` (no `refuted` then), and `verdict` is `notWithin`
when every check was searched and none mates. L must be at least 1 with multipv. Inside KomoringHeights the bound is
the initial `len` of `SearchMainLoop` (EngineOption `root_max_len`); without maxlen the loop is unchanged. test_batch
check 15: `7pk/9/6S2/7N1/9/9/9/9/9 b BP2rb4g3s3n4l16p 1` (mate in 5) is notWithin at maxlen 4 and mate at 5; for
every certified mate entry of length M of 9 roots, the check is a mate at maxlen M and under notWithin at M - 1.

Certificates are not made with multipv (`"certificates need multipv=0"`). A root that mates in 1 lists its mates in 1
like any other mate (`mateLen` 1, `lenMinimal` true); under ufz=allow a pawn-drop mate in 1 is listed (`endsPawnDrop`).

### pv=canonical (deterministic main line) and listMoves

`tsume-batch pv=canonical [pvnodes=X]` or `"pv": "canonical"` in a question (default `kh`: KomoringHeights' own PV,
described below). Only with `post=MinLength`, one thread, and only when the shortening finished (`mateLenMinimal`):
the PV is rebuilt from the root over the same table. At an attack node with k plies left it takes the first check in
USI byte order whose position mates within k - 1; at a defence node with k plies left the first reply in USI order
whose position does not mate within k - 3 (a longest resistance; with k = 2 the first reply). Each test is a bounded
KomoringHeights search (`KomoringHeights::ProveWithin`, the 1-ply mate routine is not consulted). Under rulef=2 the
futile drops are not replies, so they are never chosen and a position whose only replies are futile ends the line.
The answer carries `pvCanonical` (true when rebuilt) and `pvNodes` (nodes of the rebuild, budget `pvnodes`, default
the question's `nodes`; they are not in `nodes`). If the rebuild runs out of budget or the length was not certified,
KomoringHeights' PV is kept and `pvCanonical` is false. MultiPV entries are rebuilt the same way (per child). The
rebuilt PV depends only on the position and the rule (each test is a proof or disproof at a bound), apart from a
budget stop and KomoringHeights' path-dependent repetition handling. test_batch check 14 asks the engine, for 9 questions, that no USI-earlier check mates within the plies
left and that every USI-earlier reply mates sooner.

`"listMoves": true` in a question adds `rootMoves`: the root's moves as KomoringHeights generates them (MovePicker,
USI order; checks at an attack root, replies at a defence root, futile drops removed under rulef=2).

### How KomoringHeights' own PV picks the defender's reply (pv=kh, the default)

Not changed here; this is what KomoringHeights 1.1.0 does. Rule C on the main line depends on it, so use
`pv=canonical` when the line is the main line.

- **post=MinLength, when the shortening finished** (the PV is rebuilt by `GetMatePath(n, len, exact=true)`): at an AND
  node with `len` plies left, `GetBestMoveAndNode` searches the node again at bound `len - 2` (a fresh local expansion
  over the existing table, MultiPV 1) and takes the first child of `LocalExpansion::GetAllResults()`. That search
  stops at the first reply it disproves within `len - 3` (a longest reply), and that reply sorts first. Which reply
  that is follows KomoringHeights' best-first order: children sorted by `SearchResultComparer` for an AND node (dn,
  then pn, a non-repetition disproof before a repetition one, then `Amount`, the search effort stored in the table),
  then by the move-ordering value `MoveBriefEvaluation`, with `PortableSort` (libstdc++'s introsort, not stable) for
  ties, and KomoringHeights' delayed moves (same-square drops searched one after another). So among the equal longest
  replies the choice depends on the table's contents, not only on the position. At every OR node of the walk the
  1-ply mate routine's move is taken first if there is one.
- **post=None / UpperBound, or a shortening stopped by the budget** (`UpdateFinalPv` / `GetMatePath(.., exact=false)`):
  at the root, `PvList::BestMoves()` (stable sort by `SearchResultComparer`: for an AND root the proven child with the
  largest length bound first, then smaller `Amount`, ties in generation order); below the root,
  `LookUpBestMoveAndNode` / `LookUpBestMove`: the reply whose table entry has the largest proven length bound, ties
  to the smaller disproven length, then the first in `MovePicker` generation order (YaneuraOu's EVASIONS_ALL order:
  king moves, captures and interpositions as the generator emits them, not USI order). The lengths here are table
  bounds, so the reply need not be a longest one.
- TSUME's main line (solver order, `docs/rules.md`) is therefore not reproduced: the hand at the end of the PV (rule C)
  is the hand of KomoringHeights' chosen line, which can differ from TSUME's designated main line when several
  longest replies exist.

### Rule F: KomoringHeights has F2 only (differs from TSUME's rules.md rule F)

TSUME's rule F (`docs/rules.md`, PIPELINE_VERSION 0.10.0 / 0.11.0, "classical") is F1 + F2. KomoringHeights' `rulef=2`
is F2 alone: a drop is removed only at a defence node whose every legal reply is an interposition drop on the line of a
single sliding checker (and then only when the recapture chain is futile). **F1 is not implemented**: at a defence
node that also has a king move, a capture of the checker or a board-move interposition, an interposition drop r is a
useless 無駄合 in TSUME when the position E after the checker's capture of r mates within dist_other(D) (the longest
distance of the other replies); KomoringHeights searches r as a normal reply and counts its plies. Consequences:

- Verdicts do not change (rule F changes lengths only).
- KomoringHeights' shortest length can be longer than TSUME's rule-F length, never shorter (measured below). Every
  length-based use is affected: matePly, the main line, the uchifuzume route length and gap, the 回避 test
  ("relaxed mate within the plies left"), and rule C read at the end of the line.
- Example: `pBk6/5G3/S3L4/1+p7/2G6/2L6/9/9/9 b P2rb2g3s4n2l15p 1`, TSUME 11 plies; KomoringHeights rulef=2 15 plies,
  PV `7e8d N*7e 7f7e N*7d 7e7d ...` (two interposition drops at nodes where the king can also move).
- Not implemented here: F1 needs dist_other(D), an exact distance, inside a bounded proof (TSUME uses a credit
  oracle, rules.md "The credit oracle"); in KomoringHeights' df-pn it is a change to the AND-node semantics, not a
  move filter. Owner decision needed (see TSUME's reports/work/kh-fork-1130/ufz-multipv/README.md).

### Parity against TSUME's Rust solver (`tsume-tools/parity_rust.py`, 2026-12-01)

Windows build of this branch, 256 MB, 1 thread, 4 processes. Rust records: bench200 `out-r6-main` (solver
S-814e010, deep rule B) and the 394 uchifuzume fixtures re-run with the khj solver a94b0e0 (`solve --emit-uchifuzume`,
deep rule B off; 392 solved, 2 unknown).

- **Rule B, real rule** (`ruleb`, 715 attack nodes of the record main lines, multipv=999, rulef=0, 5 M nodes a check,
  5,154 wrong checks of Rust): Rust mate / KH mate 93, Rust no-mate / KH no-mate 2,711, Rust no-mate / KH unknown 14,
  **contradictions 0**. Rust skipped (row already yozume) 1,866: KH mate 451, no-mate 1,137, unknown 14. 351 checks
  are not legal at the main-line node of their ply (Rust's list covers other nodes of the solution graph and records
  no path), so they could not be compared. KH lists 3 mates that are neither in Rust's list nor the main-line move;
  the one checked is a promotion twin (`3a2b` of `3a2b+`, Rust's merged twin).
- **Uchifuzume, main line** (`ufz`, 392 rows, rulef=2, post=MinLength, 2 M nodes a check): 打開 (every pawn-drop mate
  at each main-line attack node) **identical on 392 / 392**; the main-line flag (打開 or 回避 present) agrees on
  389. 回避 moves identical on 351, moves and lengths on 344. Differences: 47 KH-only 回避 where KH's real-rule mate is
  longer than the plies left (46 of them the main-line move itself), 24 Rust-only (16 KH relaxed length longer than
  the plies left, 7 KH budget), 13 lengths where KH is longer, 0 where KH is shorter. All point the same way as
  rule F1 (KH lengths longer), see above.
- **Main line from the position** (`mainline`, rulef=2, post=MinLength, pv=canonical, 20 M nodes): fixtures 392 rows:
  KH length = matePly on 356, KH longer on 36, shorter 0; of the 356, PV = record main line on 259 (first difference
  at an attacker move 12, at a defender move 85). bench200 200 rows: length equal 175, KH longer 25, shorter 0; PV
  equal 134 of 175 (attacker 9, defender 32). Every length was certified and every PV rebuilt.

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
- Rule F: `rulef=1` gives TSUME's classical rule F (F1 + F2) after the F2 search (see "Rule F classical" below);
  its cost grows with the length (refuting "mate within L - 2" is a full-width bounded search).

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

### pv=canonical (TSUME's designated main line) and listMoves

`tsume-batch pv=canonical [pvnodes=X]` or `"pv": "canonical"` in a question (default `kh`: KomoringHeights' own PV,
described below). Only with `post=MinLength`, one thread, and only when the shortening finished (`mateLenMinimal`):
the PV is TSUME's **designated main line** (`docs/rules.md` "Designated main line", Rust `exact.rs`
`designated_main_line`), built by `rule_f1.hpp` `MainLine` from bounded questions (`KomoringHeights::ProveWithin`,
whose answers are exact under the batch's rule F, so the F2 oracle uses both proofs and disproofs; a repetition-based
disproof is not used):

- attack node with distance d: C(n) = the checks whose position mates within d - 1;
- defence node with distance d: L(m) = the replies whose position does not mate within d - 3 (the longest), leaving out
  rule-F useless replies (the futile drops of F2 are not replies under rulef=2; F1's flags only under rulef=1);
- Amari (the attacker can mate at the minimum length and keep material at the end), P(m) = the replies of L(m) whose
  child is not Amari (all of L(m) when every one is), Clean (rule C: an empty hand at the end);
- at every node the child whose Clean equals the node's own, ties on the main-line key: the USI without `+`, then the
  promotion before its non-promoting twin (`5c4d+` < `5c4d` < `5c4e`).

The answer carries `pvCanonical` (true when built) and `pvNodes` (nodes of the build, budget `pvnodes`, default the
question's `nodes`; they are not in `nodes`). The build reads the whole main-line region (every correct move and every
longest reply), so long puzzles with many variations need more than the search itself (figA1b, 19 plies: about 64 M
nodes). If the build runs out of budget or the length was not certified, KomoringHeights' PV is kept and
`pvCanonical` is false. MultiPV entries are built the same way (per child). Under `rulef=2` the length is F2's, so on
a puzzle where F1 shortens the mate (or flags a drop of L(m) useless) the line can differ from the catalog's; use
`rulef=1` for the catalog's lengths and lines. test_batch check 14 asks the engine, for 9 questions, that every chosen
check mates in the plies left and that no reply resists longer than the chosen one, and checks two Rust main lines.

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

### Rule F classical: `rulef=1` (F1 + F2, owner 2026-12-01)

`rulef=1` (batch argument or the question's `"rulef": 1`) gives TSUME's rule F "classical" (`docs/rules.md`, F1 + F2,
"The ply bound counts rule-F plies") for mate lengths and the main line. `rulef=0` and `rulef=2` are unchanged
(byte-identical answers). The implementation is a port of TSUME's Rust solver (`tools/tsume-solver`, khj worktree):
`solver.rs` `oracle` / `oracle_attack` / `oracle_defense` / `oracle_credit_line` / `oracle_witness` /
`oracle_capture`, `construct.rs` (lengths and the solution graph from bounded questions) and `exact.rs`
`designated_main_line` (Amari / Clean / P(m), `main_line_key`). It is in `source/engine/user-engine/rule_f1.hpp`
(header-only, unit-tested without the engine) and `KomoringHeights::RuleF1Solve`.

How a question runs under `rulef=1`:

1. KomoringHeights' df-pn searches as under `rulef=2` (F2 only; the df-pn is not changed). Its verdict is the answer's
   verdict: rule F never changes whether a position is mate.
2. After a proof of length L (or, with `maxlen=M`, after an F2 "not within M"), the credit oracle answers "mate within
   b rule-F plies?" (yes / no / unknown) and the length is the smallest b of the root's parity that is yes, asked from
   b = 1 (or 0) upwards, as Rust's `distance`. F2 mate within L implies F mate within L, so b <= L. With `maxlen`, an
   F2 "notWithin M" becomes "mate" when F mates within M.
3. The main line is built from the same questions, as Rust's `construct.rs` + `designated_main_line`: correct moves
   C(n) (checks whose child mates within d - 1), at a defence node the longest replies L(m) that are not useless (a
   drop at a credit line is useless when a capture form's E mates within dist_other, the exact longest other reply),
   Amari, P(m), Clean, and the walk that keeps the child whose Clean equals the node's, ties on the main-line key
   (USI without '+', the promotion before its non-promoting twin).

The oracle (Rust `Solver::oracle`): attack node: no at b = 0, else yes iff some check's child mates within b - 1;
defence node: KomoringHeights' MovePicker replies (F2 has removed the futile drops of an all-drop node); none: mate;
b = 0: no; a credit line (one sliding checker with empty squares between, replies with both drops and other replies):
every other reply's child within b - 1 (b >= 2), and every drop r is useless (`E_r` after a capture form, non-promoting
first, mates within q = b rounded down to even, and some other reply's child does not mate within q - 2) or its child
mates within b - 1; any other defence node: every reply's child within b - 1.

- **Termination**: every edge lowers the bound except the credit edge into E_r (asked at q <= b), which removes the
  dropped piece from the defender's hand, so (bound, defender hand) decreases lexicographically (rules.md, "The credit
  oracle"). The oracle has no repetition handling, like Rust's: a bounded question cannot loop.
- **Soundness**: the table keeps per position the smallest bound proven mate and the largest bound proven not mate
  (monotone in the bound, rules.md); unknown is never stored. Two shortcuts answer only "yes": the transposition
  table's F2 proof within b, and a bounded F2 df-pn (`ProveWithin`, b >= 7, at most 1,000 nodes a call); both are
  sound because F2 mate within b implies F mate within b. Move ordering uses the table's F2 results and changes cost
  only. Under `rulef=1` the F2 futility test is memoised per position (full key, hands included; cleared per
  question).
- **Budget**: the oracle, its shortcuts and the main-line build share `pvnodes` (default: the question's `nodes`),
  counted like KomoringHeights' nodes. When it runs out before the length is settled, the answer keeps KomoringHeights'
  F2 length and PV with `mateLenMinimal: false`, `pvCanonical: false`; when the length is settled but the graph is too
  large (200,000 nodes), the PV is a greedy walk (`pvCanonical: false`). `pvNodes` reports the F1 work.
- **Memory**: the oracle's table (per position: least proven mate bound, greatest refuted bound), its move-list cache
  and the F2 futility memo are bounded: 1/8, 1/16 and 1/16 of `USI_Hash`, but at least 2^22, 2^18 and 2^20 entries
  (about 200, 40 and 50 MB); each is cleared when full, which changes cost only, never the answer. The extra memory
  of `rulef=1` is therefore about max(`USI_Hash / 4`, 290 MB) plus about 40 MB for the main-line graph, independent
  of `pvnodes`. Measured peak RSS at `USI_Hash=512`, one heavy row (hash-fraction caps without the floors): 691 MB
  at 20 M and 704 MB at 80 M F1 nodes (before any bound: 1,216 MB and 2,785 MB; 10 - 13 GB at 500 M). The floors
  exist because a table cleared too often is rebuilt again and again: the owner's example needs 3.55 M F1 nodes with
  a 2^22-entry table and 8.0 M with 2^21. A heavy row can still cost more than without any bound
  (t3-021535d2bc213e0f, 17 plies: 120 M F1 nodes unbounded, 176 M at `USI_Hash=256`).
- Output under `rulef=1`: `mateLenMinimal` (the F length is proven minimal), `pvCanonical`, `pvNodes` always; MultiPV
  entries carry their F length, `lenMinimal` and `pvCanonical`. `threads` must be 1. Certificates are refused (as for
  `rulef=2`).

**Bounded question `targetLen` (rulef=1)**: `"targetLen": L` in a question (L = the expected mate length, e.g.
TSUME's `matePly`). The F1 oracle asks "mate within b?" for b = parity, ..., L - 2 in ascending order (the minimality
certificate (b); a yes there is a shorter mate, which becomes the length), then "mate within L?" ((a)), and builds the
designated main line at L ((c)); bounds above L are never asked. The answer adds `targetLen`, `withinTarget`
(yes / no / unknown) and, when (a) is yes, `belowTarget` (no = L is minimal, yes = shorter mate found, unknown =
budget). Verdict `mate` (with `mateLenMinimal` and `pvCanonical` as usual), `notWithin` when (a) is no, `unknown` when
(a) ran out of `pvnodes`. `"targetSearch": "full"` (default) runs KomoringHeights' F2 search as usual first (it fills
the table the oracle's shortcuts and move ordering read); `"bounded"` limits the F2 search to L plies without its
length minimisation. targetLen needs rulef=1, no multipv, no certificate and no other maxlen. test_batch check 17.

Measured (Windows, 1 thread, `USI_Hash=256`, nodes 5 M, pvnodes 100 M; the 2,192 rows of the F1 test set with
matePly <= 11): lengths equal to Rust 2,192 / 2,192 in every mode, answers identical to the plain question.
KomoringHeights nodes / F1 nodes: plain 46.4 M / 206.4 M, `targetSearch=full` 46.4 M / 206.1 M, `bounded`
12.2 M / 241.3 M. The 17-ply row t3-021535d2bc213e0f (pvnodes 500 M): plain 1.8 M / 175.6 M, full the same,
bounded 1.9 M / 316.8 M (direct "within L - 2" without the ascending bounds: 375.6 M). The F1 oracle, not
KomoringHeights' unbounded search, is the cost: its refutation of every bound below L is the same work in every mode.

**Pure-mate dominance (as Rust, owner idea 4')**: a mate the oracle proved without removing any drop (no F1 credit,
no F2 futility; a *pure* mate) is also recorded per board and side to move with the attacker's hand; a position with
the same board and an equal or larger attacker hand is then answered "mate within b" from that record. At most 32 hands
per board and (2^17)·7/8 boards (cleared when full), as in Rust. Unit test `RuleF1Test.PureMateDominance`.

**Chains of interpositions (v2 gate, 2026-12-01)**: three rows of 11 plies or fewer failed the v2 gate at the default
F1 budget (`pvnodes` = `nodes` = 5 M): t3-0067990e37ee7ead, t3-005601ad005a7258, t3-ff57be71b5a8c3b0. F2 says 17
plies; their main lines under F2 hold chains of pawn drops, each captured, then another (`P*1d 1c1d+ P*1e ...`). The
F1 code removes every drop of these chains and gives Rust's lengths (11, 11, 7) and main lines, but needs 6.3 M -
9.0 M F1 nodes, so 5 M left the length unconfirmed. Not a rule bug, a cost: with `targetLen` the refutations of
every bound below L cost 0.1 M oracle questions or less, while proving the mate within L (t3-ff57...: 2.1 M oracle
questions; each drop of the chain is useless only after its capture E_r is shown mate within q, recursively along the
chain) or building the main line (t3-0056...: 1.9 M) is the bulk. test_batch check 18 asks these three rows at
`pvnodes=20000000`.

**Shortcut for "no mate at all" (f1m)**: rule F never changes whether a position mates (it changes lengths only), so a
position KomoringHeights disproves under F2 without a length bound (repetition-based disproofs are not used) is "not
mate within b" for every b. Two uses: the oracle's shortcut answers no for free when the table's disproven length is
already the maximum; and when the main line collects the correct checks C(n), each check's child is first asked to
KomoringHeights (`ProveWithin` at the maximum length, 2,000 nodes); a disproof marks the child refuted at every bound
and skips the check. Calling KomoringHeights from inside every attack node of the oracle (f1k) cost more than it
saved (the owner example went from 3.5 M to 7.5 M), so it is only done for C(n). pvNodes on the three rows
(20 M budget): t3-0067990e37ee7ead 6.3 M -> 2,239 (the wrong root check 1h2i, a nomate, had taken 1.75 M oracle
questions to refute within 10; KomoringHeights disproves it in 437 nodes); t3-005601ad005a7258 9.0 M -> 1.35 M
(1c2c refuted within 8); t3-ff57be71b5a8c3b0 stays at 7.4 M. Its cost is proving the mate within 7 (2.1 M oracle
questions): each drop on the bishop line is useless only after its capture is proved mate within 6, and those states
differ by the attacker's hand (about 10 k positions). The table is already keyed by the full position, so it is not a
missing memo; Rust answers the same questions with a df-pn prober.

Differences from Rust and from rules.md, as far as known:

- Rust's df-pn prober (`cdfpn.rs`) answers the bounded questions; here a depth-first oracle with KomoringHeights'
  shortcuts does. Verdicts are the same (both are the credit oracle's); only cost and which budget-limited answers
  are unknown differ.
- Rust's pure-mate dominance table is ported (f1j). Rust's oracle table drops the cheaper half when full; this one is cleared (cost only).
- KomoringHeights' F2 drops a futile drop by `rule_f::IsFutileDrop` (recapture from generated legal moves); the same
  definition as Rust's `Futility`. No other difference from rules.md rule F is known; the parity below found none.

Example: `pBk6/5G3/S3L4/1+p7/2G6/2L6/9/9/9 b P2rb2g3s4n2l15p 1`: `rulef=2` 15 plies; `rulef=1` 11 plies,
`7e8d 7a8a 9c8b+ 8a8b 7f7c+ 8b7a P*7b 7a8a P*8b 8a9b 7c8c` (TSUME's main line), about 3.5 M nodes.

### Codex review of 2f310445..024bdab2 (2026-12-01)

Three read-only reviews (pawn-drop rule, MultiPV / maxlen, rule F) traced nine defects from source. Each was run
against `win-f1m` (024bdab2) before the fix; test_batch checks 19 - 24 and the unit tests `RuleF1Test.TargetLength`
(other parity, defender root) and `RuleF1Test.DepthGuard` keep them fixed.

| # | Finding | Reproduced on 024bdab2 | Fix |
|---|---|---|---|
| 1 | `targetLen` (and `maxlen` + `targetLen`) of the other parity answered `notWithin` | yes: targetLen 6 on the 5-ply EXAMPLE_1, targetLen 1 on a mated defender root | `SolveTarget` lowers L to the root's parity, as `Solve` does; (b) asks two plies below |
| 2 | A proven F1 mate became `unknown` when the main line did not fit in pvnodes; F1 did not run when a bounded F2 search stopped on its budget | yes: owner example, targetLen 11 at pvnodes 3.54 M (withinTarget yes, verdict unknown); maxlen 11 with nodes 1,000 | the verdict comes from the proof; `mateLen` / `mateLenMinimal` from F1 even without a line; `pvLen` is the printed line's length (the F2 line when F1's is missing); F1 runs on maxlen questions whatever F2 answered |
| 3 | F1's upper bound was the PV length, not the proven length | no (800 rows of 11 plies or fewer at post=None: no PV shorter than rule F's length) | the upper bound is `SearchResult::Len()` (`ProvenLen()`); the fallback line's length is `pvLen`, not `mateLen` |
| 4 | A budget-cut `GetMatePath` prefix replaced a complete PV; `endsPawnDrop` from a prefix | no (1,100 budgets around the end of MinLength on 7 fixtures: no incomplete mate PV) | the PV is replaced only by a line that ends in mate (`GetMatePath(..., &complete)`); `endsPawnDrop` only with a complete PV |
| 5 | A node with more than 110 moves met only by the reconstruction turned a proven answer into an error | no (no tsume position with more than 62 checks found) | the search's overflow and the reconstruction's are kept apart: the latter drops F1's / canonical's result and sets `"pvOverflow": true` |
| 6 | F1 credit probes could play past the fixed stack (depth 4000) | by construction only | `Oracle::Mate` answers `unknown` at depth 4000 - 16 (`rule_f1::kDepthMargin`), also before the KH nomate hook |
| 7 | `multipvNodes` was exceeded by F1 / canonical phases (owner example: 3.67 M nodes for a 20,000 total) | yes | one remaining budget for the KH search, F1 and canonical phases (at most about 200 nodes over); the canonical nodes are counted |
| 8 | After a batch, `go mate` kept maxlen, RuleF2 / rulef=1 and the batch's TT (wrong `nomate` and wrong mate); the TT save tag used the USI option | yes: maxlen 4 / 0, multipv maxlen, ufz=allow, rulef=1 | the batch restores the options it changed (not Threads / USI_Hash), the rules and the searcher's options; the TT rule tag is taken from the rules in effect and the table is cleared at the next search when they differ (saves and loads use the same tag; `USE_TT_SAVE_AND_LOAD` is off in our builds, so that path is not exercised) |
| 9 | A batch move prefix could drop a pawn on the last rank | yes: `P*5a` answered `nomate` | each prefix move must be in the legal move list |

### Parity against TSUME's Rust solver (`tsume-tools/parity_rust.py`, 2026-12-01)

**With `rulef=1` (commit 8b035afc; `parity_rust.py --rulef 1`)**:

- Main line from the position (rulef=1, post=MinLength, pv=canonical, 20 M nodes): fixtures 392 rows: length =
  matePly **392 / 392**, main line = record **392 / 392** (one length was left uncertified by the budget, its PV still
  equal). bench200: length 200 / 200, main line 196 / 200; the 4 others ran out of the F1 budget (pvCanonical false)
  and give the record's main line with `pvnodes=400000000` (30 M - 340 M nodes).
- pv=canonical under rulef=2 (designated main line, no F1): of the equal lengths, main line = record on 348 / 356
  (fixtures) and 173 / 175 (bench200); the 10 others differ by F1 (a drop of L(m) that rule F1 flags useless, e.g.
  `G*8c`), which rulef=2 cannot see.
- Uchifuzume (rulef=1, 2 M nodes a check): 打開 identical on 392 / 392; 回避 moves that KomoringHeights resolved are
  identical with their lengths, 375 / 375; no KomoringHeights-only difference (47 under rulef=2). 20 Rust-only 回避 are
  moves KomoringHeights left unresolved at the budget (real-rule mates of 13 - 23 plies not certified).
- Rule B: verdicts come from the F2 search and do not depend on `rulef=1`; `rulef=0` answers are byte-identical to
  the previous build, so the rule-B parity above stands.
- TSUME's independent F1 test set (3,622 rows, `reports/work/kh-fork-1130/f1-testset`, 100 M F1 budget): verdict
  contradictions 0, lengths shorter than Rust 0, longer 0; 33 rows (19 - 29 plies) left uncertified by the budget;
  every certified length equals Rust's matePly.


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

### Near drops first: a pn penalty on distant R / B / L drops (branch `tsume/drop-distance`, 2026-12-02, not adopted)

Owner's idea: at OR nodes, search rook / bishop / lance drops near the king first, so that "far drop, interposition,
capture" reaches a position a near-drop proof answers by hand superiority. Tried as a compile-time constant: `pn +=
P × (empty squares between the drop and the king)` in `InitialPnDnPlusOrNode`, P = 1, 2, 4 (raw PnDn,
`kPnDnUnit` = 2). Measured on the PC by node counts (1 thread, 256 MB, `post=MinLength pv=canonical nodes=5M
pvnodes=20M`): the 2,403-row set (11 plies or fewer) under rulef 0 / 2, f1-testset-v2 (3,575 rows) under rulef 1, the
13 issue-15 positions under rulef 0 / 1 / 2, and the rejudge-kh cycle set (148 rows, against win-f1n).

- Node totals moved by -3 % to +7 % depending on band and rulef, with no consistent sign; per-row medians of
  nodes + pvNodes 0.996 - 1.000. Verdict and certified-length differences: none (the few differences were rows at the
  edge of the 5 M / 20 M budgets; at 50 M every variant gives the same answer, and every certified rulef=1 length equals
  Rust's matePly).
- Cycle set: total nodes +0.02 % (P = 2) to +0.6 % (P = 1, 4); one row (`b200-5e295be0fc152759`) grows by 31 / 40 /
  53 % with P = 1 / 2 / 4 and crosses the cost cap at P = 1, 2. No penalty wins, so the change was removed.
- Why superiority rarely helps (measurement build, `-DKOMORI_CAPTURE_STATS`, since removed): at the first lookup of a
  post-capture position (no promotion), 3 - 7 % are already proven; the near drop is proven but missed 0.3 %, proven
  later 2 - 3 %, never proven 87 - 98 % (usually not a mate at all). 28 - 38 % of the captures promote and reach a
  different board. F1's oracle answers 45 % of these questions from its table and 8 % by pure-mate dominance; of the
  first questions it reads, the near drop had no proof 92 % and only an impure proof (a useless drop removed) 8 %.
  Prefilling near-drop proofs could reach at most about 3 % of post-capture positions in KH and none in F1.

The record (scripts, answers, the removed patch) is in TSUME's `reports/work/kh-fork-1130/drop-distance/`. Kept from
this work: test_batch check 25 (issue-15 positions under rulef 1 / 2 / 0) and `pvOracle` (positions F1's oracle read
itself) in rulef=1 answers.

### rulef=1 bounded questions on a position with no mate at all (branch `tsume/f1-nomate`, 2026-12-02)

A maxlen / targetLen question under rulef=1 runs F1 even when the F2 search found no mate within the bound (F1
removes useless interpositions, so F2's "not within L" is no bound for F1). F1's oracle then had to refute the whole
tree up to L itself: on cycle-set row t3-0003c9e4 after `2f2e` (no mate: rulef=0 nomate in 24,336 nodes), `maxlen 40`
used the whole 20 M F1 budget and answered `unknown`, and a `multipv=all maxlen=41` listing at the row's root left its
4 non-mating checks `unknown` (87 s).

Fix: when the F2 search did not prove the root and the bound is at least 17 (`kF1RootNomateMinBound`), RuleF1Solve
first searches the root under F2 without a length bound for at most 200,000 nodes (`kF1RootNomateNodes`). A no-mate
that is not a repetition (or one already in the table) answers status / within / below = no, i.e. `notWithin`: rule F
changes only lengths, never whether a mate exists, and F2 only prunes defender drops, so an F2 no-mate is a real
no-mate. The example now answers `notWithin` with 1,609 F1-phase nodes; the listing refutes all 4 checks. Below 17
plies F1 refutes by itself more cheaply: trying the shortcut on every bounded question (the region's MultiPV listings,
maxlen 11 or less) doubled their nodes on the cycle set (regionCorrect 0.51 M -> 1.16 M per row), because checks that
mate beyond L spend the whole 200,000. test_batch check 26 keeps the example; the cycle set (current driver) is
unchanged row by row (PASS 128, identical questions and nodes), the f1-testset-v2 gate is unchanged (its questions
have no bound).

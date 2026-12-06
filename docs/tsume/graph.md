# Solution graph output (`"graph": true`), 2026-12-06

Branch `tsume/graph` (from `tsume/mt-line` 1afd73b2). Goal (owner, 2026-12-06): KomoringHeights emits the solution graph
TSUME's catalogue stores, so that rows only KH can solve (long mates, the dakai-extend children, the stage-3 sound rows)
can become positives without a second solve by TSUME's Rust `tsume-solver`. Stage 1 (this branch) is what a positive row
needs; stage 2 is the difficulty rating that reads the graph.

Reference: TSUME's Rust solver 1.9.1 (d254f67e): `construct.rs` (the graph from bounded questions), `exact.rs`
(`SolutionFacts`, `designated_main_line`, `main_line_paths`, `has_final_move_alternative`, `prune_solver_graph`,
`selected_reply`, `complete_defense_coverage`), `features.rs`, `stages.rs` (`published_solution`,
`pruned_graph_to_json`), `stored_paths.rs`. Catalogue side: TSUME `tools/catalog` (`schema.py`, `record.py`,
`mainpaths.py`, `futile.py`, `negshape.py`) and `docs/catalog/INGEST.md`.

## 1. What the catalogue needs

### 1.1 For a row to be positive

`schema.CLASS_SQL` (the column `class`) is `positive` when

- `has_yozume = 0` and `rule_f_verdict = 'pass'` (1-ply: NULL also) and `reduce_status IN ('minimal', 'reduced')`:
  the judgement and the reduction (TSUME's KH driver already gives these for KH-only rows);
- `sol_defense_verified = 1` and `sol_graph_root IS NOT NULL`: read by triggers from the stored `solution` text
  (`$.defenseCoverageVerified`, `$.graph.root`; `sol_has_graph` = the text holds a graph, `ingest.NO_GRAPH_SQL`).

The record side is the same (`record.class_of`): status `sound`, reduce `minimal` / `reduced`, a `solution` object with
`defenseCoverageVerified: true` and a non-null `graph.root`. `record.validate` asks of a solution only: exactly one of
`solution` / `solutionAbsent`, not the stub `{"matePly": n}`, `matePly` equal to the record's. Rows stored without a
graph hold the stub; a record that brings a solution fills it (ingest stage `hsol`, INGEST §1 item 10 and §3). A
negative keeps no graph, except a reducible row that passes the gate and whose main line is in the graph's Π (INGEST
§1 item 13, `negshape.record_may_keep_graph`). Minimality claims need their proof in the record (`reduce.minimality`
`verified`, INGEST §1 item 9); that is the reducer's business, not the graph's.

So the minimum is the graph with every defender move answered (`defenseCoverageVerified`), whose Π holds the row's
main line. Everything else in `solution` feeds columns or the rating.

### 1.2 Columns read from the graph

| Column | From | Definition |
| --- | --- | --- |
| `sol_has_graph`, `sol_graph_root`, `sol_defense_verified` | `solution` text (triggers) | `graph` present, `graph.root`, `defenseCoverageVerified` |
| `n_main_paths`, `has_final_alt` | `tsume-solver main-line-paths` on the stored graph (`mainpaths.fill`; `mainpaths.py` is its Python port) | `|Π|` of the main-line region R (cap 512, NULL over it); an attack node of R at distance 1 with two or more correct moves |
| `has_futile_interposition` | `$.features.numberOfUselessInterpositions` (`futile.py`) | 1 when the complete graph flags a 無駄合 |
| `stats_nodes` | `$.stats.nodes` | solver nodes (implementation-dependent) |
| rating (`DIFFICULTY_MODEL_VERSION` 4-7) | `stats.nodesProof` + `nodesKind` table (model 4-6); T' / W' of the graph (model 7, TSUME `docs/experiments/difficulty-solution-size/`) | stage 2 |
| `n_captured_promo_alt` | `solution.capturedPromoAltNodes` | a judgement fact of rule B (merged promotion twins), not of the graph |
| HF v5 tree config | the whole `solution` | published as stored |

## 2. The stored graph, and how KH builds it

The stored graph is Rust's `prune_solver_graph` of the construction graph `T` (`construct.rs`), written by
`pruned_graph_to_json`. `T` is a deterministic function of the answers to bounded questions "does this position mate
within b rule-F plies?" (rule F classical, F1 + F2). KH has the same oracle (`rule_f1.hpp` `Oracle::Mate`, the credit
oracle ported from Rust, length parity 2,192 / 2,192 and 3,575 rows), so `solution_graph.hpp` ports the builder on top
of it instead of reading KomoringHeights' df-pn table:

- **Attack node** (length d, remaining bound r = max_ply - depth): every check, USI order. A check whose child mates
  within d - 1 is correct (`MATE`, distance d, child built). Any other check is `MATE` with its exact length (when it
  mates within r - 1) or `REFUTED`, without a child, carrying the reply the runtime plays (`escape`: the first reply in
  USI order that is not mate within r - 2, with Rust's credit-line order; `longest_resistance` for a longer mate).
- **Defence node**: every legal reply (`MoveList<LEGAL_ALL>`, USI order), so **every defender move is present**. Rule
  F's flags as Rust records them: F2 (`rule_f::IsFutileDrop`) at an all-drop node, F1 at a credit line (a drop is
  useless when a capture form's position mates within `dist_other`, the exact longest other reply). Every reply that is
  not useless gets its exact length and its child attack node built at that length: an attacker answer to the mate
  length for every defender reply. A reply that does not mate at a MATE node aborts the build (`inconsistent`).
- Nodes are shared by (remaining bound, position key), Rust's memo key, so node ids (`n<i>` in build order), the
  transpositions (`stats.cacheHits`) and the preorder of the stored map are Rust's.
- `max_ply` is the row's mate length (the F1 length of the question): the stored graphs of sound rows have
  `stats.maxPly = matePly`, and the wrong checks' recorded lengths depend on it.

Then, on the built graph: Amari / P(m) / Clean and the designated main line (`DesignatedLine`, Rust step 1 counters and
step 2 walk), `complete_defense_coverage` (every MATE defence node reached through MATE moves records exactly the legal
replies), and the pruned JSON (`SolutionJson`): the solution tree, every check at each attack node with its recorded
reply, every defence reply except rule F's 無駄合 and the 変同駒余り replies outside P(m).

**Evicted table entries (GC).** The builder never reads KomoringHeights' table for an answer. Every question goes to
the oracle; its shortcuts may answer "mate within b" from a KH proof in the table (sound: an F2 mate within b is an F
mate within b) and "no mate" from a KH disproof without length bound, and otherwise the oracle searches. An entry the
GC evicted is therefore searched again, within the question's budget: the "re-search subtrees with a budget" option.
Pinning proof entries was not needed and would not suffice (F1 lengths differ from F2's, which is what the table
stores). The oracle's own table is cleared when full, which changes cost only.

**Main line.** The graph's designated main line must equal the answer's `pv` (MainLine, the line TSUME's driver
already uses). Both are the same reading of the same oracle answers; a difference is reported as
`graphError: "mainLineMismatch"` and no graph is written. KH's main line is therefore an element of Π by construction.

**Thread count.** The graph is built on thread 0 only, after the main line: thread 0 stops the helpers of `threads=N`
and waits until every helper has left its job (`WaitHelpers`) before the graph phase starts, so a helper's tail is
counted in `pvNodes` as in a question without `"graph"` and never in `graphNodes` or the graph budget. It reads the
oracle table the main line filled, so its answers are those of one thread.

**110-move overflow.** A truncated move list makes the graph unusable. An overflow met only in the graph phase gives
`graphError: "overflow"` and leaves the main line's answer as it is (the main line's own overflow keeps its old
handling: the F1 answer is dropped).

## 3. Batch protocol

Question field `"graph": true` (default false). It needs `rulef=1` and no `multipv` (else the line is an error), and an
attack root (attacker to move). The question's `nodes` is the graph phase's budget too (the search, the F1 phase and
the graph each get it). Answer fields, after `pvNodes`:

- `graphNodes`: KomoringHeights' nodes of the graph phase (not in `nodes` or `pvNodes`; those are unchanged by the
  request);
- on success, `graphSize` (nodes of the complete built graph) and `solution`: the Rust `Solution` object, same field
  names, order and semantics:
  `matePly, uniqueFirstMove, firstMove, yozumeAllowed (false), attackerBranchNodes, maxAttackerBranching, graph,
  stats {nodes, cacheHits, budgetExhausted (false), maxPly, exhaustiveWithinBound (true), nodesNonFutile,
  nodesKind: "kh"}, defenseCoverageVerified, features {...}`;
- otherwise `graphError`: `budget` (the graph phase ran out of `nodes`; also the oracle's depth margin, `kDepthMax`
  - 16, which no budget overcomes and which a sound row of at most a few dozen plies never meets), `nodeCap` (more
  than 200,000 graph nodes), `inconsistent`, `noMate` (no mate proven), `mainLineMismatch`, `noCanonicalLine` (the F1
  phase gave no minimal canonical line), `noF1` (the search stopped unresolved before the F1 phase), `overflow` (more
  than 110 moves at a node), `defenceRoot`.

Differences from Rust's object, by design:

| Field | KH | Why |
| --- | --- | --- |
| `stats.nodes`, `features.totalSearchNodes` | KH nodes of the graph phase | implementation counts, like Rust's own prober kinds |
| `stats.nodesKind` | `"kh"` | a new kind: no rating table maps it yet (stage 2) |
| `stats.nodesProof` | absent | Rust's prober count; stage 2 |
| `capturedPromoAltNodes`, `distantDrops` | absent | rule B's merged twins and distant drops are judgement facts; TSUME's driver judges rule B and must write them |
| `firstMove` with several correct root moves | the smallest main-line key | Rust's choice on a merged root, the only way a sound row has several |
| `features.inertPieceCount` | 0 | rule G is the driver's; a sound row has none |

Everything else is the graph's and equals Rust's (section 4).

**Size and memory.** The stored JSON is about 230-260 bytes per stored node (sfen, moves with USI, outcome, distance,
reply). The complete graph lives only during the build: per node one sfen string, the move list (about 48 bytes a
move) and a memo entry. Measured in section 5.

## 4. Parity (2026-12-06)

`tsume-tools/graph_parity.py`: KH answers with `"graph": true` (rulef=1, post=MinLength, pv=canonical, 20 M nodes,
hash 256, one thread) against Rust records: given ones, or a fresh `tsume-solver` 1.9.1 `validate` + `solve
--max-ply <matePly> --node-budget 20M` with `TSUME_RULE_B_DEEP_CAP_FOR_TESTS=1` (rule B's deep questions off: no graph
changes, only which records keep one, accepted or rejected by rule B alone). Results in section 4.1.

The construction has no free choice: every correct move is built, every reply is built, the wrong checks' replies follow
fixed USI rules. So the comparison is exact (node ids included), not set-level; set-level comparisons are only needed
for graphs from Rust's full-width search (`solve-sfen`), whose node ids differ (structure comparison, ids-free).

### 4.1 Results

| Set | Pairs | exact | structure | defence walk | Π (mainpaths.py) | main-line-paths (Rust) | futile | features / header / stats | catalogue |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| bench200 sound ≤ 11 plies (given Rust records, S-814e010) | 80 | 80 | 80 | 80 | 80 | 80 | 80 | 80 | positive 80 |
| cycle set v10 + f1-testset-v2, ≤ 11-ply attack roots (fresh Rust 1.9.1) | 2,417 | 2,417 | 2,417 | 2,417 | 2,417 | 2,417 | 2,417 | 2,417 * | positive 2,406, 11 skipped (yozume) |

"exact" is the pruned graph compared node for node, ids included; "catalogue" is `record.validate` + `class_of` with
the KH solution in place of Rust's, counting only problems the KH solution adds. Every pair has
`defenseCoverageVerified: true`. Π sizes: multiple 1,676, single 741; futile flag 1,978 / 0 439; `has_final_alt` 1 on
1,023.

\* The 11 rows Rust's rule B rejects (yozume, kept by `TSUME_RULE_B_DEEP_CAP_FOR_TESTS` only for the graph) differ only
in the documented fields: `stats.nodesNonFutile` (Rust omits it on a rule-B rejection) and on 3 of them `firstMove`
(several correct root moves not merged as twins: Rust takes the first in its order, KH the smallest key). A sound row
cannot have either.

Rows without a pair (2,452 asked): KH `graphError: budget` 2 (the graph phase needs more than 20 M nodes; Rust built
one of them), KH not mate within the question 7, Rust no graph 27 (rule C / G defects: koma-amari 15, inert piece 8,
both 3; one Rust budget-out), one mirrored yozume row whose tied main lines differ by orientation (`mainLine` not
equal; Π holds both).

Cost of the graph phase on the broad set (KH nodes, median by length): 3 plies 97, 5 plies 392, 7 plies 2,244, 9
plies 11,774, 11 plies 55,563 (the main line's `pvNodes` median is about 12 K-41 K). Stored graph size, median: 6 /
12 / 23 / 35 / 57 nodes; max 3,698.

**Rejected arm (measured, 2026-12-06).** Asking `KnownNomate` before the wrong-check refutation search (to answer "no
mate" from the table first) gave identical solutions on 1,049 rows of 9-11 plies but graph nodes 208.05 M -> 301.03 M
(+45 %) and time 293.9 s -> 360.2 s. Not adopted; the code is gone.

### 4.2 A path-dependent disproof in the F1 shortcut (found by the graph, fixed here)

The first broad run had one row whose build aborted (`inconsistent`): `9/9/9/9/5+R3/5R1+LB/4B4/7Lk/9 b
4g4s4n2l18p 1` (11 plies). At depth 5 of the walk the oracle answered "not mate within 6" for
`9/9/9/9/5+R3/7+L1/4B2B1/9/5R2k w 4g4s4n3l18p 1`, which mates in 6 (Rust, and KH on a fresh question), and the
escape search then found no refuting reply. Cause: the oracle's shortcut answers "no mate at any length" when the
table's longest disproven length is the maximum, and it read that length with `TranspositionTable::Query::
FinalRange()`, which also merges the repetition table's disproofs for the current path key. A repetition disproof
depends on the path (the same position mates from another path), so it is not a fact about the position. The main
line never met it on the parity sets; the graph walks many more paths. Fix: `FinalRangeWithoutRepetition()` (the
same read without the repetition table) for the shortcut, the Nomate hook and the root no-mate check of
`RuleF1Solve` (the move-ordering hint keeps `FinalRange()`: order only). The row is in `tests/graph-golden.jsonl`
(check 33).

### 4.3 Codex review (gpt-5.6-sol, medium, one round, 2026-12-06)

| # | Finding | Done |
| --- | --- | --- |
| 1 (high) | an overflow met only in the graph phase dropped the F1 answer (the caller cannot tell the phases apart) | fixed: the graph phase checks the flag itself, gives `overflow`, clears it |
| 2 (medium) | helpers still running when the graph starts: their tail counted in `graphNodes` / the graph budget | fixed: `WaitHelpers()` before the graph phase |
| 3 (medium) | an `unknown` search before F1 was reported `noMate` | fixed: `noMate` only for a proven no mate, else `noF1` |
| 4 (low) | `JsNumber` used C++ `to_chars` shortest form ("1e-04"), not serde_json's (ryu) thresholds | fixed: plain decimal for 1e-5 <= |v| < 1e16, else `d.dde-N` (graph counts are integers or means near 1, so no golden changed) |
| 5 (low) | the oracle's depth margin is reported as `budget` | documented (section 3) |

Missing tests it listed that are not added: graph-only overflow (no position known; constructing one is a search of its
own), threads=4 graph-on against graph-off `pvNodes` (the helper tail makes `pvNodes` vary between runs at threads=4,
so equality cannot be asserted), unit tests of `FinalRangeWithoutRepetition` and `JsNumber` (the fork has no C++ unit
test harness; the repetition row in `graph-golden.jsonl` covers the former end to end).

Seen while checking: check 32 failed once in a full run (`2-eff2`, `rulef=2` `pv=canonical` at threads=4:
`unknown` with the budget unspent). The same question asked 40 times at threads=4 gives `unknown` 4 times on the
`tsume/mt-line` build and 2 times on this branch; one thread always gives mate 5. It is a `tsume/mt-line` issue
(rule F2, untouched here), left to that branch.

## 5. Overhead (unofficial)

Rough, one run each, not a benchmark (owner PC 5950X with other jobs running, one thread, hash 256 MB, one process
per row and arm, `tsume-batch` peak working set). `plain` is the same question without `"graph"`.

20 dakai-extend children (4 per length, 7-15 plies, 20 M nodes):

| Plies | plain ms (mean) | graph ms (mean) | graph nodes (median) | stored JSON (max) | peak memory added (max) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 7 | 6 | 6 | 131 | 4 KB | 0 MB |
| 9 | 19 | 22 | 2,487 | 6 KB | 7 MB |
| 11 | 142 | 200 | 54,325 | 13 KB | 11 MB |
| 13 | 14 | 123 | 48,859 | 28 KB | 29 MB |
| 15 | 61 | 434 | 395,979 | 65 KB | 46 MB |

All 20 built a graph whose main line is KH's (no `graphError`). Mean stored JSON 14 KB. Weighted by the 12,470 dakai
rows (7: 327, 9: 3,627, 11: 3,951, 13: 2,996, 15: 1,569) that is about 0.5 h of one thread for the questions with the
graph (0.3 h more than without), plus process and table setup, and about 180 MB of solution text before the
catalogue's zstd. The tail is in the 15-ply rows (the longest of the 20: 835 ms, 1.0 M graph nodes).

Six stage-3 sound rows (5, 5, 9, 9, 13, 13 plies, 100 M nodes): five built a graph (graph nodes 150-26,184, at most
45 ms over plain); one 13-ply row gave `noCanonicalLine` after 236 s (the F1 main line itself did not
finish within the budget; the graph phase never started). So for the 188 stage-3 rows the graph adds little; the
cost is the main line, which those rows already pay. Rows whose line does not finish need a larger budget (the
budget ladder) before a graph is possible.

## 6. Stage 2 (not done)

- Rating: `stats.nodesKind: "kh"` has no table in TSUME's rating (`tools/release/rating_m5b.py`, model 4-6 read
  `nodesProof`); model 7 (T' / W' from the stored graph, rule-C hand-exhaustion pruning) can read the graph as it is.
- `capturedPromoAltNodes` and `distantDrops` from the driver's rule-B judgement (or a KH port of
  `is_merged_promotion_twin` / `distant_drop_merge`); `n_captured_promo_alt` reads the former.
- HF columns that read `features` (all graph counts are already Rust's).
- TSUME's KH driver (`tools/rejudge-kh`): ask `"graph": true` on sound rows (the question on the record's canonical
  sfen, rulef=1, post=MinLength, pv=canonical), write `solution` into the record, and route `graphError` rows to the
  budget ladder or leave them without a graph (they stay non-positive).

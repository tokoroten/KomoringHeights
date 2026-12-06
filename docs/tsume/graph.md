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

**Thread count.** The graph is built on thread 0 only, after the main line (the helpers of `threads=N` stop when
thread 0's main line is done). It reads the oracle table the main line filled, so its answers are those of one thread.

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
- otherwise `graphError`: `budget` (the graph phase ran out of `nodes`), `nodeCap` (more than 200,000 graph nodes),
  `inconsistent`, `noMate`, `mainLineMismatch`, `noCanonicalLine` (the F1 phase gave no minimal canonical line),
  `noF1`, `overflow` (more than 110 moves at a node), `defenceRoot`.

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

(filled in below)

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

## 5. Overhead (unofficial)

(filled in below)

## 6. Stage 2 (not done)

- Rating: `stats.nodesKind: "kh"` has no table in TSUME's rating (`tools/release/rating_m5b.py`, model 4-6 read
  `nodesProof`); model 7 (T' / W' from the stored graph, rule-C hand-exhaustion pruning) can read the graph as it is.
- `capturedPromoAltNodes` and `distantDrops` from the driver's rule-B judgement (or a KH port of
  `is_merged_promotion_twin` / `distant_drop_merge`); `n_captured_promo_alt` reads the former.
- HF columns that read `features` (all graph counts are already Rust's).

# Options of the fork: inventory and the 2026-12-18 pass

Owner rule (TSUME, 2026-11-30 and 2026-12-02): an option stays only when a real caller switches it in normal use;
a measured winner becomes the code and the old path is deleted; a loser is deleted and its record stays in TSUME's
reports; every option that stays is reached by a test. The first pass (2026-12-02) is in `README.md`, "Options
pruned". This file is the second pass (owner 2026-12-18: 「使ってない起動フラグがあったら整理していきなさい」), on top of
`tsume/astra-1212` (48fbbefe = the production build f12d84ba plus the Astra preventive fixes).

Callers looked at: TSUME's re-judge driver `tools/rejudge-kh` (driver 10, ffa74746: `engine.py`, `judge.py`,
`rule_g.py`, and the kits that copy it under `D:/tsume-data/*/driver`), its preflight scripts (the graph probe
`judge.GRAPH_PROBE`), TSUME's Rust solver (`tools/tsume-solver/src/rule_b_oracle.rs`, `solve --rule-b-oracle`), the
M18 evaluation kit (`tmp/m18eval`, through the driver), the ood-gen kit (through the driver), and this fork's
`tsume-tools/`. No caller outside the driver and the Rust oracle starts KH.

## Before and after

| Kind | Before (48fbbefe) | After | Removed |
| --- | ---: | ---: | --- |
| `tsume-batch` arguments | 12 | 8 | `ufz`, `multipv`, `maxlen`, `pv` |
| question fields (input) | 13 | 13 | — |
| USI options added by the fork | 1 | 0 | `ExactNodesLimit` |
| USI commands added by the fork | 1 | 1 | — |
| compile-time switches | 1 | 0 | `KOMORI_VERIFY_ESCAPE` |
| Makefile targets added by the fork | 1 | 0 | `profuse-keep` (the Makefile equals upstream's again) |
| total | 29 | 22 | 7 |

Scripts removed with them: `tsume-tools/pgo-linux.sh`, `pgo_ab.sh`, `select_pgo.py`.

## `tsume-batch` arguments (after)

| Argument | Default | What | Who sets it | Test |
| --- | --- | --- | --- | --- |
| `hash` | 1024 | MB of the table | driver (256 / 4096 / 8192 by stage), Rust oracle | every check |
| `nodes` | 0 (unlimited) | default budget of a question | driver, Rust oracle | check 2 (exact limit) and most others |
| `rulef` | 0 | default rule F of a question (the question's `rulef` wins) | Rust oracle (`--rule-b-oracle-rulef`); the driver sends it per question | checks 7, 9 (rulef=3 refused), 19 |
| `threads` | 1 | search threads of a question | driver stage 3a / 3b (Mac, mt-line), Rust oracle (`--rule-b-oracle-threads`) | checks 8, 32, 33 |
| `in`, `out` | stdin / stdout | question and answer files | `parity_rust.py`, `graph_parity.py`, `bench_m1.sh`, `paired-linux.sh` | check 35 (new) |
| `probefloor`, `probepernode` | 256M / 256 | the probe cap (`search_monitor.hpp`), reset after the batch | test hooks only | checks 30, 31 |

`rulef` stays only for the Rust oracle, which starts KH with `tsume-batch hash= nodes= rulef=` and is still a flag of
TSUME's solver. When the solver's `--rule-b-oracle*` flags go (TSUME's solver flag cleanup), `rulef` can become a
question field only, like the four removed here.

## Question fields (unchanged)

| Field | Who sends it | Test |
| --- | --- | --- |
| `id`, `sfen`, `nodes` | driver (every question), Rust oracle | every check |
| `moves` | driver (rule G's legality question, `ruleGLegal`) | checks 4, 9b, 23, 34 |
| `rulef` | driver (1 for lengths and lines, 0 for rule B's verdicts) | checks 9, 16, 17, 20, 21, 25 |
| `post` | driver (`MinLength` on length questions) | checks 9, 10, 24, 27, 28 |
| `ufz` | driver (rule B's relaxed listing, uchifuzume filter) | checks 12, 13, 19, 23, 27 |
| `multipv` | driver (rule B's listings, `regionCorrect`, `ufzFilter`) | checks 13, 15, 27 |
| `maxlen` | driver (region, yozume cap, rule G) | checks 15, 17, 19-21, 26, 28 |
| `pv` | driver (`canonical` on main lines, `acceptedLine`, the graph) | checks 14, 31-33 |
| `listMoves` | driver (`regionReplies`, rule G) | checks 14, 34 |
| `keepTable` | driver (every question of a row but the first) | checks 27, 28, 34 |
| `graph` | driver (sound rows' solution, preflight probe) | check 33 |
| `checkDepth` (added 2026-12-18, branch `tsume/checkdepth-1218`) | driver (`item_run.py`, no-mate rows: one question per row) | check 36, unit tests `CheckDepthTest` |

## `checkDepth` (2026-12-18)

Owner 2026-12-18: for a proven no-mate, also say how long the attacker can keep checking (a no-mate whose root has no
check is worthless as a training negative; a deep one "looks mateable but is not"). The question
`{"sfen": ..., "checkDepth": <ply cap>, "nodes": <budget>}` runs `source/engine/user-engine/check_depth.hpp` instead of
the mate search. It does not use KomoringHeights' search or table (a `keepTable` question after it sees the table the
question before it left; check 36), and it ignores `rulef` and `post`; `ufz` applies (pawn-drop mate is illegal unless
allowed). `multipv`, `graph`, `maxlen`, `pv` and `listMoves` with it are errors, and so is a defence root.

Definition. k = the largest number of consecutive attacker checks the attacker can force, the defender replying to keep
it small. Attacker moves: every legal check (drops, promotions and non-promotions; pawn-drop mate excluded); when the
attacker's own king is in check, its legal evasions that give check. Defender moves: every legal evasion (futile
interpositions included: rule F does not apply). A check with no evasion is mate, worth +infinity. k = 0 when the
root has no legal check; `checkPly` = 2k - 1 (0 when k = 0).

Repetition. A position (board, hands, side to move: `Position::key()`) equal to one earlier on the current path, the
root included, ends the line, and the move that reached it is not counted (連続王手の千日手 is forbidden for the
attacker; a defender's reply that repeats ends the attacker's run the same way). Example (check 36): on
`1k1s5/9/9/R8/9/9/9/9/9 b - 1`, R8d K9b R9d K8a is the root again, so k = 2; without the rule the rook goes on.

Search. Iterative deepening on d = 1, 2, ...: P(d) = "the attacker can force at least d checks", a depth-first AND/OR
search (mate counts as any number). The answer is the largest d proven; `exact` when P(d + 1) was disproven. Caps: the
ply cap (k <= (cap + 1) / 2, 32 at 63) and the question's `nodes` (positions entered by a move, over every iteration;
0 = unlimited, and the table then has no bound either). One thread, node budget only. When P((cap + 1) / 2) is
proven (`capped`), a second search with the remaining budget asks whether the attacker can force mate within that many
checks (`mate`).

Table and GHI. Only disproofs are stored ("P(d) false for every d >= ub" per position; for the mate search "no mate
within d checks for every d <= lb"), and only when the disproof used no repetition with a position above the stored one
on the path (a repetition with the position itself or below it belongs to its own subtree). Such a disproof holds on
every path: another path only adds ancestors, i.e. more repetitions, which only cut attacker lines. Proofs are not
stored (a proof found on one path may run through a position that is an ancestor on another path); they are found
again in each iteration, and only the last proving check of an attack position is kept as a move-ordering hint. The
answer is therefore the exact path-dependent value of the definition; `CheckDepthTest` compares it with a search
without table that follows the definition literally (fixed positions and 120 random small positions at caps up to 7,
three of them changed by the repetition rule).

Answer: `{"id", "verdict": "checkDepth", "rootSfen", "plyCap", "checks", "checkPly", "exact", "capped", "budgetOut"
(the budget stopped P(checks + 1), or the mate search), "mate", "nodes", "table" (disproofs stored), "ufz" (only when
allowed), "ms"}`. `checks` is a lower bound unless `exact`; with `capped` it is the cap.

## Removed on 2026-12-18 and why

| Option | Class | Why it goes | What replaces it |
| --- | --- | --- | --- |
| batch `ufz=`, `multipv=`, `maxlen=`, `pv=` | unused duplicates | defaults of question fields; no caller sets them (the driver and the Rust oracle send the fields per question); only test_batch.py and `parity_rust.py` (`pv=canonical`) used them | the question fields. test_batch's `run_batch` and `parity_rust.py` put a `key=value` word of these into every question instead (as they already did for `post`); check 9 asserts that the removed arguments stop the batch |
| USI option `ExactNodesLimit` | always on where used | `tsume-batch` set it to true on entry and restored it on exit; no caller ever sent `setoption ExactNodesLimit`; the upstream PR branch `upstream/exact-nodes-limit` keeps its own copy | the batch sets `EngineOption::exact_nodes_limit` directly and clears it on exit (before: through the USI option and `Reload`). Same switch, same places |
| `-DKOMORI_VERIFY_ESCAPE` | one-off verification build | re-checked the F1 oracle's cheap leaves (king escape, `mate_1ply`, early F2 stop) against the old path and aborted on a mismatch; no build script or test defines it. The check was run once: 2,049 main-line questions, no mismatch (commit f3becedb's message) | nothing (the record stays in f3becedb) |
| Makefile `profuse-keep`, `pgo-linux.sh`, `pgo_ab.sh`, `select_pgo.py` | failed experiment | PGO was measured on 2026-12-01 and not adopted (median per-question ratio 1.008, inside the spread 0.93-1.12; TSUME `reports/work/kh-fork-1130/STATUS.md`, "測定 2"). The production builds use no PGO (README, "Linux build") | nothing |

None of the removed paths was taken by a production question: the four batch arguments were never sent,
`ExactNodesLimit` keeps its value (on in the batch, off outside), the debug blocks were compiled out, and the PGO
target was never built for production. Answers, node counts included, are therefore unchanged; the comparison
is below.

## Kept although measurement-flavoured

- `probefloor` / `probepernode`: test hooks. Without them the probe cap cannot be placed inside the shortening or
  the F1 / canonical oracle within a test's time (checks 30, 31). They are reset after the batch.
- `in` / `out`: used by the parity and measurement tools; cheap, and now checked (check 35).
- `post: "UpperBound"` and `pv: "kh"`: values of upstream's own settings (`PostSearchLevel`, KomoringHeights' PV),
  not fork switches.
- `TEST_BATCH_ONLY` (environment of `tsume-tools/test_batch.py`): selects a subset of the regression checks; not an
  engine option.

## Verification (2026-12-18)

Builds: `build/win-old` (48fbbefe, sha256 976dab86...) and `build/win-new` (this branch, sha256 27295443...),
llvm-mingw, `tsume-tools/build.sh win`, PC (5950X) at BELOW_NORMAL beside the running DK job. TSUME's driver: worktree
`E:/GitHub/tsume-wt-flagclean` (branch `wip/flag-cleanup-1218`, driver 10 ffa74746 plus its own flag pass).

| Check | Result |
| --- | --- |
| upstream unit tests (`tsume-tools/test-upstream.sh`, win) | 313 / 313 PASSED |
| `tsume-tools/test_batch.py` (checks 1-35, new build) | RESULT PASS (check 9 now also refuses `ufz=`, `multipv=`, `maxlen=`, `pv=`; check 35 new) |
| removed arguments by hand | old build answers `ufz=allow`, `multipv=3`, `maxlen=5`, `pv=canonical`; new build stops with "bad tsume-batch argument"; `setoption name ExactNodesLimit` is "No such option" on the new build |
| driver pytest (`TSUME_KH_EXE` = new) | 285 passed, 6 skipped (the skips need `TSUME_SOLVER_EXE`) |
| DK preflight (`m18-dk-refresh-1218/preflight.py`, graph probe) | OK on both builds |
| cycle set (148 rows, `cycle.py`, 6 workers each) | PASS 129 -> 129, rows whose questions or nodes differ 0; `records.jsonl` equal row by row except `kh.engine.exe` (the path) and the build id; unknowns and errors byte-identical |
| uchifuzume fixtures (`compare.py fixtures`, 394 rows) | 359 rows judged (35 over 11 plies excluded by the admission rule): records, unknowns (2) and errors byte-identical apart from the build id and exe path; questions 15,500, nodes 291,559,001, pvNodes 264,766,869 on both |
| bench200 (`compare.py bench --line reference`) | 195 rows: records, unknowns (17) and errors identical as above; questions 8,198, nodes 613,279,312, pvNodes 141,638,077 on both |
| test3 part (`compare.py finder --from-selection`, first 300 rows by hash of the 2,000-row `finder-2k-le11` sample) | 300 rows: records, unknowns (15) and errors identical as above |

Node counts: no difference anywhere (questions and nodes per row equal on the cycle set, and every record field
including `nodes` / `pvNodes` equal on the other sets). None was expected: no removed path was on in a
production question.

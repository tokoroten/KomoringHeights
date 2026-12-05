# Multi-threaded main line (`rulef=1` and `pv=canonical` with `threads=N`), 2026-12-06

Branch `tsume/mt-line` (from `tsume/hang-1203` a600aa70). Owner order 2026-12-06: the main-line question must be able
to spend a large node budget with N threads that share one table, instead of one table per single-thread process
(stage 3 of TSUME's re-judge ran 44 single-thread processes at about 12 GB each, and a 1G-node main-line question did
not finish within the 1,800 s per-call watchdog).

## 1. Why the main line was single-thread only (a600aa70)

| Where | What |
| --- | --- |
| `user-search.cpp` `tsume_batch_cmd` | a `rulef=1` question with `threads != 1` is answered `error` ("rulef=1 needs threads=1"); `g_canon_mode = canonical && threads == 1` |
| `user-search.cpp` `Thread::search` | `RuleF1Solve` (F1 and `pv=canonical`) runs only when `Threads.size() == 1`, on thread 0, after the df-pn |
| `rule_f1.hpp` `Oracle` | the credit oracle's table (`table_`, per position: least bound proven mate, greatest bound refuted), the pure-mate dominance table and the move-list cache are plain `unordered_map`s owned by one `Oracle` object; `MainLine` (the graph) is per object |
| `komoring_heights.cpp` `RuleF1Solve` | the oracle's shortcuts bound each KomoringHeights call (`ProveWithin`, 1,000 / 2,000 / 200,000 nodes) by moving the **shared** monitor's node limit (`SearchMonitor::SetMoveLimit`). With several threads that limit would cut the other threads' searches, and threads other than 0 never compare node counts in `ShouldStop` (only `stop_` and `Threads.stop`), so a helper's call would not stop at its cap |
| `Thread::search` | the helper threads of the df-pn keep searching until thread 0 has returned from `Thread::search`, i.e. through thread 0's whole F1 phase |
| `regular_table.hpp` | the used-entry log (clear only the entries used since the last clear) is single-thread; with N threads the table is cleared in full |

Where the cost is: in stage 3 the main-line question is F1-bound. Example (LAUNCH-s3 §6.2, one 13-ply row, 8 GB table):
`nodes` (df-pn and shortening) 0.8 M, `pvNodes` (F1 oracle and main-line build) 150 M. KomoringHeights' own
multi-threaded df-pn already exists (`threads=N` for rulef 0 / 2) but the F1 phase is the part that has to run on N
threads.

## 2. Design

The smallest sound change keeps the single-thread algorithm as the source of every answer and adds helpers that only
fill a shared table with exact facts (a "lazy SMP" of the F1 phase with ABDADA-style deferral):

1. **Search phase**: unchanged; with `threads=N` it is KomoringHeights' own shared-table df-pn, as for rulef 0 / 2.
2. **After the df-pn** thread 0 stops the helpers' df-pn (a helper-only stop flag in `SearchMonitor`) and waits until
   every helper is parked in `KomoringHeights::HelperLoop`. Then it runs the F1 / canonical phase as before.
3. **F1 / canonical phase with N threads** (`RuleF1Solve`):
   - `OracleShared` holds the oracle's position table, the pure-mate dominance table and the move-list cache, in
     `S = 256` shards with one reader-writer lock each (`S = 1` and no locking with one thread, so one thread behaves
     byte for byte as a600aa70: the same caps, the same clear-when-full points).
   - Thread 0 runs exactly the single-thread `MainLine::Solve` with its own `Oracle` over the shared table. Its
     result is the answer.
   - Each helper runs the same `MainLine::Solve` on its own copy of the root (its `rootPos`) with its own `Oracle`
     over the same shared table, and its result is thrown away. It stops when thread 0 is done (or the budget is).
   - ABDADA deferral (only with N > 1): an oracle node under evaluation by any thread is marked busy (a lock-free
     array of 2^16 counters indexed by the key; a collision only defers a child); when a thread iterates the
     children of an attack or defence node it first skips children that are busy, and comes back to them in a
     second pass (by then usually answered from the shared table). So the threads spread over the children of the
     full-width refutations instead of walking the same subtree.
   - Answers found by other threads cut work (only with N > 1): before each child a node looks up its own
     (position, bound) in the shared table and returns the fact if another thread wrote it; every 256 oracle calls
     a thread also looks up the ancestors on its path and, when one is answered, unwinds to it (the calls in
     between return unknown at once, never stored) and returns the remembered fact there. Without this, thread 0
     kept refuting a check of a node another thread had already proved through a different check.
   - The shortcut caps become thread-local: `tl_local_move_limit` against the calling thread's own node counter,
     checked in `SearchMonitor::ShouldStop` for every thread. The shared limit stays the question's budget, counted
     over all threads (`Threads.nodes_searched()`), so `nodes` is one budget for the question, not per thread.
   - The F2 futility memo is already thread-local; its cap is divided by N. The F1 table and move cache are shared,
     so the extra memory of `rulef=1` stays about `USI_Hash / 4` plus the memos, whatever N.
4. Thread 0 releases the helpers at the end of `Thread::search` (always, also when no F1 phase ran).

### Why the answers equal the single-thread answers

- Every entry of the oracle table is an exact fact: "mate within b rule-F plies" or "not mate within b" (the oracle
  never stores unknown; its shortcuts answer yes only from a KomoringHeights proof within b, and no only from a
  KomoringHeights disproof without length bound that is not a repetition). Facts written by any thread are true for
  every thread, so they change only which work is done, never an answer.
- The oracle's yes / no for a question is order-independent when it is not unknown (an attack node is the OR, a
  defence node the AND of its children; at a credit line the AND over drops of "useless or child mates", whatever
  order the drops are visited in).
- `MainLine` is a deterministic function of the oracle's answers (its own questions are asked in the same order on
  thread 0; the graph cap of 200,000 nodes is reached at the same point).
- So when thread 0's build ends without an unknown, the F length, `mateLenMinimal`, `pvCanonical` and the main line are
  those of one thread. Only node counts change, and near the budget which questions end unknown (the owner accepted
  thread-dependent variance at the high rungs, 2026-11-29).
- The df-pn phase with N threads is not deterministic (as for rulef 0 / 2), but under `rulef=1` it only gives the
  verdict (exact when decided) and an upper bound for F1 (F1 finds the length from below); under `pv=canonical` with
  rulef 0 / 2 the line is built only when thread 0 certified the minimal length, which is exact.
- A move-list overflow (more than 110 moves) in any thread sets the global flag, and thread 0 then drops the F1 answer
  as before (conservative: with N threads a helper's overflow can drop an answer that one thread would keep).

### Not changed

- No new option. `threads=` already exists; it now also applies to rulef=1 and pv=canonical questions.
- One thread: answers, node counts and `pvNodes` equal a600aa70 (checked on the 6,630-question replay, §3).
- The used-entry log stays single-thread: with N threads a question without `keepTable` clears the whole table.

## 3. Checks (2026-12-06)

- `tsume-tools/test_batch.py` (Windows build win-mt2): all checks pass, including the new check 32 (threads=4 against
  threads=1 on the Rust fixtures, the owner example, the chained rows, issue 15 at rulef 1 / 2 / 0, L11 / L9 /
  multipv=all and the first 8 `cases.jsonl` rows: 83 questions, 71 canonical on both, 3 settled on one side only
  because that side reached the budget, no contradiction, no length or line difference) and the q53 regression
  (8 questions at threads=8 must all be mate in 4).
- 6,630-question replay (stage-2 parity set `rejudge-kh-prod/mac-s2-1203/parity/seq`, hash 256):
  - threads=1: Windows win-mt1 = Linux linux-hang1-static (a600aa70) = Linux linux-mtline-static on every answer,
    nodes 1,833,674,486 and pvNodes 91,936,516 on all three.
  - threads=4 (Windows) and threads=8 (Windows twice, Linux once) against threads=1: no contradiction, no
    `mateLen` difference where both are minimal, no main-line difference where both are canonical; 2 to 6 questions
    go from mate to unknown (budget reached; the replay keeps stage 2's small budgets).

## 4. Bugs found by the replay and fixed before the commit

- **Partial answers stored while unwinding.** A child loop aborted to unwind to an answered ancestor returned the
  loop's partial result (an attack node's "no child mates so far"), which was stored as a fact: seq 4 #53 / #54 were
  mate with one thread and not-within with four. Fix: an aborted loop sets `visit_aborted_` and every caller returns
  unknown (never stored). Regression: q53 in check 32 (failed 4 times in 10 at threads=8 before the fix).
- **Helper generation started at 0.** `HelperLoop` took generation 0 as "seen", so a helper could start an old job a
  second time and report a phantom finish; thread 0 then destroyed the stack-owned `OracleShared` while a helper still
  used it (integer division by zero in `ShardOf`, about 1 run in 2 of the replay at threads=8). Fix: a helper starts
  from the current generation.
- Cycle set v10 (148 rows, stage 1: 20M per question, hash 256), 1 thread × 8 workers against 4 threads × 4 workers:
  no verdict changed between settled statuses (126 rows settled on both: same status, reasons, matePly and main
  line); 7 rows went to unknown at 4 threads (3 sound, 4 yozume) because the budget is counted over all threads and
  the helpers' nodes count; the yozume evidence lines (`lenMinimal: false`, not canonical) differ, as expected.
  Nodes per question about 1.7x, wall 234 s -> 156 s.

## 5. Unofficial timings on the PC (5950X, other load possible; not a benchmark)

Same node budget, hash 8192, one process per question. Five stage-3 rows that stay unknown at 100M
(01f236c7, 076f4d30, 2f4b019a at 13 plies, 02ed86dc, 0317677f at 15 plies):

| threads | wall at 100M (s) | speed-up (median) | CPU / wall | peak RSS |
| --- | --- | --- | --- | --- |
| 1 | 109-284 | 1 | 1.0 | 10.0-10.3 GB |
| 4 | 58-164 | 1.8 | 2.7 | 10.1-10.5 GB |
| 8 | 41-92 | 2.7 (2.6-3.1) | 4.1 | 10.1-10.4 GB |

Verdicts and mateLen equal across 1 / 4 / 8 threads (all mate, 13 / 15, not yet minimal at 100M).
At 8 threads: 1G took 550 s (01f236c7, still unknown) and 294 s (0317677f, settled at 396M pvNodes with a canonical
15-ply line); 2G took 934 s (01f236c7, still unknown), peak RSS 10.5 GB. A slow row (0317677f: 92 s per 100M at 8 threads) would need about
1,800 s for 2G. The settled row 2d009dfd (62.6M pvNodes at one thread, 100 s) took 10-36 s at 8 threads.
Memory does not grow with threads: the F1 table and move cache are shared; only the per-thread memos are split.
Five settled stage-3 rows (2d009dfd, 1a571b91, 1e066e33, 086c6d6b, 04e1de3c; 500M budget) at 8 threads: all canonical,
mateLen and main line equal to the vast 1-thread records, 19-36 s each.

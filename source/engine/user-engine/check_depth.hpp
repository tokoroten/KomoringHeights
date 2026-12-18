#ifndef KOMORI_CHECK_DEPTH_HPP_
#define KOMORI_CHECK_DEPTH_HPP_

// TSUME fork (2026-12-18): the maximum check depth of a position (tsume-batch question field "checkDepth",
// docs/tsume/OPTIONS.md, "checkDepth").
//
// k = the largest number of consecutive attacker checks the attacker can force from the root (attacker to move),
// the defender replying to keep it small.
//   * Attacker moves: every legal check (drops, promotions and non-promotions; pawn-drop mate is illegal unless the
//     question allows it with "ufz"). When the attacker's own king is in check, its legal evasions that give check.
//   * Defender moves: every legal evasion (rule F does not apply: futile interpositions are replies here).
//   * A check after which the defender has no evasion is mate: that line is worth +infinity to the attacker.
//   * Repetition: a position equal to one earlier on the current path (the root included; board, hands and side to
//     move, i.e. Position::key()) ends the line, and the move that reached it is not counted (連続王手の千日手 is
//     forbidden for the attacker; a defender's reply that repeats ends the attacker's run the same way).
//   * k = 0 when the root has no legal check.
//
// Search: iterative deepening on d = 1, 2, ...: P(d) = "the attacker can force at least d checks" (an AND/OR
// depth-first search, a mate counting as any number). The answer is the largest d proven; it is exact when P(d + 1) is
// disproven. Caps: the ply cap (checks <= (plyCap + 1) / 2) and a node budget (positions entered by a move, counted
// over every iteration; 0 = unlimited). Single thread; the budget is a node count, never a time.
//
// Transposition table (the GHI choice): only disproofs are stored, as "P(d) is false for every d >= ub" per position,
// and only when the disproof used no repetition with a position above the stored one on the path (a repetition with
// the stored position itself or below it is part of its own subtree, so it holds on every path). Such a disproof holds
// on every path to the position: another path only adds ancestors, i.e. more repetitions that cut attacker lines,
// which can only keep P(d) false. Proofs are never stored (a proof found on one path can use a line through a position
// that is an ancestor on another path), so they are found again in each iteration; only the last proving check of an
// attack position is kept, as a move-ordering hint (it changes the work, never the answer). The answer therefore equals
// the exact path-dependent minimax value defined above (check_depth_test.cpp compares it with a search without table).
//
// When P((plyCap + 1) / 2) is proven ("capped"), a second search asks whether the attacker can force mate within that
// many checks ("mate"); it uses the same rules and the remaining budget.

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <vector>

#include "../../position.h"
#include "../../types.h"

namespace komori::check_depth {

struct Result {
  std::uint32_t checks{0};     ///< the largest d with P(d) proven (exact when `exact`)
  bool exact{false};           ///< P(checks + 1) was disproven
  bool capped{false};          ///< P(cap_checks) was proven: the value is at least cap_checks
  bool budget_out{false};      ///< the node budget stopped a search (P(checks + 1), or the mate search when capped)
  bool mate{false};            ///< capped, and the attacker can force mate within cap_checks checks
  std::uint64_t nodes{0};      ///< positions entered by a move, both searches
  std::uint32_t cap_checks{0}; ///< (plyCap + 1) / 2
  std::uint64_t table{0};      ///< disproofs stored (both searches)
};

class Searcher {
 public:
  explicit Searcher(std::uint64_t budget) : budget_{budget == 0 ? std::numeric_limits<std::uint64_t>::max() : budget} {}

  /// `pos` is the root, the attacker to move. It is restored on return.
  Result Run(Position& pos, std::uint32_t ply_cap) {
    Result r;
    r.cap_checks = std::max<std::uint32_t>(1, (ply_cap + 1) / 2);
    path_.clear();
    path_.push_back(pos.key());
    std::uint32_t d = 1;
    for (; d <= r.cap_checks; ++d) {
      int rep = kNoRep;
      const auto res = Or(pos, d, 0, rep);
      if (res == kAbort) {
        r.budget_out = true;
        break;
      }
      if (res == kFalse) {
        r.exact = true;
        break;
      }
      r.checks = d;
    }
    if (r.checks == r.cap_checks) {
      r.capped = true;
      mate_mode_ = true;
      int rep = kNoRep;
      const auto res = Or(pos, r.cap_checks, 0, rep);
      mate_mode_ = false;
      if (res == kAbort) {
        r.budget_out = true;
      } else {
        r.mate = res == kTrue;
      }
    }
    r.nodes = nodes_;
    r.table = ub_[0].size() + ub_[1].size();
    return r;
  }

 private:
  enum Res : std::uint8_t { kFalse, kTrue, kAbort };
  static constexpr int kNoRep = std::numeric_limits<int>::max();

  /// moves of an attack position (or_node) or a defence position, legal only
  static ExtMove* Generate(const Position& pos, bool or_node, ExtMove* first) {
    ExtMove* last = nullptr;
    bool judge_check = false;
    if (or_node && !pos.in_check()) {
      last = generateMoves<CHECKS_ALL>(pos, first);
    } else {
      last = generateMoves<EVASIONS_ALL>(pos, first);
      judge_check = or_node;
    }
    return std::remove_if(first, last, [&](const ExtMove& m) {
      return (judge_check && !pos.gives_check(m.move)) || !pos.legal(m.move);
    });
  }

  /// the path index of `key` (a repetition), or -1
  int OnPath(Key key) const {
    for (std::size_t i = 0; i < path_.size(); ++i) {
      if (path_[i] == key) {
        return static_cast<int>(i);
      }
    }
    return -1;
  }

  /// P(d) is monotone downward (false at d: false at every larger d), "mate within d checks" upward (false at d:
  /// false at every smaller d). The table keeps the bound that covers the most.
  bool Disproven(Key key, std::uint32_t d) const {
    const auto& t = ub_[mate_mode_ ? 1 : 0];
    const auto it = t.find(key);
    return it != t.end() && (mate_mode_ ? d <= it->second : d >= it->second);
  }

  void StoreDisproof(Key key, std::uint32_t d) {
    auto& t = ub_[mate_mode_ ? 1 : 0];
    const auto it = t.find(key);
    if (it == t.end()) {
      t.emplace(key, d);
    } else if (mate_mode_ ? d > it->second : d < it->second) {
      it->second = d;
    }
  }

  /// the move list of path index `idx` (on the heap: up to 2 * cap + 1 frames of MAX_MOVES moves)
  ExtMove* Buffer(int idx) {
    if (static_cast<std::size_t>(idx) >= buffers_.size()) {
      buffers_.resize(idx + 1);
    }
    auto& b = buffers_[idx];
    if (b.size() < static_cast<std::size_t>(MAX_MOVES)) {
      b.resize(MAX_MOVES);
    }
    return b.data();
  }

  /// P(d) at an attack position: the attacker can force d more checks (d >= 1). `idx` = the position's path index.
  /// `rep` (out): the smallest path index of a repetition the disproof used (kNoRep when none)
  Res Or(Position& pos, std::uint32_t d, int idx, int& rep) {
    rep = kNoRep;
    const Key key = pos.key();
    if (Disproven(key, d)) {
      return kFalse;
    }
    ExtMove* const first = Buffer(idx);
    ExtMove* const last = Generate(pos, true, first);
    // the last proving check first (an ordering hint only)
    if (const auto h = hint_.find(key); h != hint_.end()) {
      for (ExtMove* m = first; m != last; ++m) {
        if (m->move == h->second) {
          std::rotate(first, m, m + 1);
          break;
        }
      }
    }
    for (ExtMove* m = first; m != last; ++m) {
      if (nodes_ >= budget_) {
        return kAbort;
      }
      ++nodes_;
      StateInfo si;
      pos.do_move(m->move, si);
      const Key ck = pos.key();
      const int j = OnPath(ck);
      Res cr = kFalse;
      int crep = kNoRep;
      if (j >= 0) {
        crep = j;  // the check reaches a repeated position: not counted, the line ends
      } else {
        path_.push_back(ck);
        cr = And(pos, d - 1, idx + 1, crep);
        path_.pop_back();
      }
      pos.undo_move(m->move);
      if (cr == kAbort) {
        return kAbort;
      }
      if (cr == kTrue) {
        hint_[key] = m->move;
        return kTrue;
      }
      rep = std::min(rep, crep);
    }
    if (rep >= idx) {
      StoreDisproof(key, d);
    }
    return kFalse;
  }

  /// P(d) at a defence position (after a check): the attacker can force d more checks (d >= 0)
  Res And(Position& pos, std::uint32_t d, int idx, int& rep) {
    rep = kNoRep;
    if (d == 0 && !mate_mode_) {
      return kTrue;
    }
    const Key key = pos.key();
    if (d > 0 && Disproven(key, d)) {
      return kFalse;
    }
    ExtMove* const first = Buffer(idx);
    ExtMove* const last = Generate(pos, false, first);
    if (last == first) {
      return kTrue;  // mate
    }
    if (d == 0) {
      return kFalse;  // mate mode: checks used up without mate (no table entry needed)
    }
    for (ExtMove* m = first; m != last; ++m) {
      if (nodes_ >= budget_) {
        return kAbort;
      }
      ++nodes_;
      StateInfo si;
      pos.do_move(m->move, si);
      const Key ck = pos.key();
      const int j = OnPath(ck);
      Res cr = kFalse;
      int crep = kNoRep;
      if (j >= 0) {
        crep = j;  // the reply repeats a position: the attacker's run ends
      } else {
        path_.push_back(ck);
        cr = Or(pos, d, idx + 1, crep);
        path_.pop_back();
      }
      pos.undo_move(m->move);
      if (cr == kAbort) {
        return kAbort;
      }
      if (cr == kFalse) {
        rep = crep;
        if (rep >= idx) {
          StoreDisproof(key, d);
        }
        return kFalse;
      }
    }
    return kTrue;
  }

  std::uint64_t budget_;
  std::uint64_t nodes_{0};
  bool mate_mode_{false};
  std::vector<Key> path_;
  /// [0]: P(d) (key -> the smallest d disproven), [1]: mate within d checks (key -> the largest d disproven); (path-independent disproofs only)
  std::array<std::unordered_map<Key, std::uint32_t>, 2> ub_;
  std::unordered_map<Key, Move> hint_;
  std::vector<std::vector<ExtMove>> buffers_;
};

}  // namespace komori::check_depth

#endif  // KOMORI_CHECK_DEPTH_HPP_

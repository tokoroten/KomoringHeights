/**
 * @file solution_graph.hpp
 *
 * TSUME fork (2026-12-06, branch `tsume/graph`): the solution graph TSUME's catalogue stores for a sound row
 * (`puzzle_blobs.solution`, the `solution` object of TSUME's `tsume-solver solve --emit-record`), built after a
 * rule-F-classical (`rulef=1`) question from the same credit oracle (`rule_f1.hpp` `Oracle`) that gives the mate length
 * and the designated main line. Design and parity: `docs/tsume/graph.md`.
 *
 * Port of TSUME's Rust solver 1.9.1 (`tools/tsume-solver`, d254f67e):
 *
 * - `construct.rs` `Builder` (`GraphBuilder` here): the part of the full-width graph the gate reads, from bounded
 *   "mate within b?" questions. Attack node of length d at remaining bound r: every check in USI order; a check whose
 *   child mates within d - 1 is correct (MATE, d, child built); any other is MATE with its exact length (within r - 1)
 *   or REFUTED, without a child, with the reply the runtime plays (the first refuting reply, or the longest
 *   resistance). Defence node: every legal reply in USI order (so every defender move is present), rule F's flags (F2
 *   at an all-drop node, F1 at a credit line), and every reply that is not useless gets its child built at its exact
 *   length. Nodes are shared by (remaining bound, position), Rust's key, so node ids and transpositions match.
 * - `exact.rs` `SolutionFacts` (Amari, P(m), Clean), `designated_main_line`, `prune_solver_graph`, `selected_reply`,
 *   `complete_defense_coverage`; `solver.rs` `non_futile_node_count`; `features.rs` `extract_with_inert`;
 *   `stages.rs` `published_solution` / `pruned_graph_to_json` (field names, order and number spelling).
 *
 * The table of KomoringHeights plays no part in the answers: every question goes to the oracle, which searches again
 * whatever the table has evicted (its own table is cleared when full, which changes cost only). Running out of the
 * node budget, the node cap or a reply that contradicts the node's length aborts the build (no graph).
 */
#ifndef KOMORI_SOLUTION_GRAPH_HPP_
#define KOMORI_SOLUTION_GRAPH_HPP_

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "rule_f1.hpp"
#include "tsume_json.hpp"

namespace komori {
namespace rule_f1 {

/// A move of the built (complete) graph. distance -1 = none; next -1 = no child.
struct GMove {
  Move move{MOVE_NONE};
  std::string usi;
  bool mate{true};  ///< outcome MATE (else REFUTED; the construction never records UNKNOWN)
  int distance{-1};
  int next{-1};
  Move reply{MOVE_NONE};  ///< the defender's answer recorded on a wrong check (Rust `refutation`)
  bool useless{false};    ///< rule F 無駄合
  bool drop{false};
  bool promote{false};
  bool king{false};  ///< the moving piece is a king
};

/// A node of the built graph (every node is MATE: the construction builds MATE nodes only).
struct GNode {
  bool attack{false};
  std::string sfen;
  int distance{0};
  int hand{0};  ///< pieces in the attacker's hand
  std::vector<GMove> moves;
};

/// The graph `GraphBuilder` built, and what it cost.
struct BuiltGraph {
  int distance{-1};
  int max_ply{-1};
  std::vector<GNode> nodes;  ///< node 0 is the root
  std::uint64_t transpositions{0};
};

/// Why a build stopped without a graph.
enum class GraphAbort { kNone, kBudget, kCap, kInconsistent, kNoMate };

inline const char* GraphAbortName(GraphAbort a) {
  switch (a) {
    case GraphAbort::kBudget:
      return "budget";
    case GraphAbort::kCap:
      return "nodeCap";
    case GraphAbort::kInconsistent:
      return "inconsistent";
    case GraphAbort::kNoMate:
      return "noMate";
    default:
      return "none";
  }
}

/// Rust `construct.rs` `Builder` over the credit oracle.
class GraphBuilder {
 public:
  GraphBuilder(Oracle& oracle, std::size_t node_cap) : oracle_{oracle}, node_cap_{node_cap} {}

  /// Builds the graph of the attack root `n` at bound `max_ply` (Rust `construct::build`). False on an abort (`Why()`).
  bool Build(Node& n, int max_ply, BuiltGraph& out) {
    out = BuiltGraph{};
    out.max_ply = max_ply;
    graph_ = &out;
    why_ = GraphAbort::kNone;
    memo_.clear();
    if (!n.IsOrNode()) {
      why_ = GraphAbort::kInconsistent;
      return false;
    }
    int d = -1;
    if (!AttackDistance(n, max_ply, d)) {
      return false;
    }
    if (d < 0) {
      why_ = GraphAbort::kNoMate;
      return false;
    }
    out.distance = d;
    int id = -1;
    if (!Attack(n, max_ply, d, id)) {
      return false;
    }
    return true;
  }

  GraphAbort Why() const { return why_; }

 private:
  using Key2 = std::pair<Key, int>;

  bool Fail(GraphAbort a) {
    if (why_ == GraphAbort::kNone) {
      why_ = a;
    }
    return false;
  }

  /// "n mates within bound": false with `why_` set on unknown (budget)
  bool Mate(Node& n, int bound, bool& yes) {
    const Tri r = oracle_.Mate(n, bound);
    if (r == Tri::kUnknown) {
      return Fail(GraphAbort::kBudget);
    }
    yes = r == Tri::kYes;
    return true;
  }

  /// Rust `distance`: the smallest bound of the side's parity that mates, within `upper` (-1: none)
  bool Distance(Node& n, int upper, int& d) {
    d = -1;
    bool yes = false;
    if (!Mate(n, upper, yes)) {
      return false;
    }
    if (!yes) {
      return true;
    }
    for (int b = n.IsOrNode() ? 1 : 0; b < upper; b += 2) {
      if (!Mate(n, b, yes)) {
        return false;
      }
      if (yes) {
        d = b;
        return true;
      }
    }
    d = upper;
    return true;
  }

  bool AttackDistance(Node& n, int upper, int& d) {
    d = -1;
    if (upper <= 0) {
      return true;
    }
    return Distance(n, upper, d);
  }

  /// Every legal move of the defence node, USI order (Rust `replies`; every defender move, F2's futile drops included)
  static std::vector<std::pair<std::string, Move>> Replies(const Node& n) {
    std::vector<std::pair<std::string, Move>> out;
    for (const auto& em : MoveList<LEGAL_ALL>(n.Pos())) {
      out.emplace_back(USI::move(em.move), em.move);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
  }

  /// F2 at an all-drop node (Rust `futile_flags`): per reply true when futile; empty when F2 does not apply
  static std::vector<bool> FutileFlags(Node& n, const std::vector<std::pair<std::string, Move>>& moves) {
    std::vector<bool> out;
    if (!g_rule_f2.load(std::memory_order_relaxed)) {
      return out;
    }
    Position& pos = const_cast<Position&>(n.Pos());
    const Square s = rule_f::F2Applies(pos);
    if (s == SQ_NB) {
      return out;
    }
    out.reserve(moves.size());
    for (const auto& [usi, m] : moves) {
      out.push_back(rule_f::IsFutileDrop(pos, s, m, 0));
    }
    return out;
  }

  bool ChildMates(Node& n, Move m, int bound, bool& yes) {
    n.DoMove(m);
    const bool ok = Mate(n, bound, yes);
    n.UndoMove();
    return ok;
  }

  /// Rust `child_distance` (upper -1: no bound at all, so no length)
  bool ChildDistance(Node& n, Move m, int upper, int& d) {
    d = -1;
    if (upper < 0) {
      return true;
    }
    n.DoMove(m);
    const bool ok = n.IsOrNode() ? AttackDistance(n, upper, d) : Distance(n, upper, d);
    n.UndoMove();
    return ok;
  }

  /// Rust `capture_mates`
  bool CaptureMates(Node& n, const CheckLine& line, Move m, int bound, bool& yes) {
    const Tri r = oracle_.Capture(n, line, m, bound);
    if (r == Tri::kUnknown) {
      return Fail(GraphAbort::kBudget);
    }
    yes = r == Tri::kYes;
    return true;
  }

  struct ReplyRead {
    bool useless{false};
    int distance{-1};
  };

  /// Rust `mate_replies`: per reply (USI order) whether rule F flags it and its recorded distance
  bool MateReplies(Node& n, const std::vector<std::pair<std::string, Move>>& moves, int upper,
                   std::vector<ReplyRead>& out) {
    out.assign(moves.size(), ReplyRead{});
    const auto futile = FutileFlags(n, moves);
    if (!futile.empty()) {
      for (std::size_t i = 0; i < moves.size(); ++i) {
        if (futile[i]) {
          out[i].useless = true;  // F2's distance is not recorded here: no reader of the stored graph needs it
          continue;
        }
        int c = -1;
        if (!ChildDistance(n, moves[i].second, upper - 1, c)) {
          return false;
        }
        out[i].distance = c < 0 ? -1 : c + 1;
      }
      return true;
    }
    const CheckLine line = oracle_.F1() ? CreditLine(n, moves) : CheckLine{};
    if (line.checker == SQ_NB) {
      for (std::size_t i = 0; i < moves.size(); ++i) {
        int c = -1;
        if (!ChildDistance(n, moves[i].second, upper - 1, c)) {
          return false;
        }
        out[i].distance = c < 0 ? -1 : c + 1;
      }
      return true;
    }
    int dist_other = 0;
    for (std::size_t i = 0; i < moves.size(); ++i) {
      if (line.Interposes(moves[i].second)) {
        continue;
      }
      int c = -1;
      if (!ChildDistance(n, moves[i].second, upper - 1, c)) {
        return false;
      }
      out[i].distance = c < 0 ? -1 : c + 1;
      dist_other = std::max(dist_other, std::max(out[i].distance, 0));
    }
    for (std::size_t i = 0; i < moves.size(); ++i) {
      if (!line.Interposes(moves[i].second)) {
        continue;
      }
      int c = -1;
      if (!ChildDistance(n, moves[i].second, upper - 1, c)) {
        return false;
      }
      bool useless = false;
      if (!CaptureMates(n, line, moves[i].second, dist_other, useless)) {
        return false;
      }
      out[i].useless = useless;
      out[i].distance = c >= 0 ? c + 1 : (useless ? dist_other + 2 : -1);
    }
    return true;
  }

  GMove MakeMove(const Node& n, Move m, std::string usi) const {
    GMove g;
    g.move = m;
    g.usi = std::move(usi);
    g.drop = is_drop(m);
    g.promote = is_promote(m);
    if (!g.drop) {
      const Piece pc = n.Pos().piece_on(from_sq(m));
      g.king = pc != NO_PIECE && type_of(pc) == KING;
    }
    return g;
  }

  /// A new node (id) or the memoised one (`fresh` false)
  bool NewNode(Node& n, int r, bool attack, int distance, int& id, bool& fresh) {
    const Key2 key{n.GetKey(), r};
    if (const auto it = memo_.find(key); it != memo_.end()) {
      ++graph_->transpositions;
      id = it->second;
      fresh = false;
      return true;
    }
    if (graph_->nodes.size() >= node_cap_) {
      return Fail(GraphAbort::kCap);
    }
    id = static_cast<int>(graph_->nodes.size());
    memo_.emplace(key, id);
    GNode node;
    node.attack = attack;
    node.sfen = n.Pos().sfen(1);
    node.distance = distance;
    const Hand h = n.OrHand();
    for (const PieceType pt : {ROOK, BISHOP, GOLD, SILVER, KNIGHT, LANCE, PAWN}) {
      node.hand += hand_count(h, pt);
    }
    graph_->nodes.push_back(std::move(node));
    fresh = true;
    return true;
  }

  /// Rust `attack`: the attack node n (remaining r, length d)
  bool Attack(Node& n, int r, int d, int& id) {
    bool fresh = false;
    if (!NewNode(n, r, true, d, id, fresh)) {
      return false;
    }
    if (!fresh) {
      return true;
    }
    std::vector<GMove> moves;
    for (const auto& [usi, m] : SortedMoves(n)) {
      GMove g = MakeMove(n, m, usi);
      n.DoMove(m);
      const bool ok = Check(n, r - 1, d, g);
      n.UndoMove();
      if (!ok) {
        return false;
      }
      moves.push_back(std::move(g));
    }
    graph_->nodes[id].moves = std::move(moves);
    return true;
  }

  /// Rust `check`: the defence node n after a check from an attack node of length d, at remaining s
  bool Check(Node& n, int s, int d, GMove& g) {
    bool yes = false;
    if (!Mate(n, d - 1, yes)) {
      return false;
    }
    if (yes) {
      int child = -1;
      if (!Defense(n, s, d - 1, child)) {
        return false;
      }
      g.mate = true;
      g.distance = d;
      g.next = child;
      return true;
    }
    int delta = -1;
    if (!Distance(n, s, delta)) {
      return false;
    }
    if (delta < 0) {
      g.mate = false;
      return Escape(n, s, g.reply);
    }
    g.mate = true;
    g.distance = delta + 1;
    return LongestResistance(n, delta, g.reply);
  }

  /// Rust `defense`: the MATE defence node n (remaining s, length delta)
  bool Defense(Node& n, int s, int delta, int& id) {
    bool fresh = false;
    if (!NewNode(n, s, false, delta, id, fresh)) {
      return false;
    }
    if (!fresh) {
      return true;
    }
    const auto replies = Replies(n);
    std::vector<GMove> moves;
    if (!replies.empty()) {
      std::vector<ReplyRead> read;
      if (!MateReplies(n, replies, s, read)) {
        return false;
      }
      for (std::size_t i = 0; i < replies.size(); ++i) {
        GMove g = MakeMove(n, replies[i].second, replies[i].first);
        g.mate = true;
        g.distance = read[i].distance;
        if (read[i].useless) {
          g.useless = true;  // outside the solution tree: no child
          moves.push_back(std::move(g));
          continue;
        }
        if (read[i].distance < 0) {
          return Fail(GraphAbort::kInconsistent);  // a reply that does not mate at a MATE node
        }
        int child = -1;
        n.DoMove(replies[i].second);
        const bool ok = Attack(n, s - 1, read[i].distance - 1, child);
        n.UndoMove();
        if (!ok) {
          return false;
        }
        g.next = child;
        moves.push_back(std::move(g));
      }
    }
    graph_->nodes[id].moves = std::move(moves);
    return true;
  }

  /// Rust `escape`: the reply recorded first as REFUTED at the REFUTED defence node n (remaining s)
  bool Escape(Node& n, int s, Move& out) {
    out = MOVE_NONE;
    const auto replies = Replies(n);
    if (replies.empty()) {
      return true;  // stalemate: no reply, no refutation
    }
    const auto futile = FutileFlags(n, replies);
    const auto is_futile = [&](std::size_t i) { return !futile.empty() && futile[i]; };
    if (s == 0) {
      for (std::size_t i = 0; i < replies.size(); ++i) {
        if (!is_futile(i)) {
          out = replies[i].second;
          return true;
        }
      }
      return true;
    }
    const CheckLine line = (!futile.empty() || !oracle_.F1()) ? CheckLine{} : CreditLine(n, replies);
    if (line.checker == SQ_NB) {
      for (std::size_t i = 0; i < replies.size(); ++i) {
        if (is_futile(i)) {
          continue;
        }
        bool yes = false;
        if (!ChildMates(n, replies[i].second, s - 1, yes)) {
          return false;
        }
        if (!yes) {
          out = replies[i].second;
          return true;
        }
      }
      return Fail(GraphAbort::kInconsistent);
    }
    std::vector<bool> child_mates;
    bool other_refuted = false;
    for (const auto& [usi, m] : replies) {
      bool yes = false;
      if (!ChildMates(n, m, s - 1, yes)) {
        return false;
      }
      if (!line.Interposes(m) && !yes) {
        other_refuted = true;
      }
      child_mates.push_back(yes);
    }
    if (other_refuted) {
      for (std::size_t i = 0; i < replies.size(); ++i) {
        if (!child_mates[i]) {
          out = replies[i].second;
          return true;
        }
      }
      return true;
    }
    int dist_other = 0;
    for (const auto& [usi, m] : replies) {
      if (line.Interposes(m)) {
        continue;
      }
      int c = -1;
      if (!ChildDistance(n, m, s - 1, c)) {
        return false;
      }
      dist_other = std::max(dist_other, c < 0 ? 0 : c + 1);
    }
    for (std::size_t i = 0; i < replies.size(); ++i) {
      if (!line.Interposes(replies[i].second) || child_mates[i]) {
        continue;
      }
      if (dist_other + 2 <= s) {
        out = replies[i].second;
        return true;
      }
      bool useless = false;
      if (!CaptureMates(n, line, replies[i].second, dist_other, useless)) {
        return false;
      }
      if (!useless) {
        out = replies[i].second;
        return true;
      }
    }
    return Fail(GraphAbort::kInconsistent);
  }

  /// Rust `longest_resistance` of the MATE defence node n (length delta): the longest reply that is not useless, ties
  /// on the smallest USI
  bool LongestResistance(Node& n, int delta, Move& out) {
    out = MOVE_NONE;
    const auto replies = Replies(n);
    if (replies.empty()) {
      return true;
    }
    std::vector<ReplyRead> read;
    if (!MateReplies(n, replies, delta, read)) {
      return false;
    }
    int best = -2;
    const std::string* best_usi = nullptr;
    for (std::size_t i = 0; i < replies.size(); ++i) {
      if (read[i].useless) {
        continue;
      }
      const int c = read[i].distance;
      if (best_usi == nullptr || c > best || (c == best && replies[i].first < *best_usi)) {
        best = c;
        best_usi = &replies[i].first;
        out = replies[i].second;
      }
    }
    return true;
  }

  Oracle& oracle_;
  std::size_t node_cap_;
  BuiltGraph* graph_{nullptr};
  GraphAbort why_{GraphAbort::kNone};
  std::map<Key2, int> memo_;
};

// ---------------------------------------------------------------------------------------------------------------
// Reading the built graph (Rust exact.rs)

/// C(n): MATE at exactly the node's own distance
inline std::vector<const GMove*> CorrectMoves(const GNode& node) {
  std::vector<const GMove*> out;
  for (const auto& m : node.moves) {
    if (m.mate && m.distance == node.distance) {
      out.push_back(&m);
    }
  }
  return out;
}

/// L(m): the replies rule F did not flag with the largest distance
inline std::vector<const GMove*> LongestReplies(const GNode& node) {
  std::vector<const GMove*> out;
  int top = -2;
  bool any = false;
  for (const auto& m : node.moves) {
    if (!m.useless) {
      top = any ? std::max(top, m.distance) : m.distance;
      any = true;
    }
  }
  for (const auto& m : node.moves) {
    if (!m.useless && m.distance == top) {
      out.push_back(&m);
    }
  }
  return out;
}

inline bool IsMatedLeaf(const GNode& node) {
  return !node.attack && std::all_of(node.moves.begin(), node.moves.end(), [](const GMove& m) { return m.useless; });
}

/// Rust `SolutionFacts`: Amari, P(m), Clean
class GraphFacts {
 public:
  explicit GraphFacts(const BuiltGraph& g) : g_{g} {}

  bool Amari(int id) {
    if (id < 0 || id >= static_cast<int>(g_.nodes.size())) {
      return false;
    }
    if (const auto it = amari_.find(id); it != amari_.end()) {
      return it->second;
    }
    const GNode& node = g_.nodes[id];
    bool v = false;
    if (node.attack) {
      for (const GMove* m : CorrectMoves(node)) {
        if (m->next >= 0 && Amari(m->next)) {
          v = true;
          break;
        }
      }
    } else if (IsMatedLeaf(node)) {
      v = node.hand > 0;
    } else {
      v = true;
      for (const GMove* m : LongestReplies(node)) {
        if (!(m->next >= 0 && Amari(m->next))) {
          v = false;
          break;
        }
      }
    }
    amari_[id] = v;
    return v;
  }

  std::vector<const GMove*> Candidates(const GNode& node) {
    const auto longest = LongestReplies(node);
    std::vector<const GMove*> clean;
    for (const GMove* m : longest) {
      if (!(m->next >= 0 && Amari(m->next))) {
        clean.push_back(m);
      }
    }
    return clean.empty() ? longest : clean;
  }

  bool Clean(int id) {
    if (id < 0 || id >= static_cast<int>(g_.nodes.size())) {
      return true;
    }
    if (const auto it = clean_.find(id); it != clean_.end()) {
      return it->second;
    }
    const GNode& node = g_.nodes[id];
    bool v = false;
    if (node.attack) {
      for (const GMove* m : CorrectMoves(node)) {
        if (m->next < 0 || Clean(m->next)) {
          v = true;
          break;
        }
      }
    } else if (IsMatedLeaf(node)) {
      v = node.hand == 0;
    } else {
      v = true;
      for (const GMove* m : Candidates(node)) {
        if (!(m->next < 0 || Clean(m->next))) {
          v = false;
          break;
        }
      }
    }
    clean_[id] = v;
    return v;
  }

  std::vector<const GMove*> Region(const GNode& node) { return node.attack ? CorrectMoves(node) : Candidates(node); }

 private:
  const BuiltGraph& g_;
  std::unordered_map<int, bool> amari_;
  std::unordered_map<int, bool> clean_;
};

/// The designated main line of the built graph (Rust `designated_main_line`, step 2) and the region counters (step 1:
/// attack nodes of R with more than one correct move, the largest number of correct moves)
struct GraphLine {
  std::vector<std::string> moves;
  bool clean{false};
  std::uint64_t branching_nodes{0};
  std::uint64_t max_correct{0};
};

inline GraphLine DesignatedLine(const BuiltGraph& g) {
  GraphLine out;
  if (g.nodes.empty()) {
    return out;
  }
  GraphFacts facts{g};
  out.clean = facts.Clean(0);
  std::set<int> seen;
  std::vector<int> stack{0};
  while (!stack.empty()) {
    const int id = stack.back();
    stack.pop_back();
    if (!seen.insert(id).second || id < 0 || id >= static_cast<int>(g.nodes.size())) {
      continue;
    }
    const GNode& node = g.nodes[id];
    const auto edges = facts.Region(node);
    if (node.attack) {
      if (edges.size() > 1) {
        ++out.branching_nodes;
      }
      out.max_correct = std::max<std::uint64_t>(out.max_correct, edges.size());
    }
    for (const GMove* m : edges) {
      if (m->next >= 0) {
        stack.push_back(m->next);
      }
    }
  }
  std::set<int> walked;
  int cur = 0;
  while (walked.insert(cur).second) {
    const GNode& node = g.nodes[cur];
    if (IsMatedLeaf(node)) {
      break;
    }
    const bool want = facts.Clean(cur);
    const GMove* best = nullptr;
    for (const GMove* m : facts.Region(node)) {
      if (m->next >= 0 && facts.Clean(m->next) != want) {
        continue;
      }
      if (best == nullptr || MainLineKey(m->usi) < MainLineKey(best->usi)) {
        best = m;
      }
    }
    if (best == nullptr) {
      break;
    }
    out.moves.push_back(best->usi);
    if (best->next < 0) {
      break;
    }
    cur = best->next;
  }
  return out;
}

/// Rust `complete_defense_coverage`: every MATE defence node reached through MATE moves records every legal reply.
/// `root` is the position of node 0 (it is walked again with DoMove / UndoMove).
inline bool CompleteDefenseCoverage(Node& n, const BuiltGraph& g) {
  std::set<int> seen;
  bool ok = true;
  std::function<void(int)> visit = [&](int id) {
    if (!ok || !seen.insert(id).second) {
      return;
    }
    if (id < 0 || id >= static_cast<int>(g.nodes.size())) {
      ok = false;
      return;
    }
    const GNode& node = g.nodes[id];
    if (!node.attack) {
      std::vector<std::string> expected;
      for (const auto& em : MoveList<LEGAL_ALL>(n.Pos())) {
        expected.push_back(USI::move(em.move));
      }
      std::vector<std::string> recorded;
      for (const auto& m : node.moves) {
        recorded.push_back(m.usi);
      }
      std::sort(expected.begin(), expected.end());
      std::sort(recorded.begin(), recorded.end());
      if (expected != recorded) {
        ok = false;
        return;
      }
    }
    for (const auto& m : node.moves) {
      if (m.mate && m.next >= 0) {
        n.DoMove(m.move);
        visit(m.next);
        n.UndoMove();
        if (!ok) {
          return;
        }
      }
    }
  };
  visit(0);
  return ok;
}

/// Rust `non_futile_node_count`: nodes reachable from the root within mate_ply plies, not through a flagged reply
inline std::uint64_t NonFutileNodeCount(const BuiltGraph& g, int mate_ply) {
  if (g.nodes.empty()) {
    return 0;
  }
  std::vector<int> depth(g.nodes.size(), -1);
  depth[0] = 0;
  std::vector<int> queue{0};
  for (std::size_t head = 0; head < queue.size(); ++head) {
    const int id = queue[head];
    const int d = depth[id];
    if (d >= mate_ply) {
      continue;
    }
    for (const auto& m : g.nodes[id].moves) {
      if (m.next < 0 || m.useless || depth[m.next] >= 0) {
        continue;
      }
      depth[m.next] = d + 1;
      queue.push_back(m.next);
    }
  }
  return queue.size();
}

/// Rust `js_number`'s spelling of a double: an integer value without a fraction, else serde_json's (ryu) shortest
/// round-trip digits, plain decimal for 1e-5 <= |v| < 1e16 and otherwise `d.ddde-7` (no '+', no zero padding).
/// C++ `to_chars` without a format would pick whichever form is shorter ("1e-04" for 0.0001)
inline std::string JsNumber(double v) {
  if (v == std::floor(v) && std::fabs(v) < 9007199254740992.0) {
    return std::to_string(static_cast<long long>(v));
  }
  char buf[64];
  const double a = std::fabs(v);
  if (a >= 1e-5 && a < 1e16) {
    const auto r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed);
    return std::string(buf, r.ptr);
  }
  const auto r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::scientific);
  std::string s(buf, r.ptr);
  const auto e = s.find('e');
  std::string exp = s.substr(e + 1);
  const bool neg = !exp.empty() && exp[0] == '-';
  if (!exp.empty() && (exp[0] == '-' || exp[0] == '+')) {
    exp.erase(0, 1);
  }
  exp.erase(0, std::min(exp.find_first_not_of('0'), exp.size() - 1));
  return s.substr(0, e) + (neg ? "e-" : "e") + exp;
}

/// A question's request for the solution graph (`"graph": true`) and its answer
struct GraphRequest {
  bool built{false};
  std::string json;   ///< the `solution` object when built
  std::string error;  ///< why not built
  std::uint64_t nodes{0};  ///< KomoringHeights' nodes of the graph phase (not in `pvNodes`)
  std::uint64_t graph_nodes{0};  ///< nodes of the complete built graph
};

/// What the `solution` object needs besides the graph
struct SolutionMeta {
  std::uint64_t nodes{0};  ///< stats.nodes / features.totalSearchNodes: KomoringHeights' nodes of the graph build
};

/**
 * @brief The `solution` object (Rust `stages::published_solution`, `pruned_graph_to_json`) of the built graph of the
 * root `n`: the stored (pruned) graph, stats, `defenseCoverageVerified` and the difficulty features.
 *
 * `capturedPromoAltNodes` and `distantDrops` (rule B's merged twins and distant drops, judgement facts) are not
 * written: TSUME's driver judges rule B and adds them. `firstMove` is the root's correct move, or with several the
 * one of the smallest main-line key (Rust's choice on a merged root, the only way a sound root has several).
 * `features.inertPieceCount` is 0: rule G is judged by the driver, and a sound row has no inert piece.
 */
inline std::string SolutionJson(Node& n, const BuiltGraph& g, const GraphLine& line, bool coverage,
                                const SolutionMeta& meta) {
  using tjson::Quote;
  const GNode& root = g.nodes[0];
  const auto correct = CorrectMoves(root);
  const GMove* first = nullptr;
  for (const GMove* m : correct) {
    if (first == nullptr || (correct.size() > 1 ? MainLineKey(m->usi) < MainLineKey(first->usi) : false)) {
      first = m;
    }
  }

  // The stored graph (Rust `prune_solver_graph`): the solution tree, every check at each attack node with the reply
  // the runtime plays after a wrong one, every defence reply but rule F's 無駄合 and the 変同駒余り ones outside P(m)
  GraphFacts facts{g};
  std::ostringstream gs;
  std::vector<char> visited(g.nodes.size(), 0);
  bool first_node = true;
  std::function<void(int)> prune = [&](int id) {
    if (visited[id]) {
      return;
    }
    visited[id] = 1;
    const GNode& node = g.nodes[id];
    std::vector<const GMove*> off_line;
    if (!node.attack) {
      const auto cand = facts.Candidates(node);
      for (const GMove* m : LongestReplies(node)) {
        if (std::find(cand.begin(), cand.end(), m) == cand.end()) {
          off_line.push_back(m);
        }
      }
    }
    std::ostringstream ns;
    ns << (first_node ? "" : ",") << "\"n" << id << "\":{\"id\":\"n" << id << "\",\"side\":\""
       << (node.attack ? "attack" : "defense") << "\",\"sfen\":" << Quote(node.sfen)
       << ",\"outcome\":\"MATE\",\"distance\":" << node.distance << ",\"moves\":[";
    first_node = false;
    std::vector<int> recurse;
    bool first_move = true;
    for (const auto& m : node.moves) {
      if (!node.attack && (m.useless || std::find(off_line.begin(), off_line.end(), &m) != off_line.end())) {
        continue;
      }
      const bool solution = !node.attack || (m.mate && m.distance == node.distance);
      ns << (first_move ? "" : ",") << "{\"usi\":\"" << m.usi << "\",\"outcome\":\"" << (m.mate ? "MATE" : "REFUTED")
         << "\"";
      first_move = false;
      if (m.distance >= 0) {
        ns << ",\"distance\":" << m.distance;
      }
      if (solution && m.next >= 0) {
        ns << ",\"next\":\"n" << m.next << "\"}";
        recurse.push_back(m.next);
        continue;
      }
      // Rust `selected_reply` of a move without a child in the construction graph: the recorded reply
      if (m.reply != MOVE_NONE) {
        ns << ",\"refutation\":\"" << USI::move(m.reply) << "\"";
      }
      ns << "}";
    }
    ns << "]}";
    gs << ns.str();
    // Rust visits each child right after pushing its move; the order of the nodes in the map is that preorder, so the
    // children are emitted after this node, in move order
    for (const int c : recurse) {
      prune(c);
    }
  };
  prune(0);

  // Difficulty features over the complete graph (Rust `features::extract_with_inert`, `NodeCounts`)
  std::uint64_t mate_defense_nodes = 0, defense_branches = 0, max_defense_branching = 0, mate_nodes = 0, drops = 0,
                interpositions = 0, useless_interpositions = 0, promotions = 0, king_moves = 0;
  for (const auto& node : g.nodes) {
    ++mate_nodes;
    if (!node.attack) {
      ++mate_defense_nodes;
      defense_branches += node.moves.size();
      max_defense_branching = std::max<std::uint64_t>(max_defense_branching, node.moves.size());
    }
    for (const auto& m : node.moves) {
      if (m.drop) {
        ++drops;
        if (!node.attack && !m.useless) {
          ++interpositions;
        }
      }
      if (!node.attack && m.useless) {
        ++useless_interpositions;
      }
      if (m.promote) {
        ++promotions;
      }
      if (!m.drop && m.king) {
        ++king_moves;
      }
    }
  }
  std::uint64_t wrong = 0;
  for (const auto& m : root.moves) {
    if (!(m.mate && m.distance == g.distance)) {
      ++wrong;  // the construction records no UNKNOWN: every wrong move is plausible
    }
  }
  const Position& pos = n.Pos();
  const Color attacker = pos.side_to_move();
  Square ksq = pos.king_square(~attacker);
  int kf = 4, kr = 4;
  if (ksq != SQ_NB) {
    kf = static_cast<int>(file_of(ksq));
    kr = static_cast<int>(rank_of(ksq));
  }
  std::uint64_t density = 0, attacker_pieces = 0, board_pieces = 0;
  for (Square sq = SQ_ZERO; sq < SQ_NB; ++sq) {
    const Piece pc = pos.piece_on(sq);
    if (pc == NO_PIECE) {
      continue;
    }
    ++board_pieces;
    if (color_of(pc) == attacker) {
      ++attacker_pieces;
    }
    if (std::max(std::abs(static_cast<int>(file_of(sq)) - kf), std::abs(static_cast<int>(rank_of(sq)) - kr)) <= 2) {
      ++density;
    }
  }
  const int edge = std::min({kf, 8 - kf, kr, 8 - kr});
  const double mean = mate_defense_nodes == 0 ? 0.0
                                              : static_cast<double>(defense_branches) /
                                                    static_cast<double>(mate_defense_nodes);
  const std::uint64_t non_futile = NonFutileNodeCount(g, g.distance);

  std::ostringstream os;
  os << "{\"matePly\":" << g.distance << ",\"uniqueFirstMove\":" << (correct.size() == 1 ? "true" : "false")
     << ",\"firstMove\":\"" << (first ? first->usi : std::string{}) << "\",\"yozumeAllowed\":false"
     << ",\"attackerBranchNodes\":" << line.branching_nodes << ",\"maxAttackerBranching\":" << line.max_correct
     << ",\"graph\":{\"root\":\"n0\",\"nodes\":{" << gs.str() << "}}"
     << ",\"stats\":{\"nodes\":" << meta.nodes << ",\"cacheHits\":" << g.transpositions
     << ",\"budgetExhausted\":false,\"maxPly\":" << g.max_ply << ",\"exhaustiveWithinBound\":true"
     << ",\"nodesNonFutile\":" << non_futile << ",\"nodesKind\":\"kh\"}"
     << ",\"defenseCoverageVerified\":" << (coverage ? "true" : "false") << ",\"features\":{\"matePly\":" << g.distance
     << ",\"totalSearchNodes\":" << meta.nodes << ",\"solutionTreeNodeCount\":" << mate_nodes
     << ",\"solutionTreeDepth\":" << g.distance << ",\"defenderBranchCount\":" << defense_branches
     << ",\"maxDefenderBranching\":" << max_defense_branching << ",\"meanDefenderBranching\":" << JsNumber(mean)
     << ",\"legalCheckingMovesAtRoot\":" << root.moves.size() << ",\"plausibleWrongChecks\":" << wrong
     << ",\"falseMoveDifficulty\":0,\"numberOfInterpositions\":" << interpositions
     << ",\"numberOfUselessInterpositions\":" << useless_interpositions << ",\"inertPieceCount\":0"
     << ",\"numberOfDrops\":" << drops << ",\"numberOfSacrifices\":0,\"numberOfPromotions\":" << promotions
     << ",\"kingMoveCount\":" << king_moves << ",\"attackerPieceCount\":" << attacker_pieces
     << ",\"boardPieceCount\":" << board_pieces << ",\"visualDensityNearKing\":" << density
     << ",\"edgeDistance\":" << edge << ",\"transpositionCount\":" << g.transpositions << "}}";
  return os.str();
}

}  // namespace rule_f1
}  // namespace komori

#endif  // KOMORI_SOLUTION_GRAPH_HPP_

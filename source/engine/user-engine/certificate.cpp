/**
 * @file certificate.cpp
 *
 * TSUME fork: building `nm2` / `m1` certificates (see certificate.hpp) from KomoringHeights' search.
 */
#include "certificate.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

#include "../../usi.h"
#include "komoring_heights.hpp"
#include "mate_len.hpp"
#include "node.hpp"
#include "typedefs.hpp"

namespace komori {
namespace {
/// 証明書の組み立てで辿る最大の手数（Node の手の配列 kDepthMax より十分小さく）
constexpr Depth kCertMaxPly = 2000;

/// 応手の順のための駒の価値（成駒は元の駒より高く）
int PieceValueForCert(PieceType pt) {
  switch (pt) {
    case PAWN:
      return 1;
    case LANCE:
      return 3;
    case KNIGHT:
      return 4;
    case SILVER:
      return 5;
    case GOLD:
      return 6;
    case BISHOP:
      return 8;
    case ROOK:
      return 10;
    case HORSE:
      return 12;
    case DRAGON:
      return 14;
    case KING:
      return 100;
    default:
      return 7;  // 成駒（と・成香・成桂・成銀）は金ほど、馬・龍はそれより上
  }
}

/// 局面の同一の鍵（盤・両方の持駒・手番。手数は含めない）
std::string FullKey(const Position& pos) {
  return pos.sfen(1);
}

/// USI の綴りのバイト順に並べた手
std::vector<Move> UsiOrdered(std::vector<Move> moves) {
  std::vector<std::pair<std::string, Move>> keyed;
  keyed.reserve(moves.size());
  for (const auto m : moves) {
    keyed.emplace_back(USI::move(m), m);
  }
  std::sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  for (std::size_t i = 0; i < keyed.size(); ++i) {
    moves[i] = keyed[i].second;
  }
  return moves;
}

/// 攻め方の王手（合法手のうち王手になるもの、成・不成とも、打ち歩詰めを除く）を USI 順に
std::vector<Move> OrderedChecks(const Position& pos) {
  std::vector<Move> moves;
  for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
    if (pos.gives_check(m.move)) {
      moves.push_back(m.move);
    }
  }
  return UsiOrdered(std::move(moves));
}

/// 合法手すべてを USI 順に
std::vector<Move> OrderedLegal(const Position& pos) {
  std::vector<Move> moves;
  for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
    moves.push_back(m.move);
  }
  return UsiOrdered(std::move(moves));
}

/// 閉集合（nm2）を探す。TSUME の Checker と同じ形の深さ優先: 入った局面を仮に S に入れ（余帰納）、
/// 義務を果たせない局面が出たら、それ以降に入れた局面をすべて戻す。防御局面では、S の局面か王手の無い局面へ
/// 行く応手、置換表にその局面そのものの不詰がある応手、持ち駒の優越による不詰がある応手、の順に USI 順で試し、
/// どれも無ければ印の無い応手を KomoringHeights に聞いて（駒の価値の順）不詰と答えたものを試す。
/// 置換表と KomoringHeights の答えは試す順を決めるだけで、検査器はそれを信じない。
class NoMateBuilder {
 public:
  NoMateBuilder(tt::TranspositionTable& tt,
                Color attacker,
                std::uint64_t step_limit,
                std::function<NodeState(Position&)> oracle)
      : tt_{tt}, attacker_{attacker}, step_limit_{step_limit}, oracle_{std::move(oracle)} {}

  bool Build(Node& n, CertificateResult& out) {
    const bool root_is_or = n.IsOrNode();
    const bool ok = root_is_or ? Attack(n) : Defense(n);
    out.steps = steps_;
    out.max_depth = max_depth_;
    if (std::getenv("KH_CERT_DEBUG")) {
      std::cerr << "nm2 debug: members " << attack_members_ << " steps " << steps_ << " maxDepth " << max_depth_
                << " taken(member/nocheck,exact,dominance,oracle) " << hint_hist_[0] << "," << hint_hist_[1] << ","
                << hint_hist_[2] << "," << hint_hist_[3] << " oracle " << oracle_calls_ << "/" << oracle_hits_
                << " unknown " << oracle_unknown_ << std::endl;
    }
    if (!ok) {
      out.reason = aborted_ ? abort_reason_ : "no closed set";
      return false;
    }
    Emit(n.Pos(), root_is_or, out);
    return true;
  }

  /// 補いの探索の予算を使い切ったか
  std::function<bool()> oracle_exhausted_;

 private:
  static constexpr std::uint32_t kNoChoice = std::numeric_limits<std::uint32_t>::max();
  /// この長さ以上の不詰が置換表にあれば印とみなす
  static constexpr MateLen kDisprovenHint = MateLen{1000};
  /// 辿る最大の手数（TSUME の MAX_DEPTH と同じ）
  static constexpr std::uint32_t kMaxDepth = 1000;

  struct Entry {
    std::string key;
    bool attack;
    std::uint32_t choice;  ///< 防御局面: S へ入る応手の添字（USI 順）
  };

  static std::string KeyOf(bool attack, const Position& pos) { return (attack ? "A" : "D") + pos.sfen(1); }

  void Admit(std::string key, bool attack) {
    member_.emplace(key, static_cast<std::uint32_t>(set_.size()));
    set_.push_back(Entry{std::move(key), attack, kNoChoice});
    attack_members_ += attack;
  }

  void Rollback(std::size_t mark) {
    for (auto i = mark; i < set_.size(); ++i) {
      attack_members_ -= set_[i].attack;
      member_.erase(set_[i].key);
    }
    set_.resize(mark);
  }

  bool Step(std::uint32_t depth) {
    max_depth_ = std::max(max_depth_, depth);
    if (++steps_ > step_limit_) {
      Abort("step limit");
      return false;
    }
    if (depth >= kMaxDepth) {
      return false;  // TSUME と同じく、深すぎる道は失敗（中止ではない）
    }
    return !aborted_;
  }

  /// 攻め方の局面のどの王手からも S へ戻れる
  bool Attack(Node& n) {
    Position& pos = n.Pos();
    const std::uint32_t depth = n.GetDepth();
    auto key = KeyOf(true, pos);
    if (member_.count(key)) {
      return true;
    }
    if (!Step(depth)) {
      return false;
    }
    const auto checks = OrderedChecks(pos);
    const auto mark = set_.size();
    Admit(std::move(key), true);
    for (const auto m : checks) {
      n.DoMove(m);
      const bool ok = Defense(n);
      n.UndoMove();
      if (!ok) {
        Rollback(mark);
        return false;
      }
    }
    return true;
  }

  /// 防御局面の応手のどれかで S へ入る
  bool Defense(Node& n) {
    Position& pos = n.Pos();
    const std::uint32_t depth = n.GetDepth();
    auto key = KeyOf(false, pos);
    if (member_.count(key)) {
      return true;
    }
    if (!Step(depth)) {
      return false;
    }
    const auto replies = OrderedLegal(pos);
    if (replies.empty()) {
      return false;
    }
    const auto mark = set_.size();
    Admit(std::move(key), false);

    // 段 0: S の局面か王手の無い局面へ行く応手（USI 順の最初）
    std::vector<int> tier(replies.size(), 3);
    std::vector<int> value(replies.size(), 0);
    for (std::uint32_t i = 0; i < replies.size(); ++i) {
      const Move r = replies[i];
      if (pos.capture(r)) {
        value[i] = -PieceValueForCert(type_of(pos.piece_on(to_sq(r))));
      } else if (is_drop(r) || type_of(pos.moved_piece_before(r)) != KING) {
        value[i] = PieceValueForCert(is_drop(r) ? move_dropped_piece(r) : type_of(pos.moved_piece_before(r)));
      }
      StateInfo si;
      pos.do_move(r, si);
      auto child = KeyOf(true, pos);
      const bool member = member_.count(child) > 0;
      if (member || OrderedChecks(pos).empty()) {
        if (!member) {
          Admit(std::move(child), true);
        }
        pos.undo_move(r);
        set_[mark].choice = i;
        ++hint_hist_[0];
        return true;
      }
      pos.undo_move(r);
      // 経路の鍵つきの問い合わせ: 千日手表（経路に依る不詰）も印に使う
      const auto query = tt_.BuildChildQuery(n, r);
      pos.do_move(r, si);
      bool visited = false;
      const auto [exact_disproven, exact_proven] = query.ExactFinalRange(visited);
      const auto [disproven_len, proven_len] = query.FinalRange();
      if (proven_len <= kDepthMaxMateLen || exact_proven <= kDepthMaxMateLen) {
        tier[i] = 4;  // 詰みの証明がある応手は試さない
      } else if (exact_disproven >= kDisprovenHint) {
        tier[i] = 1;
      } else if (disproven_len >= kDisprovenHint) {
        tier[i] = 2;
      }
      pos.undo_move(r);
    }

    // 段 1, 2: 置換表の不詰の印がある応手（USI 順、KH_CERT_VALUE=1 なら駒の価値の順）
    std::vector<std::uint32_t> by_value(replies.size());
    for (std::uint32_t i = 0; i < replies.size(); ++i) {
      by_value[i] = i;
    }
    if (std::getenv("KH_CERT_VALUE")) {
      std::stable_sort(by_value.begin(), by_value.end(), [&value](auto a, auto b) { return value[a] < value[b]; });
    }
    for (int t = 1; t <= 2; ++t) {
      for (const auto i : by_value) {
        if (tier[i] != t) {
          continue;
        }
        n.DoMove(replies[i]);
        const bool ok = Attack(n);
        n.UndoMove();
        if (ok) {
          set_[mark].choice = i;
          ++hint_hist_[t];
          return true;
        }
        if (aborted_) {
          return false;
        }
      }
    }

    // 段 3: 印の無い応手を KomoringHeights に聞く（玉の移動と駒を取る手から、取る駒の価値の大きい順、次に安い合駒）
    if (oracle_) {
      std::vector<std::uint32_t> order;
      for (std::uint32_t i = 0; i < replies.size(); ++i) {
        if (tier[i] == 3) {
          order.push_back(i);
        }
      }
      std::stable_sort(order.begin(), order.end(), [&value](auto a, auto b) { return value[a] < value[b]; });
      for (const auto i : order) {
        n.DoMove(replies[i]);
        ++oracle_calls_;
        const auto state = oracle_(pos);
        bool ok = false;
        if (state == NodeState::kDisproven || state == NodeState::kRepetition) {
          ++oracle_hits_;
          ok = Attack(n);
        } else if (state == NodeState::kUnknown) {
          ++oracle_unknown_;
          if (oracle_exhausted_ && oracle_exhausted_()) {
            Abort("cert node budget");
          }
        }
        n.UndoMove();
        if (ok) {
          set_[mark].choice = i;
          ++hint_hist_[3];
          return true;
        }
        if (aborted_) {
          return false;
        }
      }
    }
    Rollback(mark);
    return false;
  }

  void Abort(const std::string& why) {
    if (!aborted_) {
      aborted_ = true;
      abort_reason_ = why;
    }
  }

  /// 検査器の Replay::no_mate と同じ幅優先の順に添字を書く
  void Emit(Position& root, bool root_is_or, CertificateResult& out) {
    std::vector<std::uint32_t> choices;
    std::vector<std::string> queue;
    std::unordered_set<std::string> seen;
    auto reply_of = [&](Position& d, std::string& next) {
      const auto i = set_.at(member_.at(KeyOf(false, d))).choice;
      choices.push_back(i);
      const auto replies = OrderedLegal(d);
      StateInfo si;
      d.do_move(replies[i], si);
      next = d.sfen(1);
      d.undo_move(replies[i]);
    };
    std::string first;
    if (root_is_or) {
      first = root.sfen(1);
    } else {
      reply_of(root, first);
    }
    queue.push_back(first);
    seen.insert(first);
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      Position pos;
      StateInfo si0;
      pos.set(queue[qi], &si0, Threads.main());
      for (const auto m : OrderedChecks(pos)) {
        StateInfo si1;
        pos.do_move(m, si1);
        std::string next;
        reply_of(pos, next);
        pos.undo_move(m);
        if (seen.insert(next).second) {
          queue.push_back(next);
        }
      }
    }
    out.kind = "nm2";
    out.positions = queue.size();
    out.choices = choices.size();
    out.certificate = EncodeCertificate("nm2", choices, out.bytes);
    out.built = true;
  }

  tt::TranspositionTable& tt_;
  Color attacker_;
  std::uint64_t step_limit_;
  std::function<NodeState(Position&)> oracle_;
  std::uint64_t steps_{0};
  std::uint32_t max_depth_{0};
  bool aborted_{false};
  std::string abort_reason_;
  std::vector<Entry> set_;
  std::unordered_map<std::string, std::uint32_t> member_;
  std::uint64_t attack_members_{0};
  std::uint64_t hint_hist_[4]{};
  std::uint64_t oracle_calls_{0};
  std::uint64_t oracle_hits_{0};
  std::uint64_t oracle_unknown_{0};
};

/// 閉集合（nm2）を探す（深さ優先で見つからなかったときの二の手）。攻め方の局面のグラフを幅優先で広げ、各王手には応手を
/// 1 つ選ぶ（安全ゲームの
/// 最大不動点）。王手のどの応手も詰み（応手が無い、置換表に詰みの証明がある、悪い局面へ行く）になった
/// 局面は悪い局面とし、それを選んでいた親の王手は応手を選び直す。残った局面が閉集合。
/// 置換表は応手の順を決めるヒントにだけ使う（検査器はそれを信じない）。
class NoMateBfsBuilder {
 public:
  NoMateBfsBuilder(tt::TranspositionTable& tt,
                   Color attacker,
                   std::uint64_t step_limit,
                   std::uint64_t position_limit,
                   std::function<NodeState(Position&)> oracle)
      : tt_{tt},
        attacker_{attacker},
        step_limit_{step_limit},
        position_limit_{position_limit},
        oracle_{std::move(oracle)} {}

  bool Build(Position& root, bool root_is_or, CertificateResult& out) {
    root_sfen_ = root.sfen(1);
    root_is_or_ = root_is_or;
    bool ok = true;
    if (root_is_or) {
      root_target_ = Intern(root);
    } else {
      ok = ChooseRoot();
    }
    while (ok && !aborted_ && head_ < queue_.size()) {
      const auto id = queue_[head_++];
      if (!nodes_[id].bad) {
        Expand(id);
      }
      ok = !RootBad();
    }
    out.steps = steps_;
    out.max_depth = 0;
    if (std::getenv("KH_CERT_DEBUG")) {
      std::size_t bad = 0, expanded = 0, edges = 0;
      for (const auto& x : nodes_) {
        bad += x.bad;
        expanded += x.expanded;
        edges += x.edges.size();
      }
      std::cerr << "nm2 debug: nodes " << nodes_.size() << " expanded " << expanded << " bad " << bad << " edges "
                << edges << " steps " << steps_ << " queue " << queue_.size() - head_
                << " taken(existing,nocheck,tt,capture,other) " << hint_hist_[0] << "," << hint_hist_[1] << ","
                << hint_hist_[2] << "," << hint_hist_[3] << "," << hint_hist_[4] << " oracle " << oracle_calls_ << "/"
                << oracle_hits_ << " unknown " << oracle_unknown_ << std::endl;
    }
    if (aborted_) {
      out.reason = abort_reason_;
      return false;
    }
    if (!ok) {
      out.reason = "no closed set";
      return false;
    }
    Emit(out);
    return true;
  }

 private:
  static constexpr std::uint32_t kRoot = std::numeric_limits<std::uint32_t>::max();
  static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
  /// この長さ以上の不詰が置換表にあれば、KomoringHeights に聞かずに採る
  static constexpr MateLen kDisprovenHint = MateLen{1000};

  struct Edge {
    std::uint32_t target{kNone};  ///< 選んだ応手のあとの局面
    std::uint32_t reply{0};       ///< 選んだ応手の添字（USI 順）
  };
  struct ANode {
    std::string sfen;
    std::vector<Edge> edges;                                     ///< 王手ごと（USI 順）
    std::vector<std::pair<std::uint32_t, std::uint32_t>> preds;  ///< この局面を選んでいる (親, 王手)
    bool expanded{false};
    bool bad{false};
  };

  bool RootBad() const { return root_target_ == kNone || nodes_[root_target_].bad; }

  /// 局面の番号（無ければ作って広げる列に入れる）
  std::uint32_t Intern(const Position& pos) {
    auto key = pos.sfen(1);
    if (const auto it = index_.find(key); it != index_.end()) {
      return it->second;
    }
    const auto id = static_cast<std::uint32_t>(nodes_.size());
    if (nodes_.size() >= position_limit_) {
      Abort("position limit");
    }
    index_.emplace(key, id);
    nodes_.push_back(ANode{std::move(key)});
    queue_.push_back(id);
    return id;
  }

  /// 局面の番号（無ければ kNone）
  std::uint32_t Find(const Position& pos) const {
    const auto it = index_.find(pos.sfen(1));
    return it == index_.end() ? kNone : it->second;
  }

  /// 防御局面 d（王手のあと）で、悪くない局面へ行く応手を選ぶ。無ければ false。
  bool Choose(Position& d, Edge& edge) {
    ++steps_;
    if (steps_ > step_limit_) {
      Abort("step limit");
      return false;
    }
    const auto replies = OrderedLegal(d);
    struct Cand {
      std::uint32_t idx;
      int klass;  // 0: 既にある局面、1: 王手の無い新しい局面、2: 置換表に不詰の印、3: 玉の移動・駒を取る、4: 合駒
      MateLen disproven;
      std::size_t checks;
      int value;  // 3: 取った駒の価値の大きい順（負）、4: 打つ・動かす駒の価値の小さい順
    };
    std::vector<Cand> cands;
    cands.reserve(replies.size());
    for (std::uint32_t i = 0; i < replies.size(); ++i) {
      StateInfo si;
      const Move r = replies[i];
      const bool capture = d.capture(r);
      const bool king_move = !is_drop(r) && type_of(d.moved_piece_before(r)) == KING;
      int value = 0;
      if (capture) {
        value = -PieceValueForCert(type_of(d.piece_on(to_sq(r))));
      } else if (!king_move) {
        value = PieceValueForCert(is_drop(r) ? move_dropped_piece(r) : type_of(d.moved_piece_before(r)));
      }
      d.do_move(r, si);
      const auto id = Find(d);
      Cand c{i, (capture || king_move) ? 3 : 4, kMinus1MateLen, 0, value};
      bool skip = false;
      if (id != kNone) {
        skip = nodes_[id].bad;
        c.klass = 0;
      } else {
        const auto [disproven_len, proven_len] = Range(d);
        if (proven_len <= kDepthMaxMateLen) {
          skip = true;  // 詰みの証明がある応手は閉集合に入らない
        } else {
          c.disproven = disproven_len;
          c.checks = OrderedChecks(d).size();
          if (c.checks == 0) {
            c.klass = 1;
          } else if (disproven_len >= kDisprovenHint) {
            c.klass = 2;
          }
        }
      }
      d.undo_move(replies[i]);
      if (!skip) {
        cands.push_back(c);
      }
    }
    std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
      if (a.klass != b.klass) {
        return a.klass < b.klass;
      }
      if (a.disproven != b.disproven) {
        return a.disproven > b.disproven;
      }
      if (a.value != b.value) {
        return a.value < b.value;
      }
      if (a.checks != b.checks) {
        return a.checks < b.checks;
      }
      return a.idx < b.idx;
    });

    for (const auto& c : cands) {
      StateInfo si;
      d.do_move(replies[c.idx], si);
      bool take = c.klass <= 2;
      if (!take && oracle_) {
        // 置換表に印の無い新しい局面: KomoringHeights に聞く（不詰なら採る、詰みなら外す、未決なら次へ）
        ++oracle_calls_;
        const auto state = oracle_(d);
        take = (state == NodeState::kDisproven || state == NodeState::kRepetition);
        oracle_hits_ += take;
        if (state == NodeState::kUnknown) {
          ++oracle_unknown_;
          if (oracle_exhausted_ && oracle_exhausted_()) {
            d.undo_move(replies[c.idx]);
            Abort("cert node budget");
            return false;
          }
        }
      } else if (!oracle_) {
        take = true;
      }
      if (take) {
        ++hint_hist_[c.klass];
        edge.target = Intern(d);
        edge.reply = c.idx;
      }
      d.undo_move(replies[c.idx]);
      if (take) {
        return true;
      }
      if (aborted_) {
        return false;
      }
    }
    return false;
  }

  /// 攻め方の局面 a の置換表の (最長不詰手数, 最短詰み手数)
  std::pair<MateLen, MateLen> Range(const Position& a) const {
    const auto query = tt_.BuildQueryByKey(BoardKeyHandPair{a.state()->board_key(), a.hand_of(attacker_)});
    return query.FinalRange();
  }

  bool ChooseRoot() {
    Position pos;
    StateInfo si;
    pos.set(root_sfen_, &si, Threads.main());
    Edge e;
    if (!Choose(pos, e)) {
      root_target_ = kNone;
      return false;
    }
    root_target_ = e.target;
    root_reply_ = e.reply;
    nodes_[e.target].preds.emplace_back(kRoot, 0);
    return true;
  }

  /// 親 p の王手 ci の応手を選び直す（p が kRoot なら根の応手）。選べなければ false。
  bool Rechoose(std::uint32_t p, std::uint32_t ci) {
    if (p == kRoot) {
      return ChooseRoot();
    }
    Position pos;
    StateInfo si0;
    pos.set(nodes_[p].sfen, &si0, Threads.main());
    const auto checks = OrderedChecks(pos);
    StateInfo si1;
    pos.do_move(checks[ci], si1);
    Edge e;
    if (!Choose(pos, e)) {
      return false;
    }
    nodes_[p].edges[ci] = e;
    nodes_[e.target].preds.emplace_back(p, ci);
    return true;
  }

  void Expand(std::uint32_t id) {
    Position pos;
    StateInfo si0;
    pos.set(nodes_[id].sfen, &si0, Threads.main());
    const auto checks = OrderedChecks(pos);
    nodes_[id].edges.assign(checks.size(), Edge{});
    nodes_[id].expanded = true;
    for (std::uint32_t ci = 0; ci < checks.size(); ++ci) {
      StateInfo si1;
      pos.do_move(checks[ci], si1);
      Edge e;
      const bool ok = Choose(pos, e);
      pos.undo_move(checks[ci]);
      if (aborted_) {
        return;
      }
      if (!ok) {
        MarkBad(id);
        return;
      }
      nodes_[id].edges[ci] = e;
      nodes_[e.target].preds.emplace_back(id, ci);
    }
  }

  /// id を悪い局面にし、それを選んでいた王手の応手を選び直す（できなければ親も悪い局面に）
  void MarkBad(std::uint32_t id) {
    std::vector<std::uint32_t> stack{id};
    while (!stack.empty() && !aborted_) {
      const auto x = stack.back();
      stack.pop_back();
      if (nodes_[x].bad) {
        continue;
      }
      nodes_[x].bad = true;
      const auto preds = std::move(nodes_[x].preds);
      nodes_[x].preds.clear();
      for (const auto& [p, ci] : preds) {
        if (p == kRoot) {
          if (root_target_ == x && !Rechoose(kRoot, 0)) {
            root_target_ = kNone;
          }
          continue;
        }
        if (nodes_[p].bad || nodes_[p].edges[ci].target != x) {
          continue;  // 古い印
        }
        if (!Rechoose(p, ci)) {
          stack.push_back(p);
        }
      }
    }
  }

  void Abort(const std::string& why) {
    if (!aborted_) {
      aborted_ = true;
      abort_reason_ = why;
    }
  }

  /// 検査器の Replay::no_mate と同じ幅優先の順に添字を書く
  void Emit(CertificateResult& out) {
    std::vector<std::uint32_t> choices;
    if (!root_is_or_) {
      choices.push_back(root_reply_);
    }
    std::vector<std::uint32_t> order{root_target_};
    std::vector<bool> seen(nodes_.size(), false);
    seen[root_target_] = true;
    for (std::size_t qi = 0; qi < order.size(); ++qi) {
      const auto& node = nodes_[order[qi]];
      for (const auto& e : node.edges) {
        choices.push_back(e.reply);
        if (!seen[e.target]) {
          seen[e.target] = true;
          order.push_back(e.target);
        }
      }
    }
    out.kind = "nm2";
    out.positions = order.size();
    out.choices = choices.size();
    out.certificate = EncodeCertificate("nm2", choices, out.bytes);
    out.built = true;
  }

  tt::TranspositionTable& tt_;
  Color attacker_;
  std::uint64_t step_limit_;
  std::uint64_t position_limit_;
  std::string root_sfen_;
  bool root_is_or_{true};
  std::uint32_t root_target_{kNone};
  std::uint32_t root_reply_{0};
  std::uint64_t steps_{0};
  bool aborted_{false};
  std::string abort_reason_;
  std::vector<ANode> nodes_;
  std::unordered_map<std::string, std::uint32_t> index_;
  std::vector<std::uint32_t> queue_;
  std::size_t head_{0};
  std::uint64_t hint_hist_[5]{};
  std::function<NodeState(Position&)> oracle_;
  std::uint64_t oracle_calls_{0};
  std::uint64_t oracle_hits_{0};
  std::uint64_t oracle_unknown_{0};

 public:
  /// 補いの探索の予算を使い切ったか
  std::function<bool()> oracle_exhausted_;
};

/// 詰みの証明（m1）を探す。攻め方の局面では置換表の詰みの長さの短い王手から、防御局面では全部の応手。
/// 置換表に詰みの印が無い攻め方の局面は、KomoringHeights で探索し直す（`research`）。
class MateBuilder {
 public:
  MateBuilder(tt::TranspositionTable& tt, std::uint64_t step_limit, std::function<void(Node&)> research)
      : tt_{tt}, step_limit_{step_limit}, research_{std::move(research)} {}

  bool Build(Node& n, CertificateResult& out) {
    bool ok = false;
    if (n.IsOrNode()) {
      ok = Attack(n);
    } else {
      ok = Defense(n);
    }
    out.steps = steps_;
    out.max_depth = max_depth_;
    if (!ok) {
      out.reason = aborted_ ? abort_reason_ : "no proof";
      return false;
    }
    Emit(n, out);
    return true;
  }

 private:
  std::vector<std::uint32_t> Candidates(Node& n, const std::vector<Move>& checks) {
    std::vector<std::pair<MateLen, std::uint32_t>> cands;
    const auto [mate_move, hand] = CheckMate1Ply(n);
    for (std::uint32_t i = 0; i < checks.size(); ++i) {
      if (checks[i] == mate_move) {
        cands.emplace_back(kZeroMateLen, i);
        continue;
      }
      const auto query = tt_.BuildChildQuery(n, checks[i]);
      const auto [disproven_len, proven_len] = query.FinalRange();
      if (proven_len <= kDepthMaxMateLen) {
        cands.emplace_back(proven_len, i);
      }
    }
    std::stable_sort(cands.begin(), cands.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::uint32_t> order;
    for (const auto& c : cands) {
      order.push_back(c.second);
    }
    return order;
  }

  bool Attack(Node& n) {
    const auto key = FullKey(n.Pos());
    if (choice_.count(key)) {
      return true;
    }
    if (open_.count(key) || failed_.count(key)) {
      return false;
    }
    if (++steps_ > step_limit_) {
      Abort("step limit");
      return false;
    }
    if (n.GetDepth() >= kCertMaxPly) {
      Abort("depth limit");
      return false;
    }
    max_depth_ = std::max<std::uint32_t>(max_depth_, n.GetDepth());
    open_.insert(key);
    const auto checks = OrderedChecks(n.Pos());
    auto cands = Candidates(n, checks);
    if (cands.empty() && !checks.empty()) {
      research_(n);
      cands = Candidates(n, checks);
    }
    bool ok = false;
    for (const auto i : cands) {
      n.DoMove(checks[i]);
      ok = Defense(n);
      n.UndoMove();
      if (ok) {
        choice_.emplace(key, i);
        break;
      }
      if (aborted_) {
        break;
      }
    }
    open_.erase(key);
    if (!ok && !aborted_) {
      failed_.insert(key);
    }
    return ok;
  }

  bool Defense(Node& n) {
    const auto replies = OrderedLegal(n.Pos());
    if (replies.empty()) {
      return n.Pos().in_check();
    }
    for (const auto r : replies) {
      n.DoMove(r);
      const bool ok = Attack(n);
      n.UndoMove();
      if (!ok) {
        return false;
      }
    }
    return true;
  }

  void Abort(const std::string& why) {
    if (!aborted_) {
      aborted_ = true;
      abort_reason_ = why;
    }
  }

  /// 検査器の MateWalk と同じ深さ優先の順に添字を書く
  void EmitAttack(Position& pos, std::vector<std::uint32_t>& out) {
    const auto key = FullKey(pos);
    if (closed_.count(key)) {
      return;
    }
    const auto i = choice_.at(key);
    out.push_back(i);
    const auto checks = OrderedChecks(pos);
    StateInfo si;
    pos.do_move(checks[i], si);
    EmitDefense(pos, out);
    pos.undo_move(checks[i]);
    closed_.insert(key);
  }

  void EmitDefense(Position& pos, std::vector<std::uint32_t>& out) {
    for (const auto r : OrderedLegal(pos)) {
      StateInfo si;
      pos.do_move(r, si);
      EmitAttack(pos, out);
      pos.undo_move(r);
    }
  }

  void Emit(Node& n, CertificateResult& out) {
    std::vector<std::uint32_t> choices;
    if (n.IsOrNode()) {
      EmitAttack(n.Pos(), choices);
    } else {
      EmitDefense(n.Pos(), choices);
    }
    out.kind = "m1";
    out.positions = closed_.size();
    out.choices = choices.size();
    out.certificate = EncodeCertificate("m1", choices, out.bytes);
    out.built = true;
  }

  tt::TranspositionTable& tt_;
  std::uint64_t step_limit_;
  std::function<void(Node&)> research_;
  std::uint64_t steps_{0};
  std::uint32_t max_depth_{0};
  bool aborted_{false};
  std::string abort_reason_;
  std::unordered_map<std::string, std::uint32_t> choice_;
  std::unordered_set<std::string> open_;
  std::unordered_set<std::string> failed_;
  std::unordered_set<std::string> closed_;
};
}  // namespace

CertificateResult KomoringHeights::BuildCertificate(const Position& root,
                                                    bool is_root_or_node,
                                                    NodeState state,
                                                    std::uint64_t node_budget,
                                                    std::uint64_t step_limit,
                                                    std::uint64_t oracle_budget) {
  CertificateResult result;
  auto& pos = const_cast<Position&>(root);
  Node node{pos, is_root_or_node};

  if (state == NodeState::kProven) {
    // 補いの探索のために、探索局面数の上限をこの組み立て用に張り直す。node_budget は本探索に足す分（nm2 と同じ）
    const auto nodes_before = monitor_.MoveCount();
    const auto max_nodes = std::numeric_limits<std::uint64_t>::max();
    monitor_.NewSearch(
        tt_.Capacity(), max_nodes,
        node_budget == 0 || node_budget > max_nodes - nodes_before ? max_nodes : nodes_before + node_budget,
        option_.exact_nodes_limit);
    MateBuilder builder{tt_, step_limit, [this](Node& n) {
                          const auto len = kDepthMaxMateLen - n.GetDepth();
                          expansion_list_[tl_thread_id].Emplace(tt_, n, len, true, BitSet64::Full(), 1);
                          std::uint32_t inc_flag = 0;
                          SearchImpl(n, kInfinitePnDn, kInfinitePnDn, len, inc_flag);
                          expansion_list_[tl_thread_id].Pop();
                        }};
    builder.Build(node, result);
    result.search_nodes = monitor_.MoveCount() - nodes_before;
    if (result.kind.empty()) {
      result.kind = "m1";
    }
  } else if (state == NodeState::kDisproven || state == NodeState::kRepetition) {
    const auto nodes_before = monitor_.MoveCount();
    const auto oracle_nodes = oracle_budget;
    const auto total_limit = node_budget == 0 || node_budget > std::numeric_limits<std::uint64_t>::max() - nodes_before
                                 ? std::numeric_limits<std::uint64_t>::max()
                                 : nodes_before + node_budget;
    monitor_.NewSearch(tt_.Capacity(), std::numeric_limits<std::uint64_t>::max(), total_limit,
                       option_.exact_nodes_limit);
    std::uint64_t phase_limit = total_limit;
    auto oracle = [this, oracle_nodes, &phase_limit](Position& p) {
      // 攻め方の局面 p は不詰か。置換表を残したまま根として探索する（1 問あたり oracle_nodes まで）。
      const auto now = monitor_.MoveCount();
      if (now >= phase_limit) {
        return NodeState::kUnknown;
      }
      monitor_.SetMoveLimit(std::min(phase_limit, now + oracle_nodes));
      Node n{p, true};
      expansion_list_[tl_thread_id].Emplace(tt_, n, kDepthMaxMateLen, true, BitSet64::Full(), 1);
      std::uint32_t inc_flag = 0;
      const auto r = SearchImpl(n, kInfinitePnDn, kInfinitePnDn, kDepthMaxMateLen, inc_flag);
      expansion_list_[tl_thread_id].Pop();
      monitor_.SetMoveLimit(phase_limit);
      return r.GetNodeState();
    };
    // まず TSUME の Checker と同じ形の深さ優先（予算の半分まで）、だめなら幅優先の不動点（残り全部）
    const auto dfs_limit = total_limit == std::numeric_limits<std::uint64_t>::max()
                               ? total_limit
                               : nodes_before + (total_limit - nodes_before) / 2;
    phase_limit = dfs_limit;
    monitor_.SetMoveLimit(dfs_limit);
    NoMateBuilder builder{tt_, node.OrColor(), step_limit, oracle};
    builder.oracle_exhausted_ = [this, dfs_limit]() { return monitor_.MoveCount() >= dfs_limit; };
    builder.Build(node, result);
    if (!result.built) {
      const auto first_reason = result.reason;
      const auto first_steps = result.steps;
      phase_limit = total_limit;
      monitor_.SetMoveLimit(total_limit);
      CertificateResult second;
      NoMateBfsBuilder bfs{tt_, node.OrColor(), step_limit, step_limit, oracle};
      bfs.oracle_exhausted_ = [this, total_limit]() { return monitor_.MoveCount() >= total_limit; };
      bfs.Build(pos, is_root_or_node, second);
      second.steps += first_steps;
      if (!second.built) {
        second.reason = "dfs: " + first_reason + "; bfs: " + second.reason;
      }
      result = second;
      result.method = "bfs";
    } else {
      result.method = "dfs";
    }
    result.search_nodes = monitor_.MoveCount() - nodes_before;
    if (result.kind.empty()) {
      result.kind = "nm2";
    }
  }
  return result;
}
namespace {
std::optional<std::vector<std::uint32_t>> DecodeChoices(const std::string& body) {
  static const std::string kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::uint32_t bits = 0;
  int nbits = 0;
  std::vector<std::uint8_t> bytes;
  for (const char ch : body) {
    const auto v = kB64.find(ch);
    if (v == std::string::npos) {
      return std::nullopt;
    }
    bits = (bits << 6) | static_cast<std::uint32_t>(v);
    nbits += 6;
    if (nbits >= 8) {
      nbits -= 8;
      bytes.push_back(static_cast<std::uint8_t>(bits >> nbits));
      bits &= (1u << nbits) - 1;
    }
  }
  if (bits != 0) {
    return std::nullopt;
  }
  std::vector<std::uint32_t> out;
  std::uint32_t v = 0;
  int shift = 0;
  for (const auto b : bytes) {
    if (shift > 28) {
      return std::nullopt;
    }
    v |= static_cast<std::uint32_t>(b & 0x7f) << shift;
    if ((b & 0x80) == 0) {
      out.push_back(v);
      v = 0;
      shift = 0;
    } else {
      shift += 7;
    }
  }
  if (shift != 0) {
    return std::nullopt;
  }
  return out;
}
}  // namespace

std::string DescribeCertificate(const std::string& sfen, const std::string& certificate, bool verbose) {
  std::ostringstream os;
  const auto dot = certificate.find('.');
  if (dot == std::string::npos) {
    return "malformed";
  }
  const auto tag = certificate.substr(0, dot);
  const auto choices = DecodeChoices(certificate.substr(dot + 1));
  if (!choices) {
    return "malformed body";
  }
  std::size_t next = 0;
  auto take = [&]() -> std::optional<std::uint32_t> {
    if (next >= choices->size()) {
      return std::nullopt;
    }
    return (*choices)[next++];
  };
  Position root;
  StateInfo si_root;
  root.set(sfen, &si_root, Threads.main());
  const Color attacker = root.in_check() ? ~root.side_to_move() : root.side_to_move();
  if (tag == "nm2") {
    std::vector<std::string> queue;
    std::unordered_set<std::string> members;
    if (root.side_to_move() == attacker) {
      queue.push_back(root.sfen(1));
    } else {
      const auto replies = OrderedLegal(root);
      const auto c = take();
      if (!c || *c >= replies.size()) {
        return "nm2 rejected: root reply";
      }
      StateInfo si;
      root.do_move(replies[*c], si);
      queue.push_back(root.sfen(1));
      if (verbose) {
        os << "root reply " << USI::move(replies[*c]) << "\n";
      }
      root.undo_move(replies[*c]);
    }
    members.insert(queue[0]);
    std::size_t total_checks = 0;
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
      Position pos;
      StateInfo si0;
      pos.set(queue[qi], &si0, Threads.main());
      const auto checks = OrderedChecks(pos);
      total_checks += checks.size();
      if (verbose) {
        os << "member " << qi << " " << queue[qi] << " checks " << checks.size() << ":";
      }
      for (const auto check : checks) {
        StateInfo si1;
        StateInfo si2;
        pos.do_move(check, si1);
        const auto replies = OrderedLegal(pos);
        const auto c = take();
        if (!c || *c >= replies.size()) {
          return "nm2 rejected: reply index at member " + std::to_string(qi);
        }
        pos.do_move(replies[*c], si2);
        const auto key = pos.sfen(1);
        if (verbose) {
          os << " " << USI::move(check) << "/" << USI::move(replies[*c]);
        }
        pos.undo_move(replies[*c]);
        pos.undo_move(check);
        if (members.insert(key).second) {
          queue.push_back(key);
        }
      }
      if (verbose) {
        os << "\n";
      }
    }
    if (next != choices->size()) {
      return "nm2 rejected: unused indices";
    }
    os << "nm2 accepted: members " << queue.size() << " checks " << total_checks << " choices " << choices->size();
    return os.str();
  }
  if (tag == "m1") {
    std::unordered_map<std::string, std::uint32_t> closed;
    std::unordered_set<std::string> open;
    std::function<std::optional<std::uint32_t>(Position&, int)> attack;
    std::function<std::optional<std::uint32_t>(Position&, int)> defense =
        [&](Position& pos, int depth) -> std::optional<std::uint32_t> {
      const auto replies = OrderedLegal(pos);
      if (replies.empty()) {
        return pos.in_check() ? std::optional<std::uint32_t>{0} : std::nullopt;
      }
      std::uint32_t most = 0;
      for (const auto r : replies) {
        StateInfo si;
        pos.do_move(r, si);
        const auto below = attack(pos, depth + 1);
        pos.undo_move(r);
        if (!below) {
          return std::nullopt;
        }
        most = std::max(most, *below + 1);
      }
      return most;
    };
    attack = [&](Position& pos, int depth) -> std::optional<std::uint32_t> {
      const auto key = pos.sfen(1);
      if (const auto it = closed.find(key); it != closed.end()) {
        return it->second;
      }
      if (depth >= 1000 || !open.insert(key).second) {
        return std::nullopt;
      }
      const auto c = take();
      const auto checks = OrderedChecks(pos);
      if (!c || *c >= checks.size()) {
        return std::nullopt;
      }
      StateInfo si;
      pos.do_move(checks[*c], si);
      const auto below = defense(pos, depth + 1);
      pos.undo_move(checks[*c]);
      open.erase(key);
      if (!below) {
        return std::nullopt;
      }
      closed.emplace(key, *below + 1);
      return *below + 1;
    };
    std::optional<std::uint32_t> plies;
    if (root.side_to_move() == attacker) {
      plies = attack(root, 0);
    } else if (root.in_check()) {
      plies = defense(root, 0);
    }
    if (!plies || next != choices->size()) {
      return "m1 rejected";
    }
    os << "m1 accepted: proved attack positions " << closed.size() << " plies " << *plies << " choices "
       << choices->size();
    return os.str();
  }
  return "unknown tag";
}
}  // namespace komori

/**
 * @file rule_f1.hpp
 *
 * TSUME fork: rule F "classical" = F1 + F2 of TSUME's rules contract (`docs/rules.md`, rule F, "The ply bound counts
 * rule-F plies"), ported from TSUME's Rust solver (`tools/tsume-solver/src/solver.rs` `oracle` and friends,
 * `construct.rs`, `exact.rs` `designated_main_line`). It runs outside KomoringHeights' df-pn, after it, and decides
 * mate lengths and the designated main line; the df-pn itself is unchanged (it searches under F2 alone).
 *
 * The credit oracle `Oracle::Mate(n, b)` answers "is `n` mate within `b` rule-F plies?" as yes / no / unknown (budget).
 *
 * - Attack node: no at b = 0; else yes iff some check (USI order, stop at the first yes) leads to a defence node that is
 *   mate within b - 1.
 * - Defence node: its replies are KomoringHeights' MovePicker replies, so F2 has already removed the futile drops of an
 *   all-drop node (`rule_f.hpp`). No reply: yes (mate, or every reply futile). Else no at b = 0. Else, when the node is
 *   a *credit line* (one sliding checker with empty squares between, and the replies hold both drops and other
 *   replies), the F1 test below; otherwise every reply's child must be mate within b - 1.
 * - Credit line at bound k (k >= 2, else no): every other reply's child must be mate within k - 1. With q = the largest
 *   even bound <= k and W = "some other reply's child is not mate within q - 2" (dist_other = q), a drop r is useless
 *   when some capture form of the checker (non-promotion first, then promotion; legal checks only) leads to a defence
 *   node E_r that is mate within q, and W holds. Neither the drop nor the capture consumes any of the bound. A drop that
 *   is not useless needs its child mate within k - 1. (Rust `oracle_credit_line`, `oracle_witness`, `oracle_capture`.)
 *
 * Termination: every step lowers the bound, except the credit step (E_r is asked at q <= k), which lowers the
 * defender's hand by the dropped piece, so (bound, defender hand) decreases lexicographically. The table keeps, per
 * position, the smallest bound proven mate and the largest bound proven not mate (a mate within b is a mate within every
 * larger bound, a refutation at b holds at every smaller one); unknown is never stored. An optional *shortcut* may
 * answer "mate within b" from elsewhere (KomoringHeights' bounded F2 search): sound because a mate within b under F2 is
 * a mate within b under F1 + F2 (`docs/rules.md`: plain or F2 mate within b implies F mate within b).
 *
 * `MainLine` then builds, from yes / no questions to the oracle, the part of the solution graph the designated main
 * line reads (Rust `construct.rs` + `exact.rs`): mate length by ascending bounds, correct moves C(n) at attack nodes,
 * the longest replies L(m) that are not useless at defence nodes (F1 flags: a drop at a credit line is useless when a
 * capture form's E is mate within dist_other, the exact longest other reply), Amari / Clean (rule C), P(m), and the walk
 * that keeps the child whose Clean equals the node's, ties on the main-line key (USI without '+', then the promotion
 * before its non-promoting twin).
 */
#ifndef KOMORI_RULE_F1_HPP_
#define KOMORI_RULE_F1_HPP_

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../usi.h"
#include "move_picker.hpp"
#include "node.hpp"
#include "rule_f.hpp"

namespace komori {
namespace rule_f1 {
/// 3 値の答え
enum class Tri : std::uint8_t { kNo, kYes, kUnknown };

inline Tri And3(Tri a, Tri b) {
  if (a == Tri::kNo || b == Tri::kNo) {
    return Tri::kNo;
  }
  if (a == Tri::kUnknown || b == Tri::kUnknown) {
    return Tri::kUnknown;
  }
  return Tri::kYes;
}
inline Tri Or3(Tri a, Tri b) {
  if (a == Tri::kYes || b == Tri::kYes) {
    return Tri::kYes;
  }
  if (a == Tri::kUnknown || b == Tri::kUnknown) {
    return Tri::kUnknown;
  }
  return Tri::kNo;
}
inline Tri Not3(Tri a) {
  return a == Tri::kYes ? Tri::kNo : a == Tri::kNo ? Tri::kYes : Tri::kUnknown;
}

/// 手の USI の文字列の順と同じ順の整数（文字列を作らずに並べる）。盤上の手 "7c8c" / "7c8c+" は数字 < 英大文字なので
/// 打つ手 "P*7b" より先。打つ手は駒の文字（B G L N P R S）、升の順
inline std::uint32_t UsiKey(Move m) {
  const Square to = to_sq(m);
  if (is_drop(m)) {
    static constexpr char kLetter[] = {' ', 'P', 'L', 'N', 'S', 'B', 'R', 'G'};
    const auto pt = static_cast<int>(move_dropped_piece(m));
    const char c = (pt >= 1 && pt <= 7) ? kLetter[pt] : 'Z';
    return (1U << 30) | (static_cast<std::uint32_t>(c) << 16) | (static_cast<std::uint32_t>(file_of(to)) << 8) |
           static_cast<std::uint32_t>(rank_of(to));
  }
  const Square from = from_sq(m);
  return (static_cast<std::uint32_t>(file_of(from)) << 20) | (static_cast<std::uint32_t>(rank_of(from)) << 16) |
         (static_cast<std::uint32_t>(file_of(to)) << 12) | (static_cast<std::uint32_t>(rank_of(to)) << 8) |
         (is_promote(m) ? 1U : 0U);
}

/// 局面の手（KomoringHeights の MovePicker）を USI の順で（文字列なし）
inline std::vector<Move> SortedMoveList(const Node& n) {
  std::vector<Move> out;
  for (const auto& m : MovePicker{n}) {
    out.push_back(m.move);
  }
  std::sort(out.begin(), out.end(), [](Move a, Move b) { return UsiKey(a) < UsiKey(b); });
  return out;
}

/// 局面の手（KomoringHeights の MovePicker）を USI の文字列の順で
inline std::vector<std::pair<std::string, Move>> SortedMoves(const Node& n) {
  std::vector<std::pair<std::string, Move>> out;
  for (const auto& m : MovePicker{n}) {
    out.emplace_back(USI::move(m.move), m.move);
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  return out;
}

/// 主線の並べ方の鍵（Rust `main_line_key`）: '+' を除いた USI、次に成を不成より先に
inline std::pair<std::string, int> MainLineKey(const std::string& usi) {
  if (!usi.empty() && usi.back() == '+') {
    return {usi.substr(0, usi.size() - 1), 0};
  }
  return {usi, 1};
}

/// 王手の線（ただ 1 つの飛び駒、間に空き升）。credit line になるかどうかは応手で決まる
struct CheckLine {
  Square checker{SQ_NB};
  Bitboard between{};
  bool Interposes(Move m) const { return is_drop(m) && between.test(to_sq(m)); }
};

/// 防御局面 n の credit line（合える王手で、応手に線上への打つ手とそれ以外の両方がある）。無ければ checker = SQ_NB
inline CheckLine CreditLine(const Node& n, const std::vector<Move>& replies) {
  CheckLine line;
  const Square s = rule_f::InterposableChecker(n.Pos());
  if (s == SQ_NB) {
    return line;
  }
  line.checker = s;
  line.between = between_bb(s, n.Pos().king_square(n.Pos().side_to_move()));
  std::size_t drops = 0;
  for (const Move m : replies) {
    if (line.Interposes(m)) {
      ++drops;
    }
  }
  if (drops == 0 || drops == replies.size()) {
    line.checker = SQ_NB;
  }
  return line;
}
inline CheckLine CreditLine(const Node& n, const std::vector<std::pair<std::string, Move>>& replies) {
  std::vector<Move> moves;
  for (const auto& [usi, m] : replies) {
    moves.push_back(m);
  }
  return CreditLine(n, moves);
}

/// 打つ手のあとの攻方の局面 pos で、checker s が q の駒を取る手（不成、成の順。合法手の生成器が出し、王手になるもの）
inline std::vector<Move> CaptureForms(const Position& pos, Square s, Square q) {
  std::vector<Move> out;
  const MoveList<LEGAL_ALL> moves(pos);
  for (const bool promote : {false, true}) {
    for (const auto& em : moves) {
      const Move c = em.move;
      if (is_drop(c) || from_sq(c) != s || to_sq(c) != q || is_promote(c) != promote) {
        continue;
      }
      if (pos.gives_check(c)) {
        out.push_back(c);
      }
    }
  }
  return out;
}

/// 攻方の王手 m のあとの局面で、玉方の玉に利きの無い逃げ場所があるか（局面を進めずに、m のあとの駒の配置で利きを
/// 数える）。あれば玉の手が応手にあり（F2 は打つ手だけを外す）、m のあとの局面は 0 手では詰まない（Defense(・, 0) が
/// kNo）。false は「分からない」（局面を進めて確かめる）。Oracle の 1 手の問い（Attack(・, 1)、oracle の葉）で、王手ごとに
/// 局面を進めて応手を数えていたのを省く（2026-12-02: 主線の組み立ての pvNodes の約 8 割がここだった）。答えは変わらない
inline bool KingEscapesAfter(const Position& pos, Move m) {
  const Color us = pos.side_to_move();
  const Color them = ~us;
  const Square ksq = pos.king_square(them);
  if (ksq == SQ_NB) {
    return false;
  }
  const Square to = to_sq(m);
  const bool drop = is_drop(m);
  const Piece pc = drop ? make_piece(us, move_dropped_piece(m)) : pos.moved_piece_after(m);
  Bitboard occ = pos.pieces();
  Bitboard moved_from(ZERO);
  if (!drop) {
    moved_from = Bitboard(from_sq(m));
    occ = occ & ~moved_from;
  }
  occ = occ | Bitboard(to);
  // 玉が動いたあとは、玉の元の升を飛び駒の利きが通る
  const Bitboard occ_k = occ & ~Bitboard(ksq);
  const Bitboard mover_effect = effects_from(pc, to, occ_k);
  // 玉方の駒の無い隣の升（m で取られた玉方の駒の升 to は、玉が m の駒を取り返す升として数える）
  Bitboard cand = kingEffect(ksq) & ~(pos.pieces(them) & ~Bitboard(to));
  while (cand) {
    const Square sq = cand.pop();
    // 攻方の駒は m の前の配置で数え、動いた駒は元の升から外して行き先 to からの利きを足す（玉が to で取るなら足さない）
    if (pos.attackers_to(us, sq, occ_k) & ~moved_from) {
      continue;
    }
    if (sq != to && mover_effect.test(sq)) {
      continue;
    }
    return true;
  }
  return false;
}

/// Oracle の表の大きさの上限（エントリ数）。超えそうになったら表を空にする（答えは変わらず、費用だけが変わる）
/// oracle が局面を進めてよい深さの余白。oracle の 1 段（攻方の手、合駒と取る手）と近道の KomoringHeights の展開は
/// 局面を数手進めるので、深さが kDepthMax - kDepthMargin に達した局面では問いを kUnknown にする（Node の固定長の
/// 手の列を越えない。規約 F の取る手の確かめは同じ手数の問いのまま局面を進めるので、手数の上限だけでは深さを抑えられない）
inline constexpr int kDepthMargin = 16;

/// 局面 n から先を、oracle や近道が進めてよいか
inline bool DepthLeft(const Node& n) {
  return n.GetDepth() + kDepthMargin < kDepthMax;
}

struct OracleCaps {
  std::size_t table{1U << 20};  ///< 局面ごとの手数の範囲（1 エントリ約 48 バイト）
  std::size_t moves{1U << 18};  ///< 局面ごとの手の一覧（1 エントリ約 160 バイト）
};

/// oracle の表の 1 エントリ: 詰むと分かった最小の手数、詰まないと分かった最大の手数（どちらも正確な事実）
struct OracleEntry {
  int mate_min{std::numeric_limits<int>::max()};
  int refuted_max{-1};
  int pure_min{std::numeric_limits<int>::max()};  ///< 純粋に詰むと分かった最小の手数
};

/**
 * @brief TSUME fork（2026-12-06、threads=N の主線）: oracle の表・純粋な詰みの優越・手の一覧を、スレッドの間で分け合う。
 *
 * 表に入るのは「b 手以内に詰む」「b 手以内に詰まない」という正確な事実だけなので、どのスレッドが書いても、どのスレッドの
 * 答えも変わらない（費用だけが変わる）。shards = 1 は 1 スレッド用で、鍵を取らず、上限で全部を消す（a600aa70 と同じ）。
 * shards > 1 は鍵（mutex）を区画ごとに持ち、上限も区画ごと（区画がいっぱいなら区画を消す）。調べている最中の局面の印
 * （busy）は shards > 1 だけで使う（ABDADA の後回し）。
 */
class OracleShared {
 public:
  using MoveVec = std::vector<Move>;
  /// 優越の表が覚える盤面の数の上限（超えたら空にする）。Rust の DOMINANCE_BOARD_CAP と同じ
  static constexpr std::size_t kDominanceBoards = (std::size_t{1} << 17) / 8 * 7;
  /// 盤面ごとに覚える (攻方の持ち駒, 純粋に詰む最小の手数) の数（古いものから捨てる）。Rust と同じ
  static constexpr std::size_t kDominanceEntries = 32;

  explicit OracleShared(OracleCaps caps = OracleCaps{}, std::size_t shards = 1)
      : shards_(std::max<std::size_t>(shards, 1)) {
    const std::size_t s = shards_.size();
    if (s > 1) {
      busy_ = std::make_unique<std::atomic<std::uint32_t>[]>(kBusySlots);
      for (std::size_t i = 0; i < kBusySlots; ++i) {
        busy_[i].store(0, std::memory_order_relaxed);
      }
    }
    table_cap_ = std::max<std::size_t>(caps.table / s, 1);
    moves_cap_ = std::max<std::size_t>(caps.moves / s, 1);
    dominance_cap_ = std::max<std::size_t>(kDominanceBoards / s, 1);
  }
  OracleShared(const OracleShared&) = delete;
  OracleShared& operator=(const OracleShared&) = delete;

  bool Concurrent() const { return shards_.size() > 1; }

  /// key の表のエントリ（無ければ false）
  bool Find(Key key, OracleEntry& out) {
    auto& sh = ShardOf(key);
    ReadGuard g{sh, Concurrent()};
    const auto it = sh.table.find(key);
    if (it == sh.table.end()) {
      return false;
    }
    out = it->second;
    return true;
  }

  /// key のエントリを fn で書き換える（無ければ作る。区画がいっぱいなら先に空にする）
  template <typename F>
  void Update(Key key, F&& fn) {
    auto& sh = ShardOf(key);
    Guard g{sh, Concurrent()};
    if (sh.table.size() >= table_cap_ && sh.table.find(key) == sh.table.end()) {
      sh.table.clear();  // 上限: 空にして続ける（1 スレッドでは決定的）
    }
    fn(sh.table[key]);
  }

  /// 盤面 board で、持ち駒 hand 以下の持ち駒で bound 手以内に純粋に詰むと分かっているか
  bool Dominated(Key board, Hand hand, int bound) {
    auto& sh = ShardOf(board);
    ReadGuard g{sh, Concurrent()};
    if (const auto d = sh.dominance.find(board); d != sh.dominance.end()) {
      for (const auto& [held, b] : d->second) {
        if (b <= bound && hand_is_equal_or_superior(hand, held)) {
          return true;
        }
      }
    }
    return false;
  }

  void RecordDominance(Key board, Hand hand, int bound) {
    auto& sh = ShardOf(board);
    Guard g{sh, Concurrent()};
    if (sh.dominance.size() >= dominance_cap_ && sh.dominance.find(board) == sh.dominance.end()) {
      sh.dominance.clear();
    }
    auto& entries = sh.dominance[board];
    for (auto& [held, b] : entries) {
      if (held == hand) {
        b = std::min(b, bound);
        return;
      }
    }
    if (entries.size() >= kDominanceEntries) {
      entries.erase(entries.begin());
    }
    entries.emplace_back(hand, bound);
  }

  std::shared_ptr<const MoveVec> FindMoves(Key key) {
    auto& sh = ShardOf(key);
    ReadGuard g{sh, Concurrent()};
    const auto it = sh.moves.find(key);
    return it == sh.moves.end() ? nullptr : it->second;
  }

  void InsertMoves(Key key, std::shared_ptr<const MoveVec> moves) {
    auto& sh = ShardOf(key);
    Guard g{sh, Concurrent()};
    if (sh.moves.size() >= moves_cap_) {
      sh.moves.clear();  // 呼び手の持つ shared_ptr は生きたまま
    }
    sh.moves.emplace(key, std::move(moves));
  }

  bool HasMoves(Key key) {
    auto& sh = ShardOf(key);
    ReadGuard g{sh, Concurrent()};
    return sh.moves.find(key) != sh.moves.end();
  }

  /// 局面 key を調べ始めた / 調べ終えた（shards > 1 だけ。ABDADA）。鍵の要らない数の表（2^16 枠、鍵の衝突は
  /// 「調べている最中」と見えるだけで、後回しにする順が変わるだけ）
  void Enter(Key key) { busy_[BusySlot(key)].fetch_add(1, std::memory_order_relaxed); }
  void Leave(Key key) { busy_[BusySlot(key)].fetch_sub(1, std::memory_order_relaxed); }
  /// どれかのスレッドが局面 key を調べている最中か
  bool Busy(Key key) const { return busy_[BusySlot(key)].load(std::memory_order_relaxed) != 0; }

 private:
  static constexpr std::size_t kBusySlots = std::size_t{1} << 16;
  static std::size_t BusySlot(Key key) {
    const auto k = static_cast<std::uint64_t>(key);
    return static_cast<std::size_t>((k ^ (k >> 29)) & (kBusySlots - 1));
  }

  struct Shard {
    std::shared_mutex mu;
    std::unordered_map<Key, OracleEntry> table;
    std::unordered_map<Key, std::vector<std::pair<Hand, int>>> dominance;
    std::unordered_map<Key, std::shared_ptr<const MoveVec>> moves;
  };
  struct ReadGuard {
    Shard& sh;
    bool on;
    ReadGuard(Shard& s, bool lock) : sh{s}, on{lock} {
      if (on) {
        sh.mu.lock_shared();
      }
    }
    ~ReadGuard() {
      if (on) {
        sh.mu.unlock_shared();
      }
    }
  };
  struct Guard {
    Shard& sh;
    bool on;
    Guard(Shard& s, bool lock) : sh{s}, on{lock} {
      if (on) {
        sh.mu.lock();
      }
    }
    ~Guard() {
      if (on) {
        sh.mu.unlock();
      }
    }
  };
  Shard& ShardOf(Key key) {
    // 鍵の上位ビットで区画を選ぶ（unordered_map は下位ビットを使う）
    return shards_[shards_.size() == 1 ? 0 : static_cast<std::size_t>((static_cast<std::uint64_t>(key) >> 40) % shards_.size())];
  }

  std::vector<Shard> shards_;
  std::unique_ptr<std::atomic<std::uint32_t>[]> busy_;  ///< shards > 1 だけ
  std::size_t table_cap_{1};
  std::size_t moves_cap_{1};
  std::size_t dominance_cap_{1};
};

/// 規約 F（F1 + F2）での「b 手以内に詰むか」の oracle（Rust `Solver::oracle`）
class Oracle {
 public:
  using MoveVec = std::vector<Move>;
  /// 外から「b 手以内に詰むか」を言える近道（kUnknown は何も言わない）。f1 では、kYes は F2 で b 手以内の詰み
  /// （F でも詰む）、kNo は F2 で手数によらず詰まないとき（規約 F は詰むかどうかを変えない）だけ。F2 で b 手以内に
  /// 詰まないことは、F で b 手以内に詰まないことを意味しない
  using Shortcut = std::function<Tri(Node& n, int bound)>;
  /// 打ち切りの判定（true で予算切れ）
  using Stop = std::function<bool()>;
  /// 手を試す順の手がかり: 手 m のあとの局面の（F2 で詰まないと分かっている手数、詰むと分かっている手数）。
  /// 分からなければ (-1, INT_MAX)。順を変えるだけで、答えは変わらない（予算が足りれば）
  using Hint = std::function<std::pair<int, int>(Node& n, Move m)>;

  using Caps = OracleCaps;
  /// 局面が手数によらず詰まないと外から言えるか（true なら確か、false は何も言わない）
  using Nomate = std::function<bool(Node& n)>;

  /// f1: 規約 F の F1（credit line）を使うか。false なら応手は MovePicker のまま（rulef=2 なら F2、rulef=0 なら規約 F なし）
  Oracle(std::uint64_t node_budget,
         Shortcut shortcut = {},
         Stop stop = {},
         Hint hint = {},
         bool f1 = true,
         Caps caps = Caps{},
         Nomate nomate = {},
         OracleShared* shared = nullptr)
      : budget_{node_budget},
        shortcut_{std::move(shortcut)},
        stop_{std::move(stop)},
        hint_{std::move(hint)},
        f1_{f1},
        nomate_{std::move(nomate)},
        own_{shared == nullptr ? std::make_unique<OracleShared>(caps, 1) : nullptr},
        shared_{shared == nullptr ? own_.get() : shared} {}

  bool F1() const { return f1_; }

  /// 局面 n が手数によらず詰まないと分かるか（Nomate の近道。答えは表にも入れる）
  bool KnownNomate(Node& n) {
    if (!nomate_ || (stop_ && stop_()) || !DepthLeft(n)) {
      return false;
    }
    if (!nomate_(n)) {
      return false;
    }
    shared_->Update(n.GetKey(), [](OracleEntry& e) { e.refuted_max = std::numeric_limits<int>::max() - 1; });
    return true;
  }

  std::uint64_t Nodes() const { return nodes_; }
  bool Exhausted() const { return exhausted_; }
  /// 深さの上限で答えなかった問いがあったか
  bool DepthCutoff() const { return depth_cutoff_; }

  /// n（攻方・玉方どちらの手番でも）が bound 手以内に詰むか
  Tri Mate(Node& n, int bound) {
    if (bound < 0) {
      return Tri::kNo;
    }
    if (!DepthLeft(n)) {
      depth_cutoff_ = true;
      return Tri::kUnknown;  // 深さの上限: 答えない（表にも入れない）
    }
    const Key key = n.GetKey();
    OracleEntry found;
    if (shared_->Find(key, found)) {
      if (bound >= found.mate_min) {
        pure_ = bound >= found.pure_min;
        return Tri::kYes;
      }
      if (bound <= found.refuted_max) {
        return Tri::kNo;
      }
    }
    // 純粋な詰み（無駄合を 1 つも除かずに示した詰み）の優越（Rust の pure-mate dominance）: 盤面と手番が同じで、
    // 攻方の持ち駒が同じか多い局面が b' <= bound 手以内に純粋に詰むなら、この局面も bound 手以内に詰む
    const Key board = n.BoardKey();
    const Hand hand = n.OrHand();
    if (shared_->Dominated(board, hand, bound)) {
      pure_ = true;
      return Tri::kYes;
    }
    const bool concurrent = shared_->Concurrent();
    if (concurrent && unwind_level_ >= 0) {
      return Tri::kUnknown;  // 祖先の答えをほかのスレッドが出した: そこまで戻る（新しい仕事を始めない）
    }
    if ((budget_ != 0 && nodes_ >= budget_) || (stop_ && stop_())) {
      exhausted_ = true;
      return Tri::kUnknown;
    }
    ++nodes_;
    pure_ = false;
    if (concurrent) {
      if ((++tick_ & kAncestorCheckMask) == 0 && AncestorResolved()) {
        return Tri::kUnknown;
      }
      shared_->Enter(key);  // ほかのスレッドはこの局面を後回しにする（ABDADA）
      path_.emplace_back(key, bound);
    }
    Tri r = n.IsOrNode() ? Attack(n, bound) : Defense(n, bound);
    if (concurrent) {
      path_.pop_back();
      shared_->Leave(key);
      if (unwind_level_ == static_cast<int>(path_.size())) {
        // この局面がほかのスレッドに答えられた祖先: 覚えておいた答え（正確な事実）を返して、戻るのをやめる
        if (r == Tri::kUnknown) {
          r = unwind_answer_;
          pure_ = unwind_pure_;
        }
        unwind_level_ = -1;
      }
    }
    const bool pure = r == Tri::kYes && pure_;
    if (r != Tri::kUnknown) {
      shared_->Update(key, [&](OracleEntry& e) {
        if (r == Tri::kYes) {
          e.mate_min = std::min(e.mate_min, bound);
          if (pure) {
            e.pure_min = std::min(e.pure_min, bound);
          }
        } else {
          e.refuted_max = std::max(e.refuted_max, bound);
        }
      });
      if (r == Tri::kYes && pure) {
        shared_->RecordDominance(board, hand, bound);
      }
    }
    pure_ = pure;
    return r;
  }

  /// 局面 n の、打つ手 r（線上への合駒）の取る手のあとの局面 E のどれかが bound 手以内に詰むか（Rust `oracle_capture`）
  Tri Capture(Node& n, const CheckLine& line, Move r, int bound) {
    n.DoMove(r);
    const auto forms = CaptureForms(n.Pos(), line.checker, to_sq(r));
    Tri result = Tri::kNo;
    for (const Move c : forms) {
      n.DoMove(c);
      const Tri after = Mate(n, bound);
      n.UndoMove();
      result = Or3(result, after);
      if (result == Tri::kYes) {
        break;
      }
    }
    n.UndoMove();
    return result;
  }

 private:
  /// 子の順 order で visit(i) する（visit が true で打ち切り）。1 スレッドでは order のまま。
  /// threads=N（shards > 1）では、ほかのスレッドが調べている最中の子を後回しにし（ABDADA）、子を調べる前ごとに
  /// この局面 n の bound の答えが表に入っていないかを見る。ほかのスレッドが答えを出していればそれを返す（純粋かどうかは
  /// resolved_pure_）。表の答えは正確なので、どのスレッドの答えでも同じ。kUnknown なら最後まで自分で調べた
  template <typename Visit>
  Tri Visit2(Node& n, const MoveVec& moves, const std::vector<std::size_t>& order, int bound, Visit&& visit) {
    // visit の中の Visit2（子孫）が立てた印は、ここで消す（この局面の答えはこの局面の抜け方だけで決まる）
    if (!shared_->Concurrent()) {
      for (const auto i : order) {
        if (visit(i)) {
          break;
        }
      }
      visit_aborted_ = false;
      return Tri::kUnknown;
    }
    const Key key = n.GetKey();
    const auto resolved = [&]() {
      bool pure = false;
      const Tri t = Known(key, bound, &pure);
      resolved_pure_ = pure;
      return t;
    };
    std::vector<std::size_t> later;
    for (const auto i : order) {
      if (shared_->Busy(n.KeyAfter(moves[i]))) {
        later.push_back(i);
        continue;
      }
      if (const Tri t = resolved(); t != Tri::kUnknown) {
        visit_aborted_ = false;
        return t;
      }
      if (visit(i)) {
        visit_aborted_ = false;
        return Tri::kUnknown;
      }
      if (unwind_level_ >= 0) {
        // 祖先へ戻る途中: 残りの子を調べていないので、ここまでの途中の答え（攻方の kNo、玉方の kYes）は事実ではない。
        // 呼び手は kUnknown を返す（表にも入れない）
        visit_aborted_ = true;
        return Tri::kUnknown;
      }
    }
    for (const auto i : later) {
      if (const Tri t = resolved(); t != Tri::kUnknown) {
        visit_aborted_ = false;
        return t;
      }
      if (visit(i)) {
        visit_aborted_ = false;
        return Tri::kUnknown;
      }
      if (unwind_level_ >= 0) {
        // 祖先へ戻る途中: 残りの子を調べていないので、ここまでの途中の答え（攻方の kNo、玉方の kYes）は事実ではない。
        // 呼び手は kUnknown を返す（表にも入れない）
        visit_aborted_ = true;
        return Tri::kUnknown;
      }
    }
    visit_aborted_ = false;
    return Tri::kUnknown;
  }

  /// threads=N: 調べている道の祖先（根に近い順）のどれかの答えが表に入っていれば、その祖先まで戻る印を付ける。
  /// 答えは覚えておく（表から消えても、戻った先で使える）
  bool AncestorResolved() {
    for (std::size_t j = 0; j < path_.size(); ++j) {
      bool pure = false;
      const Tri t = Known(path_[j].first, path_[j].second, &pure);
      if (t != Tri::kUnknown) {
        unwind_level_ = static_cast<int>(j);
        unwind_answer_ = t;
        unwind_pure_ = pure;
        return true;
      }
    }
    return false;
  }

  Tri Child(Node& n, Move m, int bound) {
    n.DoMove(m);
    const Tri r = Mate(n, bound);
    n.UndoMove();
    return r;
  }

  /// 表だけで分かる答え（分からなければ kUnknown）
  Tri Known(Key key, int bound, bool* pure = nullptr) {
    if (bound < 0) {
      return Tri::kNo;
    }
    OracleEntry e;
    if (shared_->Find(key, e)) {
      if (bound >= e.mate_min) {
        if (pure != nullptr) {
          *pure = bound >= e.pure_min;
        }
        return Tri::kYes;
      }
      if (bound <= e.refuted_max) {
        return Tri::kNo;
      }
    }
    return Tri::kUnknown;
  }

  /// 局面の手（USI の順）。局面ごとに覚える（手生成と F2 の無駄合の判定は重い）
  std::shared_ptr<const MoveVec> Moves(Node& n) {
    const Key key = n.GetKey();
    if (auto found = shared_->FindMoves(key)) {
      return found;
    }
    auto moves = std::make_shared<const MoveVec>(SortedMoveList(n));
    shared_->InsertMoves(key, moves);
    return moves;
  }

  /// 手を試す順（USI の順を、手がかりで安定に並べ替える）。attack: 詰む手数の短い順。defense: 詰まない手数の長い順
  std::vector<std::size_t> Order(Node& n, const MoveVec& moves, bool attack, int bound) {
    std::vector<std::size_t> idx(moves.size());
    for (std::size_t i = 0; i < idx.size(); ++i) {
      idx[i] = i;
    }
    if (!hint_ || moves.size() < 2 || bound <= 2) {
      return idx;
    }
    std::vector<int> score(moves.size());
    for (std::size_t i = 0; i < moves.size(); ++i) {
      const auto [disproven, proven] = hint_(n, moves[i]);
      score[i] = attack ? proven : -disproven;
    }
    std::stable_sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) { return score[a] < score[b]; });
    return idx;
  }

  Tri Attack(Node& n, int bound) {
    if (bound <= 0) {
      return Tri::kNo;
    }
    const auto moves_ptr = Moves(n);
    const auto& moves = *moves_ptr;
    for (const Move m : moves) {
      bool pure = false;
      if (Known(n.KeyAfter(m), bound - 1, &pure) == Tri::kYes) {
        pure_ = pure;
        return Tri::kYes;
      }
    }
    // 1 手詰（局面を進めない判定。反則の手（打ち歩詰めなど）は手の一覧にあるかで除く）。合法手の無い詰みなので純粋
    if (!n.Pos().in_check()) {
      const Move m1 = Mate::mate_1ply(n.Pos());
      if (m1 != MOVE_NONE) {
        const auto low = static_cast<std::uint32_t>(m1) & 0xffffU;
        for (const Move m : moves) {
          if ((static_cast<std::uint32_t>(m) & 0xffffU) == low) {
#if defined(KOMORI_VERIFY_ESCAPE)
            n.DoMove(m);
            const bool mated = MoveList<LEGAL_ALL>(n.Pos()).size() == 0;
            n.UndoMove();
            if (!mated) {
              sync_cout << "info string error: mate_1ply " << n.Pos().sfen() << " " << USI::move(m) << sync_endl;
              std::abort();
            }
#endif
            pure_ = true;
            return Tri::kYes;
          }
        }
      }
    }
    if (shortcut_ && (bound >= 3 || !f1_)) {
      const Tri t = shortcut_(n, bound);
      if (t != Tri::kUnknown) {
        pure_ = false;  // 近道の詰みは F2 の証明（無駄合を除いているかもしれない）
        return t;
      }
    }
    Tri result = Tri::kNo;
    bool pure = false;
    const Tri other = Visit2(n, moves, Order(n, moves, true, bound), bound, [&](std::size_t i) {
      if (bound == 1 && KingEscapesAfter(n.Pos(), moves[i])) {
#if defined(KOMORI_VERIFY_ESCAPE)
        if (Child(n, moves[i], 0) == Tri::kYes) {
          sync_cout << "info string error: KingEscapesAfter " << n.Pos().sfen() << " " << USI::move(moves[i]) << sync_endl;
          std::abort();
        }
#endif
        return false;  // 王手のあと玉が逃げられる: 0 手では詰まない
      }
      result = Or3(result, Child(n, moves[i], bound - 1));
      if (result == Tri::kYes) {
        pure = pure_;
        return true;
      }
      return false;
    });
    if (other != Tri::kUnknown) {
      pure_ = resolved_pure_;
      return other;
    }
    if (visit_aborted_) {
      return Tri::kUnknown;
    }
    pure_ = pure;
    return result;
  }

  /// 盤上の駒を動かす合法の応手があるか（打つ手でない応手があれば F2 は当たらない）
  static bool HasLegalBoardMove(const Position& pos) {
    for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
      if (!is_drop(m.move)) {
        return true;
      }
    }
    return false;
  }

  Tri Defense(Node& n, int bound) {
    // 0 手: 盤上の駒を動かす応手があれば詰みではない（Rust `oracle_defense` と同じ近道。応手の一覧と F2 の判定を省く）
    if (bound <= 0 && !shared_->HasMoves(n.GetKey())) {
      if (HasLegalBoardMove(n.Pos())) {
        return Tri::kNo;
      }
      // 0 手で詰むのは、応手（F2 では無駄合でない打つ手）が 1 つも無いときだけ。応手の一覧（F2 ですべての打つ手を判定
      // する）を作らず、無駄合でない打つ手が 1 つ見つかればそこで止める。答えも純粋かどうかも一覧を作るときと同じ
      if (g_rule_f2.load(std::memory_order_relaxed)) {
        Position& pos = const_cast<Position&>(n.Pos());
        const MoveList<LEGAL_ALL> legal(pos);
        if (legal.size() == 0) {
          pure_ = true;
          return pos.in_check() ? Tri::kYes : Tri::kNo;
        }
        const Square s = rule_f::F2Applies(pos);
        if (s == SQ_NB) {
          return Tri::kNo;  // 線上への打つ手でない応手がある（F2 は当たらない）
        }
        for (const auto& m : legal) {
          if (!rule_f::IsFutileDrop(pos, s, m.move, 0)) {
#if defined(KOMORI_VERIFY_ESCAPE)
            if (Moves(n)->empty()) {
              sync_cout << "info string error: futile leaf no " << pos.sfen() << sync_endl;
              std::abort();
            }
#endif
            return Tri::kNo;
          }
        }
#if defined(KOMORI_VERIFY_ESCAPE)
        if (!Moves(n)->empty()) {
          sync_cout << "info string error: futile leaf " << pos.sfen() << sync_endl;
          std::abort();
        }
#endif
        pure_ = false;  // 応手はすべて無駄合（合法手はある）
        return pos.in_check() ? Tri::kYes : Tri::kNo;
      }
    }
    const auto replies_ptr = Moves(n);
    const auto& replies = *replies_ptr;
    if (replies.empty()) {
      // 応手が無い（RuleF2 では、無駄合だけの局面も応手が無い）。王手されていなければ詰みではない。
      // 合法手がまったく無い詰みだけが純粋（F2 で無駄合を除いた詰みは純粋でない）
      pure_ = MoveList<LEGAL_ALL>(n.Pos()).size() == 0;
      return n.Pos().in_check() ? Tri::kYes : Tri::kNo;
    }
    if (bound <= 0) {
      return Tri::kNo;
    }
    if (!f1_ && shortcut_) {
      const Tri t = shortcut_(n, bound);
      if (t != Tri::kUnknown) {
        pure_ = false;
        return t;
      }
    }
    const CheckLine line = f1_ ? CreditLine(n, replies) : CheckLine{};
    if (line.checker == SQ_NB) {
      for (const Move m : replies) {
        if (Known(n.KeyAfter(m), bound - 1) == Tri::kNo) {
          return Tri::kNo;
        }
      }
      Tri result = Tri::kYes;
      bool pure = true;
      const Tri other = Visit2(n, replies, Order(n, replies, false, bound), bound, [&](std::size_t i) {
        result = And3(result, Child(n, replies[i], bound - 1));
        pure = pure && pure_;
        return result == Tri::kNo;
      });
      if (other != Tri::kUnknown) {
        pure_ = resolved_pure_;
        return other;
      }
      if (visit_aborted_) {
        return Tri::kUnknown;
      }
      // F2 が応手を除いていたら純粋でない
      pure_ = result == Tri::kYes && pure && MoveList<LEGAL_ALL>(n.Pos()).size() == replies.size();
      return result;
    }
    return CreditLineNode(n, replies, line, bound);
  }

  /// Rust `oracle_credit_line`
  Tri CreditLineNode(Node& n, const MoveVec& replies, const CheckLine& line,
                     int bound) {
    // 打つ手でない応手の子（攻方）は 0 手では詰まないので、1 手以内では詰まない
    if (bound < 2) {
      return Tri::kNo;
    }
    Tri result = Tri::kYes;
    bool pure = true;  // 無駄合（F1）を 1 つも使わず、子がどれも純粋に詰む
    // 打つ手でない応手（USI の順では打つ手より先）。どれかが表で詰まないと分かれば、それで決まる
    for (const Move m : replies) {
      if (!line.Interposes(m) && Known(n.KeyAfter(m), bound - 1) == Tri::kNo) {
        return Tri::kNo;
      }
    }
    const Tri other = Visit2(n, replies, Order(n, replies, false, bound), bound, [&](std::size_t i) {
      const Move m = replies[i];
      if (line.Interposes(m)) {
        return false;
      }
      result = And3(result, Child(n, m, bound - 1));
      pure = pure && pure_;
      return result == Tri::kNo;
    });
    if (other != Tri::kUnknown) {
      pure_ = resolved_pure_;
      return other;
    }
    if (visit_aborted_) {
      return Tri::kUnknown;
    }
    if (result == Tri::kNo) {
      return Tri::kNo;
    }
    const int q = bound & ~1;
    bool have_witness = false;
    Tri witness = Tri::kUnknown;
    for (const Move m : replies) {
      if (!line.Interposes(m)) {
        continue;
      }
      const Tri credit = (have_witness && witness == Tri::kNo) ? Tri::kNo : Capture(n, line, m, q);
      if (credit != Tri::kNo) {
        if (!have_witness) {
          witness = Witness(n, replies, line, q);
          have_witness = true;
        }
        if (And3(credit, witness) == Tri::kYes) {
          pure = false;
          continue;  // 無駄合（F1）
        }
      }
      const Tri child = Child(n, m, bound - 1);
      pure = pure && child == Tri::kYes && pure_;
      const Tri saved = credit == Tri::kNo ? Tri::kNo : And3(credit, have_witness ? witness : Tri::kUnknown);
      result = And3(result, Or3(child, saved));
      if (result == Tri::kNo) {
        return Tri::kNo;
      }
    }
    pure_ = result == Tri::kYes && pure;
    return result;
  }

  /// Rust `oracle_witness`: 打つ手でない応手の子のどれかが q - 2 手以内に詰まない（dist_other = q）
  Tri Witness(Node& n, const MoveVec& replies, const CheckLine& line, int q) {
    Tri result = Tri::kNo;
    for (const Move m : replies) {
      if (line.Interposes(m)) {
        continue;
      }
      result = Or3(result, Not3(Child(n, m, q - 2)));
      if (result == Tri::kYes) {
        break;
      }
    }
    return result;
  }


  std::uint64_t budget_;
  Shortcut shortcut_;
  Stop stop_;
  Hint hint_;
  bool f1_;
  Nomate nomate_;
  /// 表（1 スレッドなら自分のもの、threads=N ならスレッドの間で分け合うもの）
  std::unique_ptr<OracleShared> own_;
  OracleShared* shared_;
  /// 最後に返した kYes が純粋な詰みか（無駄合を 1 つも除かずに示した詰み）
  bool pure_{false};
  /// Visit2 がほかのスレッドの答えを返したとき、それが純粋な詰みか
  bool resolved_pure_{false};
  /// Visit2 が祖先へ戻るために子を調べ残して抜けた（呼び手は kUnknown を返す）
  bool visit_aborted_{false};
  /// threads=N: 調べている道（局面、手数）。祖先の答えを確かめる（AncestorResolved）
  std::vector<std::pair<Key, int>> path_;
  /// threads=N: 祖先を確かめる間隔（Mate の呼び出し 256 回に 1 回）
  static constexpr std::uint32_t kAncestorCheckMask = 255;
  std::uint32_t tick_{0};
  /// threads=N: ほかのスレッドが答えを出した祖先の path_ の位置（-1 なら無し）、その答え
  int unwind_level_{-1};
  Tri unwind_answer_{Tri::kUnknown};
  bool unwind_pure_{false};
  std::uint64_t nodes_{0};
  bool exhausted_{false};
  bool depth_cutoff_{false};
};

/// MainLine の答え
struct Result {
  /// kYes: upper 手以内に詰み（len と pv がある）。kNo: upper 手以内に詰まない。kUnknown: 予算切れ
  Tri status{Tri::kUnknown};
  int len{-1};
  /// len が最短と確かめられたか（小さい手数がすべて kNo）
  bool minimal{false};
  std::vector<Move> pv;
  /// pv が主線（Rust `designated_main_line` と同じ選び方）か。false なら、予算切れで USI の順の貪欲な手順
  bool canonical{false};
};

/// 規約 F の詰み手数と主線（Rust `construct.rs` の組み立てと `exact.rs` の `designated_main_line`）
class MainLine {
 public:
  MainLine(Oracle& oracle, std::size_t node_cap) : oracle_{oracle}, node_cap_{node_cap} {}

  /// n（根）が upper 手以内に詰むなら、その手数と主線。len_known なら upper が最短の手数と分かっている（確かめるだけ）
  Result Solve(Node& n, int upper, bool len_known = false) {
    Result out;
    const int parity = n.IsOrNode() ? 1 : 0;
    if (upper < parity) {
      out.status = Tri::kNo;
      return out;
    }
    if ((upper - parity) % 2 != 0) {
      --upper;
    }
    const Tri top = oracle_.Mate(n, upper);
    if (top != Tri::kYes) {
      out.status = top;
      return out;
    }
    int len = upper;
    bool minimal = true;
    for (int b = parity; b < upper && !len_known; b += 2) {
      const Tri r = oracle_.Mate(n, b);
      if (r == Tri::kYes) {
        len = b;
        break;
      }
      if (r == Tri::kUnknown) {
        minimal = false;
        break;
      }
    }
    out.status = Tri::kYes;
    out.len = len;
    out.minimal = minimal;
    if (!minimal) {
      return out;  // 手数が決まらない: 手順は作らない（呼び手が KomoringHeights の手順に戻す）
    }
    abort_ = false;
    const int root = n.IsOrNode() ? BuildAttack(n, len) : BuildDefense(n, len);
    if (!abort_ && root >= 0) {
      out.pv = Walk(root);
      out.canonical = true;
      return out;
    }
    // 組み立てが予算を超えた: USI の順の貪欲な手順（各局面の C(n) / L(m) だけを読む）
    abort_ = false;
    nodes_.clear();
    memo_.clear();
    out.pv = Greedy(n, len);
    if (abort_) {
      out.pv.clear();
    }
    return out;
  }

 private:
  struct Edge {
    std::string usi;
    Move move;
    int child;
  };
  struct BNode {
    bool attack{false};
    bool leaf{false};
    int hand{0};  ///< 葉での攻方の持ち駒の枚数
    /// 攻方: C(n)。玉方: L(m)（無駄合でない最長の応手）
    std::vector<Edge> edges;
  };

  static int HandCount(const Node& n) {
    const Hand h = n.OrHand();
    int c = 0;
    for (const PieceType pt : {ROOK, BISHOP, GOLD, SILVER, KNIGHT, LANCE, PAWN}) {
      c += hand_count(h, pt);
    }
    return c;
  }

  bool Yes(Node& n, int bound) {
    const Tri r = oracle_.Mate(n, bound);
    if (r == Tri::kUnknown) {
      abort_ = true;
    }
    return r == Tri::kYes;
  }

  bool ChildYes(Node& n, Move m, int bound) {
    n.DoMove(m);
    const bool r = Yes(n, bound);
    n.UndoMove();
    return r;
  }

  /// 子の正確な詰み手数（upper 手以内に詰むことは分かっている）。小さい手数から（Rust `distance`）
  int ChildDistance(Node& n, Move m, int upper) {
    n.DoMove(m);
    int d = upper;
    for (int b = n.IsOrNode() ? 1 : 0; b < upper && !abort_; b += 2) {
      if (Yes(n, b)) {
        d = b;
        break;
      }
    }
    n.UndoMove();
    return d;
  }

  /// 攻方の局面の正しい手 C(n)（d - 1 手以内に詰む子への王手）を USI の順で
  std::vector<std::pair<std::string, Move>> Correct(Node& n, int d) {
    std::vector<std::pair<std::string, Move>> out;
    for (const auto& [usi, m] : SortedMoves(n)) {
      n.DoMove(m);
      const bool nomate = oracle_.KnownNomate(n);
      n.UndoMove();
      if (nomate) {
        continue;  // 手数によらず詰まない王手: 正しい手ではない
      }
      if (ChildYes(n, m, d - 1)) {
        out.emplace_back(usi, m);
      }
      if (abort_) {
        break;
      }
    }
    return out;
  }

  /// 玉方の局面（詰み手数 delta）の L(m): 無駄合でない応手のうち最長（子が delta - 3 手以内に詰まない）のもの
  std::vector<std::pair<std::string, Move>> Longest(Node& n, int delta) {
    std::vector<std::pair<std::string, Move>> out;
    const auto replies = SortedMoves(n);
    const CheckLine line = oracle_.F1() ? CreditLine(n, replies) : CheckLine{};
    std::vector<bool> useless(replies.size(), false);
    if (line.checker != SQ_NB) {
      // dist_other: 打つ手でない応手の最長（Rust `mate_replies`）
      int dist_other = 0;
      bool at_top = false;
      for (const auto& [usi, m] : replies) {
        if (line.Interposes(m)) {
          continue;
        }
        if (!ChildYes(n, m, delta - 1)) {
          abort_ = true;  // 詰む玉方の局面なのに詰まない応手: 食い違い
          return out;
        }
        if (delta - 3 < 1 || !ChildYes(n, m, delta - 3)) {
          at_top = true;
        }
        if (abort_) {
          return out;
        }
      }
      if (at_top) {
        dist_other = delta;
      } else {
        for (const auto& [usi, m] : replies) {
          if (!line.Interposes(m)) {
            dist_other = std::max(dist_other, 1 + ChildDistance(n, m, delta - 1));
          }
        }
      }
      for (std::size_t i = 0; i < replies.size() && !abort_; ++i) {
        if (!line.Interposes(replies[i].second)) {
          continue;
        }
        const Tri credit = oracle_.Capture(n, line, replies[i].second, dist_other);
        if (credit == Tri::kUnknown) {
          abort_ = true;
        }
        useless[i] = credit == Tri::kYes;
      }
    }
    for (std::size_t i = 0; i < replies.size() && !abort_; ++i) {
      if (useless[i]) {
        continue;
      }
      const Move m = replies[i].second;
      if (!ChildYes(n, m, delta - 1)) {
        abort_ = true;  // 無駄合でない応手が詰まない: 食い違い
        break;
      }
      if (delta - 3 < 1 || !ChildYes(n, m, delta - 3)) {
        out.push_back(replies[i]);
      }
    }
    if (!abort_ && out.empty()) {
      abort_ = true;
    }
    return out;
  }

  int NewNode(Node& n, int d, bool attack) {
    const auto k = std::make_pair(n.GetKey(), d);
    if (auto it = memo_.find(k); it != memo_.end()) {
      return it->second;
    }
    if (nodes_.size() >= node_cap_) {
      abort_ = true;
      return -1;
    }
    const int id = static_cast<int>(nodes_.size());
    memo_.emplace(k, id);
    nodes_.emplace_back();
    nodes_[id].attack = attack;
    return -id - 2;  // 新しい節（呼び手が中身を作る）
  }

  int BuildAttack(Node& n, int d) {
    const int got = NewNode(n, d, true);
    if (got >= 0 || got == -1) {
      return got;
    }
    const int id = -got - 2;
    const auto correct = Correct(n, d);
    for (const auto& [usi, m] : correct) {
      if (abort_) {
        return -1;
      }
      n.DoMove(m);
      const int child = BuildDefense(n, d - 1);
      n.UndoMove();
      if (child < 0) {
        abort_ = true;
        return -1;
      }
      nodes_[id].edges.push_back(Edge{usi, m, child});
    }
    if (correct.empty()) {
      abort_ = true;
    }
    return abort_ ? -1 : id;
  }

  int BuildDefense(Node& n, int delta) {
    const int got = NewNode(n, delta, false);
    if (got >= 0 || got == -1) {
      return got;
    }
    const int id = -got - 2;
    if (MovePicker{n}.empty()) {
      nodes_[id].leaf = true;
      nodes_[id].hand = HandCount(n);
      return id;
    }
    const auto longest = Longest(n, delta);
    for (const auto& [usi, m] : longest) {
      if (abort_) {
        return -1;
      }
      n.DoMove(m);
      const int child = BuildAttack(n, delta - 1);
      n.UndoMove();
      if (child < 0) {
        abort_ = true;
        return -1;
      }
      nodes_[id].edges.push_back(Edge{usi, m, child});
    }
    return abort_ ? -1 : id;
  }

  bool Amari(int id) {
    if (auto it = amari_.find(id); it != amari_.end()) {
      return it->second;
    }
    const auto nd = nodes_[id];
    bool v = false;
    if (nd.leaf) {
      v = nd.hand > 0;
    } else if (nd.attack) {
      v = std::any_of(nd.edges.begin(), nd.edges.end(), [&](const Edge& e) { return Amari(e.child); });
    } else {
      v = std::all_of(nd.edges.begin(), nd.edges.end(), [&](const Edge& e) { return Amari(e.child); });
    }
    amari_[id] = v;
    return v;
  }

  /// P(m): L(m) のうち子が Amari でないもの（どれも Amari なら L(m) 全部）
  std::vector<Edge> Candidates(int id) {
    const auto edges = nodes_[id].edges;
    std::vector<Edge> clean;
    for (const auto& e : edges) {
      if (!Amari(e.child)) {
        clean.push_back(e);
      }
    }
    return clean.empty() ? edges : clean;
  }

  std::vector<Edge> Region(int id) {
    return nodes_[id].attack ? nodes_[id].edges : Candidates(id);
  }

  bool Clean(int id) {
    if (auto it = clean_.find(id); it != clean_.end()) {
      return it->second;
    }
    const auto nd = nodes_[id];
    bool v = false;
    if (nd.leaf) {
      v = nd.hand == 0;
    } else if (nd.attack) {
      v = std::any_of(nd.edges.begin(), nd.edges.end(), [&](const Edge& e) { return Clean(e.child); });
    } else {
      const auto p = Candidates(id);
      v = std::all_of(p.begin(), p.end(), [&](const Edge& e) { return Clean(e.child); });
    }
    clean_[id] = v;
    return v;
  }

  /// 主線: 各節で、Clean が節と同じ子のうち主線の鍵が最小の手（Rust `designated_main_line` の 2）
  std::vector<Move> Walk(int root) {
    std::vector<Move> pv;
    int cur = root;
    std::vector<bool> walked(nodes_.size(), false);
    while (!walked[cur]) {
      walked[cur] = true;
      if (nodes_[cur].leaf) {
        break;
      }
      const bool want = Clean(cur);
      const auto edges = Region(cur);
      const Edge* best = nullptr;
      for (const auto& e : edges) {
        if (Clean(e.child) != want) {
          continue;
        }
        if (best == nullptr || MainLineKey(e.usi) < MainLineKey(best->usi)) {
          best = &e;
        }
      }
      if (best == nullptr) {
        break;
      }
      pv.push_back(best->move);
      cur = best->child;
    }
    return pv;
  }

 private:
  /// 予算を超えたときの手順: 攻方は主線の鍵が最小の正しい手、玉方は L(m) の USI が最小の応手
  std::vector<Move> Greedy(Node& n, int len) {
    std::vector<Move> pv;
    int left = len;
    while (!abort_) {
      if (!n.IsOrNode() && MovePicker{n}.empty()) {
        break;
      }
      if (left <= 0) {
        abort_ = true;
        break;
      }
      std::vector<std::pair<std::string, Move>> cand = n.IsOrNode() ? Correct(n, left) : Longest(n, left);
      if (abort_ || cand.empty()) {
        abort_ = true;
        break;
      }
      auto best = cand.front();
      if (n.IsOrNode()) {
        for (const auto& c : cand) {
          if (MainLineKey(c.first) < MainLineKey(best.first)) {
            best = c;
          }
        }
      }
      pv.push_back(best.second);
      n.DoMove(best.second);
      --left;
    }
    for (std::size_t i = 0; i < pv.size(); ++i) {
      n.UndoMove();
    }
    return pv;
  }

  Oracle& oracle_;
  std::size_t node_cap_;
  bool abort_{false};
  std::vector<BNode> nodes_;
  std::map<std::pair<Key, int>, int> memo_;
  std::unordered_map<int, bool> amari_;
  std::unordered_map<int, bool> clean_;
};
}  // namespace rule_f1
}  // namespace komori

#endif  // KOMORI_RULE_F1_HPP_

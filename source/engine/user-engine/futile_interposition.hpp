/**
 * @file futile_interposition.hpp
 */
#ifndef KOMORI_FUTILE_INTERPOSITION_HPP_
#define KOMORI_FUTILE_INTERPOSITION_HPP_

#include <atomic>
#include <cstddef>
#include <unordered_map>

#include "../../position.h"

namespace komori {
/**
 * @brief 無駄合を応手から除くかどうか（`FutileInterposition=AllDrops`）。
 *
 * `MovePicker` から参照する。探索中には書き換えないこと。
 */
inline std::atomic<bool> g_exclude_futile_drops{false};

/**
 * @brief 「無駄合だけで詰んでいるか」の判定を局面ごとに覚えるかどうか（`FutileInterposition=Classical` で使う）。
 *
 * 判定は局面（盤面と両者の持ち駒）だけで決まるので、`Position::key()` で覚えてよい。覚えはスレッドごとで、探索ごとに
 * `ClearFutileMemo()` で空にする。エントリ数が `g_futile_memo_cap` に達したら空にして続ける（答えは変わらない）。
 */
inline std::atomic<bool> g_futile_memo{false};
/// 覚えのエントリ数の上限
inline std::atomic<std::size_t> g_futile_memo_cap{std::size_t{1} << 20};

/**
 * @brief 無駄合の判定。
 *
 * 玉方の局面 D（王手されている）について、次のように定める。
 *
 * - 王手している駒がただ1つの飛び駒 S で、S と玉の間に空き升があるとき、D は「合駒可能」とする。
 * - D が合駒可能で、D の合法手がすべて S と玉の間への打つ手（合駒）のとき、D は判定の対象とする。
 *   玉が逃げる手、王手している駒を取る手、移動合が1つでもあれば対象としない。
 * - 合駒 r（升 Q への打つ手）が無駄合であるとは、S が Q の駒を取る手（不成、成の順に試す。指し手生成器
 *   `MoveList<LEGAL_ALL>` が生成する合法手で、王手になるものに限る。成れる升か、行き所のない駒の成りの強制かは
 *   生成器が決める）があり、取ったあとの局面 E が「無駄合だけで詰んでいる」ことである。
 * - 玉方の局面 E が「無駄合だけで詰んでいる」とは、E に合法手がないか、E が判定の対象で E の合法手がすべて無駄合で
 *   あることである。
 *
 * 取るたびに王手の線は短くなるので、再帰は高々7段で終わる。判定は局面だけで決まり、探索の深さや詰み手数の上限には
 * 依存しない。合駒の駒の種類には依存する（取った駒は攻方の持ち駒になり、その後の王手の成否や玉方の次の合駒が変わる）。
 * そのため、判定は合駒の手ごとに行う。
 *
 * これは、合駒をすぐに王手の駒で取って詰むもの（例外無駄合 X 型）と、それが連続するものを無駄合とする判定である。
 * 玉方にほかの応手がある局面の合駒は、無駄合とは判定しない。
 */
namespace futile {
/**
 * @brief 合駒可能な王手なら、王手している駒の升を返す。
 * @param pos 玉方の局面（王手されている）
 * @return 王手している駒がただ1つの飛び駒で、玉との間に空き升があるならその升。そうでなければ `SQ_NB`。
 */
inline Square InterposableChecker(const Position& pos) {
  const Bitboard checkers = pos.checkers();
  if (checkers.pop_count() != 1) {
    return SQ_NB;
  }
  const Square checker_sq = checkers.pop_c();
  const Square king_sq = pos.king_square(pos.side_to_move());
  if (king_sq == SQ_NB || !between_bb(checker_sq, king_sq)) {
    return SQ_NB;
  }
  return checker_sq;
}

inline bool IsFutileMated(Position& pos, int depth);
inline bool IsFutileMatedImpl(Position& pos, int depth);

/// `IsFutileMated()` の覚え（スレッドごと）
inline std::unordered_map<Key, bool>& FutileMemo() {
  static thread_local std::unordered_map<Key, bool> memo;
  return memo;
}

/// `IsFutileMated()` の覚えを空にする
inline void ClearFutileMemo() {
  FutileMemo().clear();
}

/**
 * @brief 合駒 `drop` が無駄合かどうかを判定する。
 * @param pos        玉方の局面（王手されている）
 * @param checker_sq 王手している駒の升
 * @param drop       王手の線上への打つ手
 * @param depth      再帰の深さ
 * @return `drop` が無駄合なら true
 */
inline bool IsFutileDrop(Position& pos, Square checker_sq, Move drop, int depth) {
  if (depth > 8) {
    // 王手の線は高々7升なので、ここには来ない
    return false;
  }

  const Square to = to_sq(drop);
  StateInfo si_drop;
  pos.do_move(drop, si_drop);
  bool futile = false;
  // 取る手は生成器の合法手から選ぶ。手を組み立てると、成れない升での成や、行き所のない駒の不成を
  // pseudo_legal_s / legal が通してしまう（どちらも生成器の手を前提にしている）
  const MoveList<LEGAL_ALL> replies(pos);
  for (const bool promote : {false, true}) {
    for (const auto& m : replies) {
      const Move capture = m.move;
      if (is_drop(capture) || from_sq(capture) != checker_sq || to_sq(capture) != to ||
          is_promote(capture) != promote || !pos.gives_check(capture)) {
        continue;
      }

      StateInfo si_capture;
      pos.do_move(capture, si_capture);
      const bool mated = IsFutileMated(pos, depth + 1);
      pos.undo_move(capture);
      if (mated) {
        futile = true;
        break;
      }
    }
    if (futile) {
      break;
    }
  }
  pos.undo_move(drop);
  return futile;
}

/**
 * @brief 玉方の局面 `pos` が無駄合だけで詰んでいるかどうかを判定する。
 * @param pos   玉方の局面（王手されている）
 * @param depth 再帰の深さ
 * @return 合法手がないか、合法手がすべて無駄合なら true
 *
 * `g_futile_memo` が true なら、局面ごとの覚えを使う。
 */
inline bool IsFutileMated(Position& pos, int depth) {
  if (!g_futile_memo.load(std::memory_order_relaxed)) {
    return IsFutileMatedImpl(pos, depth);
  }
  auto& memo = FutileMemo();
  const Key key = pos.key();
  if (const auto it = memo.find(key); it != memo.end()) {
    return it->second;
  }
  const bool mated = IsFutileMatedImpl(pos, depth);
  if (memo.size() >= g_futile_memo_cap.load(std::memory_order_relaxed)) {
    memo.clear();
  }
  memo.emplace(key, mated);
  return mated;
}

/// `IsFutileMated()` の本体
inline bool IsFutileMatedImpl(Position& pos, int depth) {
  const MoveList<LEGAL_ALL> moves(pos);
  if (moves.size() == 0) {
    return pos.in_check();
  }

  const Square checker_sq = InterposableChecker(pos);
  if (checker_sq == SQ_NB) {
    return false;
  }
  const Bitboard line = between_bb(checker_sq, pos.king_square(pos.side_to_move()));
  for (const auto& m : moves) {
    if (!is_drop(m.move) || !line.test(to_sq(m.move))) {
      return false;
    }
  }

  for (const auto& m : moves) {
    if (!IsFutileDrop(pos, checker_sq, m.move, depth)) {
      return false;
    }
  }
  return true;
}
}  // namespace futile
}  // namespace komori

#endif  // KOMORI_FUTILE_INTERPOSITION_HPP_

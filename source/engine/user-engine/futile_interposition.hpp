/**
 * @file futile_interposition.hpp
 */
#ifndef KOMORI_FUTILE_INTERPOSITION_HPP_
#define KOMORI_FUTILE_INTERPOSITION_HPP_

#include <array>
#include <atomic>
#include <cstdint>

#include "../../position.h"

namespace komori {
/**
 * @brief 無駄合を応手から除くかどうか（`FutileInterposition=AllDrops`）。
 *
 * `MovePicker` から参照する。探索中には書き換えないこと。
 */
inline std::atomic<bool> g_exclude_futile_drops{false};

/**
 * @brief 無駄合の判定。
 *
 * 玉方の局面 D（王手されている）について、次のように定める。
 *
 * - 王手している駒がただ1つの飛び駒 S で、S と玉の間に空き升があるとき、D は「合駒可能」とする。
 * - D が合駒可能で、D の合法手がすべて S と玉の間への打つ手（合駒）のとき、D は判定の対象とする。
 *   玉が逃げる手、王手している駒を取る手、移動合が1つでもあれば対象としない。
 * - 合駒 r（升 Q への打つ手）が無駄合であるとは、S が Q の駒を取る手（不成、成の順に試す。合法かつ王手になる
 *   ものに限る）があり、取ったあとの局面 E が「無駄合だけで詰んでいる」ことである。
 * - 玉方の局面 E が「無駄合だけで詰んでいる」とは、E に合法手がないか、E が判定の対象で E の合法手がすべて無駄合で
 *   あることである。
 *
 * 取るたびに王手の線は短くなるので、再帰は高々7段で終わる。判定は盤面だけで決まり、探索の深さや詰み手数の上限には
 * 依存しない。また、合駒の駒の種類や玉方の持ち駒にも依存しない（取ったあとの盤面は合駒の駒の種類によらないため）。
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
  for (const bool promote : {false, true}) {
    const Piece pc = pos.piece_on(checker_sq);
    if (promote && !(type_of(pc) < GOLD && type_of(pc) != KING)) {
      continue;
    }
    const Move capture = promote ? make_move_promote(checker_sq, to, pc) : make_move(checker_sq, to, pc);
    if (!pos.pseudo_legal_s<true>(capture) || !pos.legal(capture) || !pos.gives_check(capture)) {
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
  pos.undo_move(drop);
  return futile;
}

/**
 * @brief 合駒の升ごとに `IsFutileDrop()` の結果を覚えておくクラス。
 *
 * 同じ局面の合駒が無駄合かどうかは合駒の升だけで決まり、駒の種類にはよらない。そのため、同じ局面の合駒については
 * 升ごとに1回だけ判定すればよい。1つの局面の中だけで使うこと。
 */
class FutileDropCache {
 public:
  /**
   * @brief 合駒 `drop` が無駄合かどうかを判定する。同じ升への合駒の判定結果があればそれを返す。
   * @param pos        玉方の局面（王手されている）
   * @param checker_sq 王手している駒の升
   * @param drop       王手の線上への打つ手
   * @param depth      再帰の深さ
   * @return `drop` が無駄合なら true
   */
  bool IsFutileDrop(Position& pos, Square checker_sq, Move drop, int depth) {
    auto& result = results_[to_sq(drop)];
    if (result == kUnknown) {
      result = futile::IsFutileDrop(pos, checker_sq, drop, depth) ? kFutile : kNotFutile;
    }
    return result == kFutile;
  }

 private:
  static constexpr std::uint8_t kUnknown = 0;    ///< 未判定
  static constexpr std::uint8_t kFutile = 1;     ///< 無駄合
  static constexpr std::uint8_t kNotFutile = 2;  ///< 無駄合ではない

  std::array<std::uint8_t, SQ_NB> results_{};  ///< 升ごとの判定結果
};

/**
 * @brief 玉方の局面 `pos` が無駄合だけで詰んでいるかどうかを判定する。
 * @param pos   玉方の局面（王手されている）
 * @param depth 再帰の深さ
 * @return 合法手がないか、合法手がすべて無駄合なら true
 */
inline bool IsFutileMated(Position& pos, int depth) {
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

  FutileDropCache cache;
  for (const auto& m : moves) {
    if (!cache.IsFutileDrop(pos, checker_sq, m.move, depth)) {
      return false;
    }
  }
  return true;
}
}  // namespace futile
}  // namespace komori

#endif  // KOMORI_FUTILE_INTERPOSITION_HPP_

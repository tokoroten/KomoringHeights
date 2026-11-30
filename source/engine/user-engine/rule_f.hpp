/**
 * @file rule_f.hpp
 *
 * TSUME fork: rule F of TSUME's rules contract (`docs/rules.md`, "無駄合 (useless interposition, rule F)").
 *
 * F2 (classical futility) is defined on positions alone, without a ply bound. At a defence position D (defender to
 * move, in check):
 *
 * - D is interposable iff exactly one checker S attacks the king along a sliding line with at least one empty square
 *   strictly between them.
 * - F2 applies to D only when D is interposable and every legal reply of D is a drop onto a square strictly between S
 *   and the king (no king move, no capture of the checker, no board-move interposition).
 * - A drop r onto Q is futile iff S can capture the dropped piece on Q (non-promoting form first, then promoting; a
 *   form counts only if it is legal and gives check; the promoting form needs the source or the destination in the
 *   promotion zone, which pseudo_legal_s / legal do not check) and the defence position E after that capture is
 *   futile-mated. The answer depends on the dropped piece (the capture puts it in the attacker's hand and changes the
 *   defender's next drops), so each drop is judged on its own.
 * - E is futile-mated iff E has no legal reply, or F2 applies to E and every legal reply of E is futile.
 *
 * Every step shortens the check line, so the recursion is at most 7 captures deep. With the option on, a futile drop
 * is not a reply: MovePicker leaves it out, so it is neither resistance, nor counted in the mate length, nor in the PV,
 * and a defence position whose every reply is futile is mate at once. Whether a position is mate at some length does
 * not change (rule F changes lengths only).
 */
#ifndef KOMORI_RULE_F_HPP_
#define KOMORI_RULE_F_HPP_

#include <atomic>

#include "../../position.h"

namespace komori {
/// TSUME fork: 規約 F2（古典的な無駄合）で、無駄合を応手から外すか（USI オプション RuleF、既定 off）
inline std::atomic<bool> g_rule_f2{false};

namespace rule_f {
/// 防御局面 pos（王手されている）の王手が、ただ 1 つの飛び駒による、間に空き升のある王手なら、その駒の升
inline Square InterposableChecker(const Position& pos) {
  const Bitboard checkers = pos.checkers();
  if (!checkers || checkers.more_than_one()) {
    return SQ_NB;
  }
  const Square s = checkers.pop_c();
  const Square ksq = pos.king_square(pos.side_to_move());
  if (ksq == SQ_NB || !between_bb(s, ksq)) {
    return SQ_NB;
  }
  return s;
}

/// F2 が pos に当たるか（合える王手で、合法手がすべてその線上への打つ手）。当たれば checker を返す。
inline Square F2Applies(const Position& pos) {
  const Square s = InterposableChecker(pos);
  if (s == SQ_NB) {
    return SQ_NB;
  }
  const Bitboard line = between_bb(s, pos.king_square(pos.side_to_move()));
  for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
    if (!is_drop(m.move) || !line.test(to_sq(m.move))) {
      return SQ_NB;
    }
  }
  return s;
}

bool IsFutileMated(Position& pos, int depth);

/// 防御局面 pos で、checker s が王手しているときの打つ手 r（線上への合駒）が無駄合か
inline bool IsFutileDrop(Position& pos, Square s, Move r, int depth) {
  if (depth > 8) {
    return false;  // 線は 7 升以下なので起きない
  }
  const Square q = to_sq(r);
  StateInfo si_drop;
  pos.do_move(r, si_drop);
  bool futile = false;
  // 取る手: 不成を先に、次に成。合法で王手になるものだけ。
  for (const bool promote : {false, true}) {
    const Piece pc = pos.piece_on(s);
    Move c = promote ? make_move_promote(s, q, pc) : make_move(s, q, pc);
    if (promote && !(type_of(pc) < GOLD && type_of(pc) != KING)) {
      continue;  // 成れない駒（金・玉・成駒）
    }
    // 成れるのは移動元か移動先が敵陣のときだけ。pseudo_legal_s / legal はこれを確かめない（生成器の手が前提のため）
    if (promote && !canPromote(pos.side_to_move(), s, q)) {
      continue;
    }
    if (!pos.pseudo_legal_s<true>(c) || !pos.legal(c) || !pos.gives_check(c)) {
      continue;
    }
    StateInfo si_cap;
    pos.do_move(c, si_cap);
    const bool mated = IsFutileMated(pos, depth + 1);
    pos.undo_move(c);
    if (mated) {
      futile = true;
      break;
    }
  }
  pos.undo_move(r);
  return futile;
}

/// 防御局面 pos（王手されている）が、無駄合だけで詰んでいるか
inline bool IsFutileMated(Position& pos, int depth) {
  MoveList<LEGAL_ALL> moves(pos);
  if (moves.size() == 0) {
    return pos.in_check();
  }
  const Square s = F2Applies(pos);
  if (s == SQ_NB) {
    return false;
  }
  for (const auto& m : moves) {
    if (!IsFutileDrop(pos, s, m.move, depth)) {
      return false;
    }
  }
  return true;
}
}  // namespace rule_f
}  // namespace komori

#endif  // KOMORI_RULE_F_HPP_

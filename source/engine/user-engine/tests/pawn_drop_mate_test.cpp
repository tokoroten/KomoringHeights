#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../../../position.h"
#include "../../../usi.h"
#include "../rule_f.hpp"
#include "test_lib.hpp"

// TSUME fork: 打ち歩詰めを合法とする規則（g_pawn_drop_mate_legal、tsume-batch の ufz=allow）と、
// KomoringHeights の手生成が成・不成の両方を出すこと（MultiPV の一覧の前提）
namespace {
class PawnDropMateTest : public ::testing::Test {
 protected:
  void TearDown() override {
    g_pawn_drop_mate_legal = false;
    komori::g_rule_f2 = false;
  }

  /// 局面の MovePicker の手（USI）。or_node なら攻方の王手、そうでなければ玉方の応手
  static std::vector<std::string> Moves(const std::string& sfen, bool or_node) {
    TestNode n{sfen, or_node};
    std::vector<std::string> out;
    for (const auto& m : n.MovePicker()) {
      out.push_back(USI::move(m.move));
    }
    std::sort(out.begin(), out.end());
    return out;
  }

  static bool Has(const std::vector<std::string>& v, const std::string& m) {
    return std::find(v.begin(), v.end(), m) != v.end();
  }
};

// 1一玉、1二歩打で詰む（3三銀と2四桂の利き）。本来の規則では打ち歩詰めで打てない。
const std::string kUfz = "7pk/9/6S2/7N1/9/9/9/9/9 b BP2rb4g3s3n4l16p 1";
}  // namespace

TEST_F(PawnDropMateTest, ForbiddenByDefault) {
  const auto checks = Moves(kUfz, true);
  EXPECT_FALSE(Has(checks, "P*1b"));
  EXPECT_TRUE(Has(checks, "B*2b"));
}

TEST_F(PawnDropMateTest, AllowedUnderFlag) {
  g_pawn_drop_mate_legal = true;
  const auto checks = Moves(kUfz, true);
  EXPECT_TRUE(Has(checks, "P*1b"));
  // 打ったあと、玉方に合法手が無い（詰み）
  EXPECT_TRUE(Moves("7pk/8P/6S2/7N1/9/9/9/9/9 w 2rb4g3s3n4l16p 1", false).empty());
  // 盤の生成器（LEGAL_ALL）も同じ
  TestNode n{kUfz, true};
  bool found = false;
  for (const auto& m : MoveList<LEGAL_ALL>(n.Pos())) {
    found = found || USI::move(m.move) == "P*1b";
  }
  EXPECT_TRUE(found);
  EXPECT_TRUE(n.Pos().legal_pawn_drop(BLACK, SQ_12));
  g_pawn_drop_mate_legal = false;
  EXPECT_FALSE(n.Pos().legal_pawn_drop(BLACK, SQ_12));
}

TEST_F(PawnDropMateTest, NifuStillIllegal) {
  // 二歩は緩めた規則でも打てない（1筋に歩がある）
  g_pawn_drop_mate_legal = true;
  const auto checks = Moves("7pk/9/6S2/7N1/9/9/9/8P/9 b BP2rb4g3s3n4l15p 1", true);
  EXPECT_FALSE(Has(checks, "P*1b"));
}

TEST_F(PawnDropMateTest, NotMateWhenCapturable) {
  // 打った歩を取れる（2一の金）なら、どちらの規則でも打てる（打ち歩詰めではない）
  const std::string sfen = "7gk/9/6S2/7N1/9/9/9/9/9 b BP2rb3g3s3n4l17p 1";
  EXPECT_TRUE(Has(Moves(sfen, true), "P*1b"));
  g_pawn_drop_mate_legal = true;
  EXPECT_TRUE(Has(Moves(sfen, true), "P*1b"));
}

TEST_F(PawnDropMateTest, Mate1PlyHasNoPawnDrop) {
  // 1 手詰ルーチンは歩を打つ手を返さない（速くするだけのもので、緩めた規則の詰みは探索が見つける）
  g_pawn_drop_mate_legal = true;
  TestNode n{kUfz, true};
  const auto [move, hand] = komori::CheckMate1Ply(*n);
  EXPECT_FALSE(is_drop(move) && move_dropped_piece(move) == PAWN);
}

TEST_F(PawnDropMateTest, AttackerNonPromotions) {
  // 攻方の王手は成・不成の両方（歩・角・飛の不成も）
  const auto pawn = Moves("8k/9/8P/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1", true);
  EXPECT_TRUE(Has(pawn, "1c1b"));
  EXPECT_TRUE(Has(pawn, "1c1b+"));
  const auto bishop = Moves("4B3k/9/9/9/9/9/9/9/9 b 2rb4g4s4n4l18p 1", true);
  EXPECT_TRUE(Has(bishop, "5a3c"));
  EXPECT_TRUE(Has(bishop, "5a3c+"));
  const auto rook = Moves("8k/9/9/9/7R1/9/9/9/9 b r2b4g4s4n4l18p 1", true);
  EXPECT_TRUE(Has(rook, "2e2a"));
  EXPECT_TRUE(Has(rook, "2e2a+"));
}

TEST_F(PawnDropMateTest, DefenderPromotionChoicesOnCapture) {
  // 玉方が王手している駒を取る手も、成れる升では成・不成の両方
  const auto replies = Moves("4k4/9/9/9/9/9/9/4L3r/9 w - 1", false);
  EXPECT_TRUE(Has(replies, "1h5h"));
  EXPECT_TRUE(Has(replies, "1h5h+"));
}

TEST_F(PawnDropMateTest, FutileRecaptureNeedsLegalPromotion) {
  // review-fi.md の 1 つ目の反例（成れない升での成り取り）は、緩めた規則でも無駄合にならない
  g_pawn_drop_mate_legal = true;
  TestNode n{"9/9/9/9/9/9/6BR1/5K3/7kL w r 1", false};
  const Square s = komori::rule_f::InterposableChecker(n.Pos());
  EXPECT_FALSE(komori::rule_f::IsFutileDrop(n.Pos(), s, make_move_drop(ROOK, SQ_28, WHITE), 0));
}

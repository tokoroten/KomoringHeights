#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../rule_f.hpp"
#include "test_lib.hpp"

// TSUME fork: 規約 F2（g_rule_f2）の無駄合の判定
namespace {
class RuleFTest : public ::testing::Test {
 protected:
  void TearDown() override { komori::g_rule_f2 = false; }

  static bool IsFutileDrop(const std::string& sfen, Move drop) {
    TestNode n{sfen, false};
    const Square s = komori::rule_f::InterposableChecker(n.Pos());
    return komori::rule_f::IsFutileDrop(n.Pos(), s, drop, 0);
  }

  static bool IsFutileMated(const std::string& sfen) {
    TestNode n{sfen, false};
    return komori::rule_f::IsFutileMated(n.Pos(), 0);
  }

  /// 規約 F2 で無駄合を除いたあとに残る手
  static std::vector<Move> KeptMoves(const std::string& sfen) {
    komori::g_rule_f2 = true;
    TestNode n{sfen, false};
    komori::g_rule_f2 = false;
    std::vector<Move> moves;
    for (const auto& m : n.MovePicker()) {
      moves.push_back(m.move);
    }
    return moves;
  }

  static bool Has(const std::vector<Move>& moves, Move m) {
    return std::find(moves.begin(), moves.end(), m) != moves.end();
  }
};
}  // namespace

TEST_F(RuleFTest, NoPromotionOutsideZone) {
  // 2五の金合を3五の飛車で取れるが、敵陣の外なので成れない。不成で取ると角の利きが止まり、玉は1六へ逃げられる。
  const std::string sfen = "9/9/5B1G1/8p/6R1k/9/6G2/9/9 w g 1";
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(GOLD, SQ_25, WHITE)));
  EXPECT_FALSE(IsFutileMated(sfen));
  EXPECT_EQ(KeptMoves(sfen).size(), 1);
}

TEST_F(RuleFTest, NoPromotionOutsideZone2) {
  // 2八の飛合を2七の飛車が不成で取ると、玉は1九の香を取って逃げられる。
  const std::string sfen = "9/9/9/9/9/9/6BR1/5K3/7kL w r 1";
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(ROOK, SQ_28, WHITE)));
  EXPECT_FALSE(IsFutileMated(sfen));
}

TEST_F(RuleFTest, PromotionInZone) {
  // 敵陣の中では成って取れる。2二の飛合を2三の飛車が成って取ると詰むので、無駄合。
  const std::string sfen = "7kS/5G3/7RS/5B3/9/9/9/9/9 w r 1";
  EXPECT_TRUE(IsFutileDrop(sfen, make_move_drop(ROOK, SQ_22, WHITE)));
  EXPECT_TRUE(IsFutileMated(sfen));
  EXPECT_EQ(KeptMoves(sfen).size(), 0);
}

TEST_F(RuleFTest, DependsOnInterposedPiece) {
  // 1七の歩合は無駄合、1七の桂合は無駄合でない（取られたあと1八へ歩合ができる）。
  const std::string sfen = "9/9/9/9/9/8R/9/9/6K1k w np 1";
  EXPECT_TRUE(IsFutileDrop(sfen, make_move_drop(PAWN, SQ_17, WHITE)));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(KNIGHT, SQ_17, WHITE)));
  const auto kept = KeptMoves(sfen);
  EXPECT_EQ(kept.size(), 2);
  EXPECT_FALSE(Has(kept, make_move_drop(PAWN, SQ_17, WHITE)));
  EXPECT_TRUE(Has(kept, make_move_drop(KNIGHT, SQ_17, WHITE)));
  EXPECT_TRUE(Has(kept, make_move_drop(PAWN, SQ_18, WHITE)));
}

TEST_F(RuleFTest, DependsOnInterposedPiece2) {
  // 1七の金合は無駄合、1七の桂合は無駄合でない。
  const std::string sfen = "9/9/9/9/9/8R/9/9/6G1k w gn 1";
  EXPECT_TRUE(IsFutileDrop(sfen, make_move_drop(GOLD, SQ_17, WHITE)));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(KNIGHT, SQ_17, WHITE)));
  EXPECT_EQ(KeptMoves(sfen).size(), 2);
}

TEST_F(RuleFTest, OffKeepsAllDrops) {
  const std::string sfen = "9/9/9/9/9/8R/9/9/6K1k w np 1";
  TestNode n{sfen, false};
  EXPECT_EQ(n.MovePicker().size(), 3);
}

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "../futile_classical.hpp"
#include "test_lib.hpp"

// FutileInterposition=Classical（F1 + F2）の oracle と詰み手順（futile_classical.hpp）。期待値は手で確かめたもの
// （別実装の詰将棋ソルバの答えとも一致する）
namespace {
using komori::futile_classical::Tri;

class FutileClassicalTest : public ::testing::Test {
 protected:
  void SetUp() override { komori::g_exclude_futile_drops = true; }
  void TearDown() override { komori::g_exclude_futile_drops = false; }

  /// 局面の規約 F の詰み手数と主線（近道なし、予算なし）
  static komori::futile_classical::Result Solve(const std::string& sfen, bool or_node, int upper) {
    TestNode n{sfen, or_node};
    komori::futile_classical::Oracle oracle{0};
    komori::futile_classical::MainLine builder{oracle, 100000};
    return builder.Solve(*n, upper);
  }

  static std::vector<std::string> Usi(const std::vector<Move>& pv) {
    std::vector<std::string> out;
    for (const auto m : pv) {
      out.push_back(USI::move(m));
    }
    return out;
  }

  static Move Find(Position& pos, const std::string& usi) {
    for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
      if (USI::move(m.move) == usi) {
        return m.move;
      }
    }
    return MOVE_NONE;
  }
};

// EXAMPLE_3: F2 だけでは 5 手、F1 の無駄合を除くと 3 手
TEST_F(FutileClassicalTest, Example3IsMateInThree) {
  const auto r = Solve("6G1k/9/9/6N2/6+B2/9/9/9/9 b 2rb3g4s3n4l18p 1", true, 7);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 3);
  EXPECT_TRUE(r.minimal);
  EXPECT_TRUE(r.canonical);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"3e4d", "1a1b", "4d2b"}));
}

// EXAMPLE_3_DEFENDER: 玉方の手番の根から 2 手
TEST_F(FutileClassicalTest, Example3FromTheDefenderRoot) {
  const auto r = Solve("6G1k/9/9/5+BN2/9/9/9/9/9 w 2rb3g4s3n4l18p 1", false, 6);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 2);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"1a1b", "4d2b"}));
}

// EXAMPLE_1: 6e3e のあとの 3d への合はどれも無駄合で 5 手。正しい初手は 6e3e と 7b4b
TEST_F(FutileClassicalTest, Example1IsMateInFive) {
  const auto r = Solve("4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true, 9);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"6e3e", "3a2a", "3e2e", "2a1a", "2e2b+"}));
}

// EXAMPLE_2: 入れ子の無駄合（3h〜3d のどの合も無駄合）。6i3i が 5 手、5a4a は 7 手
TEST_F(FutileClassicalTest, NestedUselessDrops) {
  const std::string sfen = "4+B1k2/2+R6/9/9/9/9/9/9/3R5 b b4g4s4n4l18p 1";
  const auto r = Solve(sfen, true, 9);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"6i3i", "3a2a", "3i2i", "2a1a", "2i2b+"}));

  TestNode n{sfen, true};
  komori::futile_classical::Oracle oracle{0};
  n->DoMove(Find(n.Pos(), "5a4a"));
  EXPECT_EQ(oracle.Mate(*n, 4), Tri::kNo);  // 5a4a は 5 手では詰まない
  EXPECT_EQ(oracle.Mate(*n, 6), Tri::kYes);
  n->UndoMove();
}

// SHORTENED_7_TO_5
TEST_F(FutileClassicalTest, ShortenedSevenToFive) {
  const auto r = Solve("9/5+R3/9/7k1/5+S1B1/9/6G2/9/+B8 b 18p4l4n3s3gr 1", true, 7);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_TRUE(r.minimal);
}

// 有効な合（中合）は残る: 主線は B*2c の合を通る
TEST_F(FutileClassicalTest, EffectiveInterpositionStays) {
  const auto r = Solve("9/2+B1+R4/9/6g2/6k2/9/5S3/9/9 b Grb2g3s4n4l18p 1", true, 7);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"7b3f", "3e2d", "5b2b", "B*2c", "G*1d"}));

  const auto r2 = Solve("9/9/R8/9/1G1kp4/9/3G1R3/9/9 b P2b2g4s4n4l16p 1", true, 7);
  ASSERT_EQ(r2.status, Tri::kYes);
  EXPECT_EQ(r2.len, 5);
  EXPECT_EQ(Usi(r2.pv), (std::vector<std::string>{"9c6c", "B*6d", "P*6f", "6e5d", "4g4c+"}));
}

// 取る手の成・不成: 不成（5e5c）のあとは詰まず、成（5e5c+）のあとは 2 手で詰む。合 G*5c は成の取りで無駄合になる
TEST_F(FutileClassicalTest, PromotionFormOfTheRecapture) {
  const std::string sfen = "4k4/9/9/9/4R4/9/9/9/9 w g 1";
  TestNode n{sfen, false};
  const Move drop = Find(n.Pos(), "G*5c");
  ASSERT_NE(drop, MOVE_NONE);
  komori::futile_classical::CheckLine line;
  line.checker = komori::futile::InterposableChecker(n.Pos());
  ASSERT_NE(line.checker, SQ_NB);
  line.between = between_bb(line.checker, n.Pos().king_square(WHITE));

  n->DoMove(drop);
  const auto forms = komori::futile_classical::CaptureForms(n.Pos(), line.checker, to_sq(drop));
  ASSERT_EQ(forms.size(), 2U);
  EXPECT_EQ(USI::move(forms[0]), "5e5c");
  EXPECT_EQ(USI::move(forms[1]), "5e5c+");
  komori::futile_classical::Oracle oracle{0};
  n->DoMove(forms[0]);
  EXPECT_EQ(oracle.Mate(*n, 2), Tri::kNo);
  n->UndoMove();
  n->DoMove(forms[1]);
  EXPECT_EQ(oracle.Mate(*n, 2), Tri::kYes);
  n->UndoMove();
  n->UndoMove();

  komori::futile_classical::Oracle fresh{0};
  EXPECT_EQ(fresh.Capture(*n, line, drop, 2), Tri::kYes);
}

// 予算 1 では答えが出ない（unknown）。詰む・詰まないとは言わない
TEST_F(FutileClassicalTest, BudgetGivesUnknown) {
  TestNode n{"4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true};
  komori::futile_classical::Oracle oracle{1};
  EXPECT_EQ(oracle.Mate(*n, 5), Tri::kUnknown);
  EXPECT_TRUE(oracle.Exhausted());
}

TEST_F(FutileClassicalTest, UsiKeyMatchesStringOrder) {
  TestNode n{"4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true};
  const auto moves = komori::futile_classical::SortedMoveList(*n);
  const auto strings = komori::futile_classical::SortedMoves(*n);
  ASSERT_EQ(moves.size(), strings.size());
  for (std::size_t i = 0; i < moves.size(); ++i) {
    EXPECT_EQ(USI::move(moves[i]), strings[i].first);
  }
}
// 純粋な詰み（無駄合を除かずに示した詰み）の優越: 同じ盤面と手番で、攻方の持ち駒が多い局面は、表から詰みと答える
TEST_F(FutileClassicalTest, PureMateDominance) {
  komori::futile_classical::Oracle oracle{0};
  TestNode a{"4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1", true};
  ASSERT_EQ(oracle.Mate(*a, 1), Tri::kYes);  // G*5b
  const auto nodes = oracle.Nodes();
  TestNode b{"4k4/9/4P4/9/9/9/9/9/9 b GP2r2b3g4s4n4l16p 1", true};
  EXPECT_EQ(oracle.Mate(*b, 1), Tri::kYes);
  EXPECT_EQ(oracle.Nodes(), nodes);  // 探索せずに答えた
  TestNode c{"4k4/9/4P4/9/9/9/9/9/9 b P2r2b4g4s4n4l16p 1", true};  // 金が無い: 優越しない
  EXPECT_EQ(oracle.Mate(*c, 1), Tri::kNo);
}
}  // namespace

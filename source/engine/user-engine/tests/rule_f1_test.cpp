#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "../rule_f1.hpp"
#include "test_lib.hpp"

// TSUME fork: 規約 F（F1 + F2）の oracle と主線（rule_f1.hpp）。期待値は TSUME の Rust の解き手
// （tools/tsume-solver の tests/credit.rs と、照合の記録の主線）と同じもの
namespace {
using komori::rule_f1::Tri;

class RuleF1Test : public ::testing::Test {
 protected:
  void SetUp() override { komori::g_rule_f2 = true; }
  void TearDown() override { komori::g_rule_f2 = false; }

  /// 局面の規約 F の詰み手数と主線（近道なし、予算なし）
  static komori::rule_f1::Result Solve(const std::string& sfen, bool or_node, int upper) {
    TestNode n{sfen, or_node};
    komori::rule_f1::Oracle oracle{0};
    komori::rule_f1::MainLine builder{oracle, 100000};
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

// Rust credit.rs EXAMPLE_3: F2 だけでは 5 手、F1 の無駄合を除くと 3 手
TEST_F(RuleF1Test, Example3IsMateInThree) {
  const auto r = Solve("6G1k/9/9/6N2/6+B2/9/9/9/9 b 2rb3g4s3n4l18p 1", true, 7);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 3);
  EXPECT_TRUE(r.minimal);
  EXPECT_TRUE(r.canonical);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"3e4d", "1a1b", "4d2b"}));
}

// Rust credit.rs EXAMPLE_3_DEFENDER: 玉方の手番の根から 2 手
TEST_F(RuleF1Test, Example3FromTheDefenderRoot) {
  const auto r = Solve("6G1k/9/9/5+BN2/9/9/9/9/9 w 2rb3g4s3n4l18p 1", false, 6);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 2);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"1a1b", "4d2b"}));
}

// Rust credit.rs EXAMPLE_1: 6e3e のあとの 3d への合はどれも無駄合で 5 手。正しい初手は 6e3e と 7b4b
TEST_F(RuleF1Test, Example1IsMateInFive) {
  const auto r = Solve("4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true, 9);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"6e3e", "3a2a", "3e2e", "2a1a", "2e2b+"}));
}

// Rust credit.rs EXAMPLE_2: 入れ子の無駄合（3h〜3d のどの合も無駄合）。6i3i が 5 手、5a4a は 7 手
TEST_F(RuleF1Test, NestedUselessDrops) {
  const std::string sfen = "4+B1k2/2+R6/9/9/9/9/9/9/3R5 b b4g4s4n4l18p 1";
  const auto r = Solve(sfen, true, 9);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_EQ(Usi(r.pv), (std::vector<std::string>{"6i3i", "3a2a", "3i2i", "2a1a", "2i2b+"}));

  TestNode n{sfen, true};
  komori::rule_f1::Oracle oracle{0};
  n->DoMove(Find(n.Pos(), "5a4a"));
  EXPECT_EQ(oracle.Mate(*n, 4), Tri::kNo);  // 5a4a は 5 手では詰まない
  EXPECT_EQ(oracle.Mate(*n, 6), Tri::kYes);
  n->UndoMove();
}

// Rust credit.rs SHORTENED_7_TO_5
TEST_F(RuleF1Test, ShortenedSevenToFive) {
  const auto r = Solve("9/5+R3/9/7k1/5+S1B1/9/6G2/9/+B8 b 18p4l4n3s3gr 1", true, 7);
  ASSERT_EQ(r.status, Tri::kYes);
  EXPECT_EQ(r.len, 5);
  EXPECT_TRUE(r.minimal);
}

// 有効な合（中合）は残る: 主線は B*2c の合を通る（Rust の主線と同じ）
TEST_F(RuleF1Test, EffectiveInterpositionStays) {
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
// （Rust solver.rs `an_unknown_capture_form_then_a_mating_one_makes_the_drop_useless` と同じ局面）
TEST_F(RuleF1Test, PromotionFormOfTheRecapture) {
  const std::string sfen = "4k4/9/9/9/4R4/9/9/9/9 w g 1";
  TestNode n{sfen, false};
  const Move drop = Find(n.Pos(), "G*5c");
  ASSERT_NE(drop, MOVE_NONE);
  komori::rule_f1::CheckLine line;
  line.checker = komori::rule_f::InterposableChecker(n.Pos());
  ASSERT_NE(line.checker, SQ_NB);
  line.between = between_bb(line.checker, n.Pos().king_square(WHITE));

  n->DoMove(drop);
  const auto forms = komori::rule_f1::CaptureForms(n.Pos(), line.checker, to_sq(drop));
  ASSERT_EQ(forms.size(), 2U);
  EXPECT_EQ(USI::move(forms[0]), "5e5c");
  EXPECT_EQ(USI::move(forms[1]), "5e5c+");
  komori::rule_f1::Oracle oracle{0};
  n->DoMove(forms[0]);
  EXPECT_EQ(oracle.Mate(*n, 2), Tri::kNo);
  n->UndoMove();
  n->DoMove(forms[1]);
  EXPECT_EQ(oracle.Mate(*n, 2), Tri::kYes);
  n->UndoMove();
  n->UndoMove();

  komori::rule_f1::Oracle fresh{0};
  EXPECT_EQ(fresh.Capture(*n, line, drop, 2), Tri::kYes);
}

// 予算 1 では答えが出ない（unknown）。詰む・詰まないとは言わない
TEST_F(RuleF1Test, BudgetGivesUnknown) {
  TestNode n{"4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true};
  komori::rule_f1::Oracle oracle{1};
  EXPECT_EQ(oracle.Mate(*n, 5), Tri::kUnknown);
  EXPECT_TRUE(oracle.Exhausted());
}

TEST_F(RuleF1Test, UsiKeyMatchesStringOrder) {
  TestNode n{"4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1", true};
  const auto moves = komori::rule_f1::SortedMoveList(*n);
  const auto strings = komori::rule_f1::SortedMoves(*n);
  ASSERT_EQ(moves.size(), strings.size());
  for (std::size_t i = 0; i < moves.size(); ++i) {
    EXPECT_EQ(USI::move(moves[i]), strings[i].first);
  }
}
// 有界の問い（targetLen）: 目標の手数で (a) 詰む、(b) 2 手短くは詰まない。短い目標なら no、長い目標なら短い詰みを見つける
TEST_F(RuleF1Test, TargetLength) {
  const std::string sfen = "4+B1k2/2+R6/9/9/3R5/9/9/9/9 b b4g4s4n4l18p 1";  // EXAMPLE_1: 5 手
  const auto solve = [&](int target) {
    TestNode n{sfen, true};
    komori::rule_f1::Oracle oracle{0};
    komori::rule_f1::MainLine builder{oracle, 100000};
    return builder.SolveTarget(*n, target);
  };
  const auto r5 = solve(5);
  EXPECT_EQ(r5.within, Tri::kYes);
  EXPECT_EQ(r5.below, Tri::kNo);
  EXPECT_EQ(r5.len, 5);
  EXPECT_TRUE(r5.minimal);
  EXPECT_TRUE(r5.canonical);
  EXPECT_EQ(Usi(r5.pv), (std::vector<std::string>{"6e3e", "3a2a", "3e2e", "2a1a", "2e2b+"}));

  const auto r3 = solve(3);
  EXPECT_EQ(r3.within, Tri::kNo);
  EXPECT_EQ(r3.status, Tri::kNo);

  const auto r9 = solve(9);  // 目標より短い詰み: 手数を探して 5 手
  EXPECT_EQ(r9.within, Tri::kYes);
  EXPECT_EQ(r9.below, Tri::kYes);
  EXPECT_EQ(r9.len, 5);
  EXPECT_TRUE(r9.minimal);
  EXPECT_EQ(Usi(r9.pv), Usi(r5.pv));

  // 手番と偶奇の合わない目標は、それ以下で最大の偶奇の合う手数と同じ（6 手以内の詰みは 5 手以内の詰み。(b) は 4 手以内）
  const auto r6 = solve(6);
  EXPECT_EQ(r6.within, Tri::kYes);
  EXPECT_EQ(r6.below, Tri::kNo);
  EXPECT_EQ(r6.len, 5);
  EXPECT_TRUE(r6.minimal);
  EXPECT_EQ(Usi(r6.pv), Usi(r5.pv));
  const auto r4 = solve(4);  // 3 手以内: 詰まない
  EXPECT_EQ(r4.within, Tri::kNo);
  EXPECT_EQ(r4.status, Tri::kNo);
  {
    // 玉方の手番で、すでに詰んでいる（0 手）局面を 1 手で聞く: 0 手以内の詰み
    TestNode d{"4k4/4G4/4P4/9/9/9/9/9/9 w 2r2b3g4s4n4l17p 1", false};
    komori::rule_f1::Oracle oracle{0};
    komori::rule_f1::MainLine builder{oracle, 100000};
    const auto r1 = builder.SolveTarget(*d, 1);
    EXPECT_EQ(r1.within, Tri::kYes);
    EXPECT_EQ(r1.len, 0);
    EXPECT_TRUE(r1.minimal);
  }

  TestNode n{sfen, true};
  komori::rule_f1::Oracle tiny{1};
  komori::rule_f1::MainLine builder{tiny, 100000};
  const auto ru = builder.SolveTarget(*n, 5);
  EXPECT_EQ(ru.within, Tri::kUnknown);  // (a) の予算切れ
}
// 深さの上限: oracle は Node の固定長の手の列を越えて局面を進めない（深さ kDepthMax - kDepthMargin の局面の問いは
// kUnknown。規約 F の取る手の確かめは同じ手数のまま局面を進めるので、手数の上限だけでは深さが抑えられない）
TEST_F(RuleF1Test, DepthGuard) {
  const std::string sfen = "4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1";  // G*5b の 1 手詰
  Position p;
  StateInfo si;
  p.set(sfen, &si, Threads[0]);
  const Depth edge = komori::kDepthMax - komori::rule_f1::kDepthMargin;
  // Node は手の列を固定長で持つ（数 MB）のでヒープに置く
  auto deep_ptr = std::make_unique<komori::Node>(p, true, 0, edge);
  auto& deep = *deep_ptr;
  komori::rule_f1::Oracle cut{0};
  EXPECT_EQ(cut.Mate(deep, 1), Tri::kUnknown);
  EXPECT_TRUE(cut.DepthCutoff());
  EXPECT_EQ(deep.GetDepth(), edge);
  EXPECT_EQ(cut.Mate(deep, 1), Tri::kUnknown);  // kUnknown は表に入れない
  // 2 手手前なら（王手と、玉方の局面）答える
  auto shallow_ptr = std::make_unique<komori::Node>(p, true, 0, edge - 2);
  auto& shallow = *shallow_ptr;
  komori::rule_f1::Oracle ok{0};
  EXPECT_EQ(ok.Mate(shallow, 1), Tri::kYes);
  EXPECT_FALSE(ok.DepthCutoff());
  komori::rule_f1::MainLine builder{cut, 100000};
  const auto r = builder.Solve(deep, 1);
  EXPECT_EQ(r.status, Tri::kUnknown);
}
// 純粋な詰みの優越（Rust の pure-mate dominance）: 同じ盤面と手番で、攻方の持ち駒が多い局面は、表から詰みと答える
TEST_F(RuleF1Test, PureMateDominance) {
  komori::rule_f1::Oracle oracle{0};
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

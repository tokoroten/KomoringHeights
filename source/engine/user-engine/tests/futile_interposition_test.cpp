#include <gtest/gtest.h>

#include <string>

#include "../futile_interposition.hpp"
#include "test_lib.hpp"

namespace {
class FutileInterpositionTest : public ::testing::Test {
 protected:
  void TearDown() override { komori::g_exclude_futile_drops = false; }

  /// `sfen` の玉方の局面で、無駄合を除く／除かないときの MovePicker の手の数を返す
  static std::pair<std::size_t, std::size_t> CountReplies(const std::string& sfen) {
    komori::g_exclude_futile_drops = false;
    TestNode plain{sfen, false};
    komori::g_exclude_futile_drops = true;
    TestNode excluded{sfen, false};
    komori::g_exclude_futile_drops = false;
    return {plain.MovePicker().size(), excluded.MovePicker().size()};
  }

  static bool IsFutileMated(const std::string& sfen) {
    TestNode n{sfen, false};
    return komori::futile::IsFutileMated(n.Pos(), 0);
  }
};
}  // namespace

TEST_F(FutileInterpositionTest, CapturedAndMatedAtOnce) {
  // 1一玉に1九飛の王手。2一と2二は3二のとで、1二は2四の桂で利いている。
  // どの合駒も飛車で取られて詰むので、合駒はすべて無駄合。
  const std::string sfen = "8k/6+P2/9/7N1/9/9/9/9/8R w r2b4g4s3n4l17p 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, 0);
  EXPECT_TRUE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, CapturedByDragon) {
  // 例外無駄合 X 型（issue #8 の例）。1五の合駒を1六の竜で取って詰む。
  const std::string sfen = "9/9/6+B2/8k/9/8+R/9/9/9 w rb4g4s4n4l18p 2";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, 0);
  EXPECT_TRUE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, Chain) {
  // 1九香の王手に対する合駒は、どれも香で取られ、また合駒しかない局面になる。
  const std::string sfen = "7l1/7pk/9/7+P1/9/9/9/9/8L w 2r2b4g4s4n2l16p 2";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, 0);
  EXPECT_TRUE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, EffectiveInterposition) {
  // 1二の合駒を飛車で取ると、玉で取り返せる。ほかの合駒も、取ったあとに1二へ合駒できるので無駄合ではない。
  const std::string sfen = "8k/6+P2/9/9/9/9/9/9/8R w r2b4g4s4n4l17p 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, plain);
  EXPECT_FALSE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, KingCanMove) {
  // 玉が逃げる手があるので、判定の対象外。
  const std::string sfen = "6p2/8k/9/6P+P1/9/9/9/9/8L w G2r2b3g4s4n3l15p 2";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, plain);
  EXPECT_FALSE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, CapturedByAnotherPiece) {
  // 例外無駄合 XY 型（issue #8 の例）。王手している角でなく竜で取って詰む合駒は、無駄合としない。
  const std::string sfen = "9/8p/8k/9/6B+R1/9/9/9/9 w rb4g4s4n4l17p 2";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_GT(plain, 0);
  EXPECT_EQ(excluded, plain);
}

TEST_F(FutileInterpositionTest, NoLegalMove) {
  // 合法手がない局面は詰んでいる
  EXPECT_TRUE(IsFutileMated("8k/7G1/7P1/9/9/9/9/9/9 w 2r2b3g4s4n4l17p 1"));
}

TEST_F(FutileInterpositionTest, OrNodeIsNotFiltered) {
  // 攻め方の手は除かない
  const std::string sfen = "8k/6+P2/9/7N1/9/9/9/9/8R b r2b4g4s3n4l17p 1";
  komori::g_exclude_futile_drops = false;
  TestNode plain{sfen, true};
  komori::g_exclude_futile_drops = true;
  TestNode excluded{sfen, true};
  EXPECT_EQ(plain.MovePicker().size(), excluded.MovePicker().size());
}

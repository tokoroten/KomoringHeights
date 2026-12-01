#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "../futile_interposition.hpp"
#include "test_lib.hpp"

namespace {
class FutileInterpositionTest : public ::testing::Test {
 protected:
  void TearDown() override {
    komori::g_exclude_futile_drops = false;
    komori::g_futile_memo = false;
    komori::futile::ClearFutileMemo();
  }

  /// `sfen` の玉方の局面で、無駄合を除く／除かないときの MovePicker の手の数を返す
  static std::pair<std::size_t, std::size_t> CountReplies(const std::string& sfen) {
    komori::g_exclude_futile_drops = false;
    TestNode plain{sfen, false};
    komori::g_exclude_futile_drops = true;
    TestNode excluded{sfen, false};
    komori::g_exclude_futile_drops = false;
    return {plain.MovePicker().size(), excluded.MovePicker().size()};
  }

  /// `sfen` の玉方の局面で、合駒 `drop` が無駄合かどうか（キャッシュを通さずに1手ずつ判定する）
  static bool IsFutileDrop(const std::string& sfen, Move drop) {
    TestNode n{sfen, false};
    const Square checker_sq = komori::futile::InterposableChecker(n.Pos());
    return komori::futile::IsFutileDrop(n.Pos(), checker_sq, drop, 0);
  }

  /// `sfen` の玉方の局面で、無駄合を除いたあとに残る手
  static std::vector<Move> KeptMoves(const std::string& sfen) {
    komori::g_exclude_futile_drops = true;
    TestNode n{sfen, false};
    komori::g_exclude_futile_drops = false;
    std::vector<Move> moves;
    for (const auto& m : n.MovePicker()) {
      moves.push_back(m.move);
    }
    return moves;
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

TEST_F(FutileInterpositionTest, NoPromotionOutsideZone) {
  // 2五の合駒は3五の飛車で取れるが、2五も3五も敵陣ではないので成れない。不成で取ると、角の利きが止まって玉が1六へ
  // 逃げられるので、無駄合ではない（成って取れるとみなすと、竜の利きで詰むので無駄合と誤って判定する）。
  const std::string sfen = "9/9/5B1G1/8p/6R1k/9/6G2/9/9 w g 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(excluded, plain);
  EXPECT_FALSE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, DependsOnInterposedPiece) {
  // 1七の金合は飛車で取られて詰む（玉方に持ち駒の桂しか残らず、桂は1八に打てない）ので無駄合。
  // 1七の桂合は、飛車で取られたあと1八へ金合ができ、それを取ると玉で取り返せるので無駄合ではない。
  // 同じ升への合駒でも、駒の種類で判定が変わる。
  const std::string sfen = "9/9/9/9/9/8R/9/9/6G1k w gn 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_EQ(plain, 3);  // G*1g, G*1h, N*1g
  EXPECT_EQ(excluded, plain - 1);
  EXPECT_FALSE(IsFutileMated(sfen));
  EXPECT_TRUE(IsFutileDrop(sfen, make_move_drop(GOLD, SQ_17, WHITE)));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(KNIGHT, SQ_17, WHITE)));
}

TEST_F(FutileInterpositionTest, NoPromotionOutsideZone2) {
  // 2八の飛合を2七の飛車で取れるが、2七も2八も敵陣ではないので成れない。不成で取ると角の利きが止まり、玉は1九の香を
  // 取って逃げられるので、無駄合ではない。
  const std::string sfen = "9/9/9/9/9/9/6BR1/5K3/7kL w r 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(excluded, plain);
  EXPECT_FALSE(IsFutileMated(sfen));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(ROOK, SQ_28, WHITE)));
}

TEST_F(FutileInterpositionTest, PromotionInZone) {
  // 上の形を敵陣に移したもの。2二の飛合を2三の飛車が成って取ると、竜の利きで1一の銀を取り返せず詰む。
  // 成って取る手は合法なので、無駄合とする。
  const std::string sfen = "7kS/5G3/7RS/5B3/9/9/9/9/9 w r 1";
  const auto [plain, excluded] = CountReplies(sfen);
  EXPECT_EQ(plain, 1);
  EXPECT_EQ(excluded, 0);
  EXPECT_TRUE(IsFutileMated(sfen));
}

TEST_F(FutileInterpositionTest, DependsOnInterposedPiece2) {
  // 1七の歩合は飛車で取られると桂しか残らず、桂は1八に打てないので詰む（無駄合）。1七の桂合は、取られたあと1八へ
  // 歩合ができ、それを取ると玉で取り返せるので無駄合ではない。生成の順（歩が先）によらず、桂合を残す。
  const std::string sfen = "9/9/9/9/9/8R/9/9/6K1k w np 1";
  EXPECT_TRUE(IsFutileDrop(sfen, make_move_drop(PAWN, SQ_17, WHITE)));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(KNIGHT, SQ_17, WHITE)));
  EXPECT_FALSE(IsFutileDrop(sfen, make_move_drop(PAWN, SQ_18, WHITE)));
  const auto kept = KeptMoves(sfen);
  const auto has = [&](Move m) { return std::find(kept.begin(), kept.end(), m) != kept.end(); };
  EXPECT_EQ(kept.size(), 2);
  EXPECT_FALSE(has(make_move_drop(PAWN, SQ_17, WHITE)));
  EXPECT_TRUE(has(make_move_drop(KNIGHT, SQ_17, WHITE)));
  EXPECT_TRUE(has(make_move_drop(PAWN, SQ_18, WHITE)));
}

TEST_F(FutileInterpositionTest, MemoGivesTheSameAnswers) {
  // 局面ごとの覚え（Classical で使う）は答えを変えない。同じ局面を2回問うと、2回目は覚えから答える。
  const std::vector<std::string> sfens = {
      "9/9/5B1G1/8p/6R1k/9/6G2/9/9 w g 1", "9/9/9/9/9/8R/9/9/6G1k w gn 1", "9/9/9/9/9/9/6BR1/5K3/7kL w r 1",
      "7kS/5G3/7RS/5B3/9/9/9/9/9 w r 1",  "9/9/9/9/9/8R/9/9/6K1k w np 1",
  };
  for (const auto& sfen : sfens) {
    komori::g_futile_memo = false;
    const bool plain = IsFutileMated(sfen);
    komori::g_futile_memo = true;
    komori::futile::ClearFutileMemo();
    EXPECT_EQ(IsFutileMated(sfen), plain) << sfen;
    EXPECT_EQ(IsFutileMated(sfen), plain) << sfen;
    EXPECT_FALSE(komori::futile::FutileMemo().empty());
  }
}

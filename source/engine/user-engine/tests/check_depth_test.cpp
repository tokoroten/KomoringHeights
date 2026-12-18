#include <gtest/gtest.h>

#include <algorithm>
#include <iostream>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "../../../position.h"
#include "../../../thread.h"
#include "../../../usi.h"
#include "../check_depth.hpp"

// TSUME fork (2026-12-18): the check-depth search (check_depth.hpp) against a search without table that follows the
// definition literally (repetition on the current path ends the line, the move into it not counted; mate = +inf).
namespace {
constexpr int kInf = 1 << 20;

/// legal moves of the attacker (checks) or the defender (evasions), as check_depth.hpp generates them
std::vector<Move> Moves(const Position& pos, bool or_node) {
  std::vector<Move> out;
  for (const auto& m : MoveList<LEGAL_ALL>(pos)) {
    if (!or_node || pos.gives_check(m.move)) {
      out.push_back(m.move);
    }
  }
  return out;
}

struct Brute {
  bool repetition{true};
  std::uint64_t nodes{0};
  std::uint64_t limit{std::numeric_limits<std::uint64_t>::max()};
  std::vector<Key> path;

  bool OnPath(Key k) const { return repetition && std::find(path.begin(), path.end(), k) != path.end(); }

  /// the number of checks the attacker forces from an attack position, at most `rem` (kInf: mate within rem)
  int Or(Position& pos, int rem) {
    if (rem == 0) {
      return 0;
    }
    int best = 0;
    for (const Move m : Moves(pos, true)) {
      ++nodes;
      StateInfo si;
      pos.do_move(m, si);
      int v = 0;
      if (!OnPath(pos.key())) {
        path.push_back(pos.key());
        const int c = And(pos, rem - 1);
        path.pop_back();
        v = c >= kInf ? kInf : 1 + c;
      }
      pos.undo_move(m);
      best = std::max(best, v);
      if (best >= kInf || nodes > limit) {
        break;
      }
    }
    return best;
  }

  int And(Position& pos, int rem) {
    const auto moves = Moves(pos, false);
    if (moves.empty()) {
      return kInf;
    }
    int worst = kInf;
    for (const Move m : moves) {
      ++nodes;
      StateInfo si;
      pos.do_move(m, si);
      int v = 0;
      if (!OnPath(pos.key())) {
        path.push_back(pos.key());
        v = Or(pos, rem);
        path.pop_back();
      }
      pos.undo_move(m);
      worst = std::min(worst, v);
      if (worst == 0 || nodes > limit) {
        break;
      }
    }
    return worst;
  }

  /// -1 when the limit was hit
  int Run(Position& pos, int cap) {
    path.assign(1, pos.key());
    nodes = 0;
    const int v = Or(pos, cap);
    return nodes > limit ? -1 : v;
  }
};

komori::check_depth::Result SearchDepth(const std::string& sfen, std::uint32_t ply_cap, std::uint64_t budget = 0) {
  Position p;
  StateInfo si;
  p.set(sfen, &si, Threads[0]);
  const std::string before = p.sfen();
  komori::check_depth::Searcher s{budget};
  auto r = s.Run(p, ply_cap);
  EXPECT_EQ(p.sfen(), before);
  return r;
}

int BruteValue(const std::string& sfen, int cap, bool repetition, std::uint64_t limit = 50'000'000) {
  Position p;
  StateInfo si;
  p.set(sfen, &si, Threads[0]);
  Brute b;
  b.repetition = repetition;
  b.limit = limit;
  return b.Run(p, cap);
}

/// the searcher's answer equals the literal definition (both capped at `ply_cap`)
void ExpectSame(const std::string& sfen, std::uint32_t ply_cap) {
  const int cap = static_cast<int>((ply_cap + 1) / 2);
  const int want = BruteValue(sfen, cap, true);
  ASSERT_GE(want, 0) << sfen;
  const auto r = SearchDepth(sfen, ply_cap);
  EXPECT_FALSE(r.budget_out) << sfen;
  if (want >= cap) {
    EXPECT_TRUE(r.capped) << sfen;
    EXPECT_FALSE(r.exact) << sfen;
    EXPECT_EQ(r.checks, static_cast<std::uint32_t>(cap)) << sfen;
    EXPECT_EQ(r.mate, want >= kInf) << sfen;
  } else {
    EXPECT_TRUE(r.exact) << sfen;
    EXPECT_FALSE(r.capped) << sfen;
    EXPECT_EQ(static_cast<int>(r.checks), want) << sfen;
  }
}
}  // namespace

TEST(CheckDepthTest, NoCheck) {
  const auto r = SearchDepth("8k/9/9/9/9/9/9/9/9 b - 1", 63);
  EXPECT_EQ(r.checks, 0U);
  EXPECT_TRUE(r.exact);
  EXPECT_FALSE(r.capped);
  EXPECT_EQ(r.nodes, 0U);
}

TEST(CheckDepthTest, OneCheck) {
  // P*1b: the king takes it or steps aside, and the attacker has nothing left
  const auto r = SearchDepth("8k/9/9/9/9/9/9/9/9 b P 1", 63);
  EXPECT_EQ(r.checks, 1U);
  EXPECT_TRUE(r.exact);
}

TEST(CheckDepthTest, PawnDropMateIsNoCheck) {
  // 1a king, 2b... : P*1b would be pawn-drop mate (3c silver, 2d knight): illegal, and the bishop checks instead
  const std::string ufz = "7pk/9/6S2/7N1/9/9/9/9/9 b P2rb4g3s3n4l16p 1";
  ExpectSame(ufz, 5);
  const auto r = SearchDepth(ufz, 5);
  EXPECT_FALSE(r.mate);
  g_pawn_drop_mate_legal = true;
  const auto allowed = SearchDepth(ufz, 5);
  g_pawn_drop_mate_legal = false;
  EXPECT_TRUE(allowed.mate);
  EXPECT_TRUE(allowed.capped);
}

TEST(CheckDepthTest, Mate) {
  const auto r = SearchDepth("4k4/9/4P4/9/9/9/9/9/9 b G2r2b3g4s4n4l17p 1", 63);
  EXPECT_TRUE(r.capped);
  EXPECT_TRUE(r.mate);
  EXPECT_EQ(r.checks, 32U);
}

TEST(CheckDepthTest, Budget) {
  const auto r = SearchDepth("8k/9/9/9/9/9/9/9/9 b R 1", 63, 5000);
  EXPECT_TRUE(r.budget_out);
  EXPECT_FALSE(r.exact);
  EXPECT_EQ(r.nodes, 5000U);
  EXPECT_GE(r.checks, 2U);
  // the same budget gives the same answer
  const auto again = SearchDepth("8k/9/9/9/9/9/9/9/9 b R 1", 63, 5000);
  EXPECT_EQ(again.checks, r.checks);
  EXPECT_EQ(again.nodes, r.nodes);
}

TEST(CheckDepthTest, RepetitionEndsLine) {
  // R8d (check), K9b, R9d (check), K8a is the root again: the run ends after 2 checks. Without the repetition rule the
  // rook would go on checking.
  const std::string rep = "1k1s5/9/9/R8/9/9/9/9/9 b - 1";
  const auto r = SearchDepth(rep, 63);
  EXPECT_TRUE(r.exact);
  EXPECT_EQ(r.checks, 2U);
  EXPECT_EQ(BruteValue(rep, 4, true), 2);
  EXPECT_GT(BruteValue(rep, 4, false), 2);
  ExpectSame(rep, 7);
}

TEST(CheckDepthTest, FixedPositionsEqualDefinition) {
  for (const char* sfen : {"8k/9/9/9/9/9/9/9/9 b R 1", "8k/9/9/9/9/9/9/9/9 b B 1", "8k/9/9/9/9/9/9/9/9 b G 1",
                           "8k/9/9/9/9/9/9/9/9 b S 1", "8k/9/9/9/9/9/9/9/9 b GS 1", "4k4/9/9/9/9/9/9/9/9 b RL 1",
                           "8k/9/7+R1/9/9/9/9/9/9 b - 1", "7lk/9/9/9/9/9/9/9/9 b R 1", "4k4/9/9/9/9/9/9/9/9 b BN 1"}) {
    for (std::uint32_t ply_cap : {1U, 3U, 5U, 7U}) {
      ExpectSame(sfen, ply_cap);
    }
  }
}

// Random small positions (deterministic seed): the attacker has one or two pieces on the board and up to two in hand,
// the defender a king and up to one piece. Positions where the brute force is too large are skipped. Also counts
// the positions where the repetition rule changes the value, so the GHI handling is exercised.
TEST(CheckDepthTest, RandomPositionsEqualDefinition) {
  std::mt19937 rng(20261218);
  const std::string board_pieces[] = {"R", "B", "G", "S", "+R", "+B", "+P"};
  const char hand_pieces[] = {'R', 'B', 'G', 'S', 'N', 'L', 'P'};
  const std::string def_pieces[] = {"g", "s", "p", "l"};
  int checked = 0;
  int rep_sensitive = 0;
  int nonzero = 0;
  for (int t = 0; t < 400 && checked < 120; ++t) {
    std::vector<std::string> sq(81);
    const int king = static_cast<int>(rng() % 27);  // ranks a-c
    sq[king] = "k";
    const int nb = 1 + static_cast<int>(rng() % 2);
    for (int i = 0; i < nb; ++i) {
      const int s = static_cast<int>(rng() % 81);
      if (sq[s].empty()) sq[s] = board_pieces[rng() % 7];
    }
    if (rng() % 2) {
      const int s = static_cast<int>(rng() % 54);
      if (sq[s].empty()) sq[s] = def_pieces[rng() % 4];
    }
    std::string hand;
    const int nh = static_cast<int>(rng() % 3);
    for (int i = 0; i < nh; ++i) hand.push_back(hand_pieces[rng() % 7]);
    std::sort(hand.begin(), hand.end());
    hand.erase(std::unique(hand.begin(), hand.end()), hand.end());
    std::string board;
    for (int r = 0; r < 9; ++r) {
      int empty = 0;
      for (int f = 0; f < 9; ++f) {
        const auto& x = sq[r * 9 + f];
        if (x.empty()) {
          ++empty;
          continue;
        }
        if (empty) board += std::to_string(empty);
        empty = 0;
        board += x;
      }
      if (empty) board += std::to_string(empty);
      if (r < 8) board += "/";
    }
    const std::string sfen = board + " b " + (hand.empty() ? "-" : hand) + " 1";
    Position p;
    StateInfo si;
    p.set(sfen, &si, Threads[0]);
    // the defender may not be in check with the attacker to move; a defender's pawn or lance on its last rank is not a
    // position
    if (p.attackers_to(BLACK, p.king_square(WHITE))) continue;
    bool bad = false;
    for (int s = 72; s < 81; ++s) bad = bad || sq[s] == "p" || sq[s] == "l";
    if (bad) continue;
    const std::uint32_t ply_cap = 7;
    const int want = BruteValue(sfen, 4, true, 3'000'000);
    if (want < 0) continue;
    ++checked;
    nonzero += want > 0;
    if (const int free_value = BruteValue(sfen, 4, false, 3'000'000); free_value != want) {
      ++rep_sensitive;
      std::cout << "repetition changes " << sfen << ": " << free_value << " -> " << want << std::endl;
    }
    ExpectSame(sfen, ply_cap);
  }
  EXPECT_GE(checked, 60);
  EXPECT_GE(nonzero, 20);
  EXPECT_GE(rep_sensitive, 1);
  std::cout << "check depth: " << checked << " random positions, " << nonzero << " with a check, " << rep_sensitive
            << " where repetition changes the value" << std::endl;
}

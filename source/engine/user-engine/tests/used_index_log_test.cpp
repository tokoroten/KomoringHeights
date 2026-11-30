#include <gtest/gtest.h>

#include "../regular_table.hpp"
#include "../repetition_table.hpp"
#include "../used_index_log.hpp"
#include "test_lib.hpp"

using komori::MateLen;
using komori::tt::RegularTable;
using komori::tt::RepetitionTable;
using komori::tt::UsedIndexLog;

TEST(UsedIndexLogTest, OverflowUntilReset) {
  UsedIndexLog log;
  log.SetLimit(2);
  EXPECT_FALSE(log.Usable());
  log.Add(3);
  EXPECT_TRUE(log.Indices().empty());

  log.Reset();
  EXPECT_TRUE(log.Usable());
  log.Add(3);
  log.Add(4);
  EXPECT_EQ(log.Indices().size(), 2);
  EXPECT_TRUE(log.Usable());

  // 上限を超えたら表全体の消去に戻る
  log.Add(5);
  EXPECT_FALSE(log.Usable());
  EXPECT_TRUE(log.Indices().empty());
}

TEST(UsedIndexLogTest, Overflow) {
  UsedIndexLog log;
  log.SetLimit(10);
  log.Reset();
  log.Add(1);
  log.Overflow();
  EXPECT_FALSE(log.Usable());
  EXPECT_TRUE(log.Indices().empty());
}

namespace {
/// `key` の位置にエントリを作る（`FindOrCreate()` と同じく、作ったら `NoteUsed()` を呼ぶ）
void CreateEntry(RegularTable& tt, Key key) {
  for (auto itr = tt.PointerOf(key);; ++itr) {
    if (itr->IsNull()) {
      itr->Init(key, HAND_ZERO);
      itr.NoteUsed();
      return;
    }
  }
}

bool AllNull(RegularTable& tt) {
  for (auto&& entry : tt) {
    if (!entry.IsNull()) {
      return false;
    }
  }
  return true;
}
}  // namespace

TEST(RegularTableUsedEntryLogTest, ClearUsedEntries) {
  RegularTable tt;
  tt.Resize(800);
  tt.SetUsedEntryLog(true);
  tt.Clear();

  for (Key key = 0; key < 50; ++key) {
    CreateEntry(tt, key * 0x0123'4567'89ab'cdefULL);
  }
  EXPECT_FALSE(AllNull(tt));
  tt.Clear();
  EXPECT_TRUE(AllNull(tt));
}

TEST(RegularTableUsedEntryLogTest, ClearAfterOverflow) {
  RegularTable tt;
  tt.Resize(800);
  tt.SetUsedEntryLog(true);
  tt.Clear();

  // 上限（表の 1/8 = 100 個）を超えて作る
  for (Key key = 0; key < 300; ++key) {
    CreateEntry(tt, key * 0x0123'4567'89ab'cdefULL);
  }
  tt.Clear();
  EXPECT_TRUE(AllNull(tt));
}

TEST(RegularTableUsedEntryLogTest, ClearAfterCompaction) {
  RegularTable tt;
  tt.Resize(800);
  tt.SetUsedEntryLog(true);
  tt.Clear();

  for (Key key = 0; key < 50; ++key) {
    CreateEntry(tt, key * 0x0123'4567'89ab'cdefULL);
  }
  // コンパクションでエントリが動いても、すべて消える
  tt.CompactEntries();
  tt.Clear();
  EXPECT_TRUE(AllNull(tt));
}

TEST(RepetitionTableUsedEntryLogTest, ClearInsertedKeys) {
  RepetitionTable rep_table{1000};
  for (Key key = 1; key <= 100; ++key) {
    rep_table.Insert(key * 0x0123'4567'89ab'cdefULL, 3, MateLen{33});
  }
  rep_table.Clear();
  for (Key key = 1; key <= 100; ++key) {
    EXPECT_FALSE(rep_table.Contains(key * 0x0123'4567'89ab'cdefULL, MateLen{33}));
  }

  // 上限（表の 1/8）を超えて入れても、すべて消える
  for (Key key = 1; key <= 400; ++key) {
    rep_table.Insert(key * 0x0123'4567'89ab'cdefULL, 3, MateLen{33});
  }
  rep_table.Clear();
  for (Key key = 1; key <= 400; ++key) {
    EXPECT_FALSE(rep_table.Contains(key * 0x0123'4567'89ab'cdefULL, MateLen{33}));
  }
}

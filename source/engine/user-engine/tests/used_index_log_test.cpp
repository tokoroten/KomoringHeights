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
  log.SetEnabled(true);
  log.SetLimit(2, 16);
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

TEST(UsedIndexLogTest, TableTooLargeForIndices) {
  // 添字は 32 ビットで覚えるので、2^32 を超える表では使わない（常に表全体を走査する）
  UsedIndexLog log;
  log.SetEnabled(true);
  log.SetLimit(10, (std::size_t{1} << 32) + 1);
  log.Reset();
  EXPECT_FALSE(log.Usable());
  log.Add(1);
  EXPECT_TRUE(log.Indices().empty());
  log.Reset();
  EXPECT_FALSE(log.Usable());
}

TEST(UsedIndexLogTest, IndexOutOfRange) {
  // 32 ビットに入らない添字が来たら、切り詰めずにあふれとする
  UsedIndexLog log;
  log.SetEnabled(true);
  log.SetLimit(10, std::size_t{1} << 32);
  log.Reset();
  log.Add(3);
  EXPECT_TRUE(log.Usable());
  log.Add(std::size_t{1} << 32);
  EXPECT_FALSE(log.Usable());
  EXPECT_TRUE(log.Indices().empty());
}

TEST(UsedIndexLogTest, Overflow) {
  UsedIndexLog log;
  log.SetEnabled(true);
  log.SetLimit(10, 80);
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

TEST(RepetitionTableUsedEntryLogTest, ClearAfterGarbageCollection) {
  // 1000 要素の表は 50 個ごとに世代が進み、6 世代目（300 個目）で GC（古いエントリの削除とコンパクション）が走る
  RepetitionTable rep_table{1000};
  const auto key_of = [](Key key) { return key * 0x0123'4567'89ab'cdefULL; };
  for (Key key = 1; key <= 400; ++key) {
    rep_table.Insert(key_of(key), 3, MateLen{33});
  }
  // GC が走ったので、最初のほうのエントリは消えている
  EXPECT_FALSE(rep_table.Contains(key_of(1), MateLen{33}));
  EXPECT_TRUE(rep_table.Contains(key_of(400), MateLen{33}));
  rep_table.Clear();
  for (Key key = 1; key <= 400; ++key) {
    EXPECT_FALSE(rep_table.Contains(key_of(key), MateLen{33}));
  }

  // 全体の消去のあとは、また使った要素だけで消せる
  for (Key key = 1; key <= 50; ++key) {
    rep_table.Insert(key_of(key + 1000), 3, MateLen{33});
  }
  rep_table.Clear();
  for (Key key = 1; key <= 50; ++key) {
    EXPECT_FALSE(rep_table.Contains(key_of(key + 1000), MateLen{33}));
  }
}

TEST(RegularTableUsedEntryLogTest, ClearAfterGarbageCollection) {
  RegularTable tt;
  tt.Resize(800);
  tt.SetUsedEntryLog(true);
  tt.Clear();

  for (Key key = 0; key < 50; ++key) {
    CreateEntry(tt, key * 0x0123'4567'89ab'cdefULL);
  }
  // GC はエントリを消して詰めるので、次の消去は表全体を走査する。どちらでも表は空になる
  tt.CollectGarbage(0.5);
  for (Key key = 50; key < 60; ++key) {
    CreateEntry(tt, key * 0x0123'4567'89ab'cdefULL);
  }
  tt.Clear();
  EXPECT_TRUE(AllNull(tt));
}

TEST(UsedIndexLogTest, DisabledNeverRecords) {
  // 使わないあいだは常にあふれていて、何も書かない（多スレッドの探索から呼ばれてもよい）
  UsedIndexLog log;
  log.SetLimit(10, 80);
  log.Reset();
  EXPECT_FALSE(log.Usable());
  log.Add(3);
  EXPECT_TRUE(log.Indices().empty());
  EXPECT_EQ(log.Indices().capacity(), 0);

  log.SetEnabled(true);
  EXPECT_GE(log.Indices().capacity(), 10);  // 上限まで先に確保する
  log.Reset();
  log.Add(3);
  EXPECT_TRUE(log.Usable());
  EXPECT_EQ(log.Indices().size(), 1);
}

TEST(RegularTableUsedEntryLogTest, PointerMadeBeforeEnabling) {
  RegularTable tt;
  tt.Resize(800);
  tt.Clear();
  const Key key = 0x0123'4567'89ab'cdefULL;
  // 記録を使う前に作ったポインタ（探索の Query が持つもの）
  auto ptr = tt.PointerOf(key);

  tt.SetUsedEntryLog(true);
  tt.Clear();  // 表全体を消す（記録はここから）
  for (auto itr = ptr;; ++itr) {
    if (itr->IsNull()) {
      itr->Init(key, HAND_ZERO);
      itr.NoteUsed();
      break;
    }
  }
  tt.Clear();  // 覚えたエントリだけを消す。古いポインタで作ったエントリも覚えている
  EXPECT_TRUE(AllNull(tt));
}

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <numeric>
#include <vector>

#include "../portable_sort.hpp"

namespace {
std::vector<int> MakeKeys(std::size_t n, std::uint32_t seed, std::uint32_t modulo) {
  std::vector<int> keys(n);
  for (auto& key : keys) {
    seed = seed * 1103515245u + 12345u;
    key = static_cast<int>((seed >> 16) % modulo);
  }
  return keys;
}

std::vector<int> SortIndices(const std::vector<int>& keys) {
  std::vector<int> idx(keys.size());
  std::iota(idx.begin(), idx.end(), 0);
  komori::PortableSort(idx.begin(), idx.end(), [&](int lhs, int rhs) { return keys[lhs] < keys[rhs]; });
  return idx;
}
}  // namespace

TEST(PortableSortTest, Empty) {
  std::vector<int> vec{};
  komori::PortableSort(vec.begin(), vec.end(), std::less<int>{});
  EXPECT_TRUE(vec.empty());
}

TEST(PortableSortTest, SortsAscending) {
  for (std::size_t n = 1; n <= 300; ++n) {
    auto vec = MakeKeys(n, static_cast<std::uint32_t>(n), 1000);
    auto expected = vec;
    std::sort(expected.begin(), expected.end());

    komori::PortableSort(vec.begin(), vec.end(), std::less<int>{});
    EXPECT_EQ(vec, expected) << n;
  }
}

TEST(PortableSortTest, SortsDescendingInput) {
  std::vector<int> vec(1000);
  std::iota(vec.rbegin(), vec.rend(), 0);
  komori::PortableSort(vec.begin(), vec.end(), std::less<int>{});
  EXPECT_TRUE(std::is_sorted(vec.begin(), vec.end()));
}

TEST(PortableSortTest, OrderOfEqualElementsIsFixed) {
  // 下の入力に対して libstdc++ の std::sort が返す並び順（等しい要素の順序を含む）。
  // どの標準ライブラリでビルドしても、この並び順にならなければならない。
  const std::vector<int> expected{23, 2,  26, 21, 27, 34, 33, 17, 29, 1, 19, 18, 28, 15, 12, 11, 9, 32, 5,  38,
                                  30, 31, 36, 20, 25, 24, 0,  16, 14, 8, 7,  4,  3,  22, 13, 10, 6, 35, 37, 39};
  EXPECT_EQ(SortIndices(MakeKeys(40, 334, 4)), expected);
}

#if defined(__GLIBCXX__)
TEST(PortableSortTest, SameAsLibstdcxx) {
  for (std::size_t n = 0; n <= 300; ++n) {
    const auto keys = MakeKeys(n, static_cast<std::uint32_t>(n) + 264, 5);
    std::vector<int> expected(n);
    std::iota(expected.begin(), expected.end(), 0);
    std::sort(expected.begin(), expected.end(), [&](int lhs, int rhs) { return keys[lhs] < keys[rhs]; });

    EXPECT_EQ(SortIndices(keys), expected) << n;
  }
}
#endif  // defined(__GLIBCXX__)

TEST(PortableSortTest, ProxyReference) {
  // std::vector<bool> の要素は代理参照なので、退避する値は値型で持たないと上書きされる
  for (const std::size_t n : {2, 3, 17, 40, 100}) {
    std::vector<bool> vec(n);
    for (std::size_t i = 0; i < n; ++i) {
      vec[i] = (i * 7 + 3) % 5 < 2;
    }
    const auto num_true = std::count(vec.begin(), vec.end(), true);
    komori::PortableSort(vec.begin(), vec.end(), [](bool lhs, bool rhs) { return lhs < rhs; });
    EXPECT_EQ(std::count(vec.begin(), vec.end(), true), num_true) << n;
    EXPECT_TRUE(std::is_sorted(vec.begin(), vec.end())) << n;
  }
}

TEST(PortableSortTest, ProxyReferenceHeap) {
  // 深さの上限で使うヒープソートの経路
  std::vector<bool> vec{true, false, true, false, false, true, false};
  auto comp = [](bool lhs, bool rhs) { return lhs < rhs; };
  komori::detail::psort::HeapSelectAndSort(vec.begin(), vec.end(), vec.end(), comp);
  EXPECT_EQ(std::count(vec.begin(), vec.end(), true), 3);
  EXPECT_TRUE(std::is_sorted(vec.begin(), vec.end()));
}

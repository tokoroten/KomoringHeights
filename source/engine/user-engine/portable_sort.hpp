/**
 * @file portable_sort.hpp
 */
#ifndef KOMORI_PORTABLE_SORT_HPP_
#define KOMORI_PORTABLE_SORT_HPP_

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace komori {
namespace detail {
namespace psort {
/// 挿入ソートに切り替える要素数の閾値（libstdc++ の `_S_threshold` と同じ）
constexpr std::ptrdiff_t kThreshold = 16;

/**
 * @brief floor(log2(n)) を返す
 * @param n 正の整数
 * @return floor(log2(n))
 */
inline std::ptrdiff_t Lg(std::ptrdiff_t n) {
  std::ptrdiff_t k = 0;
  while (n > 1) {
    n >>= 1;
    ++k;
  }
  return k;
}

/// libstdc++ の `std::__push_heap` と同じ処理
template <typename It, typename Value, typename Comp>
void PushHeap(It first, std::ptrdiff_t hole, std::ptrdiff_t top, Value value, Comp& comp) {
  std::ptrdiff_t parent = (hole - 1) / 2;
  while (hole > top && comp(*(first + parent), value)) {
    *(first + hole) = std::move(*(first + parent));
    hole = parent;
    parent = (hole - 1) / 2;
  }
  *(first + hole) = std::move(value);
}

/// libstdc++ の `std::__adjust_heap` と同じ処理
template <typename It, typename Value, typename Comp>
void AdjustHeap(It first, std::ptrdiff_t hole, std::ptrdiff_t len, Value value, Comp& comp) {
  const std::ptrdiff_t top = hole;
  std::ptrdiff_t second = hole;
  while (second < (len - 1) / 2) {
    second = 2 * (second + 1);
    if (comp(*(first + second), *(first + (second - 1)))) {
      second--;
    }
    *(first + hole) = std::move(*(first + second));
    hole = second;
  }
  if ((len & 1) == 0 && second == (len - 2) / 2) {
    second = 2 * (second + 1);
    *(first + hole) = std::move(*(first + (second - 1)));
    hole = second - 1;
  }
  PushHeap(first, hole, top, std::move(value), comp);
}

/// libstdc++ の `std::__make_heap` と同じ処理
template <typename It, typename Comp>
void MakeHeap(It first, It last, Comp& comp) {
  const std::ptrdiff_t len = last - first;
  if (len < 2) {
    return;
  }
  std::ptrdiff_t parent = (len - 2) / 2;
  while (true) {
    typename std::iterator_traits<It>::value_type value = std::move(*(first + parent));
    AdjustHeap(first, parent, len, std::move(value), comp);
    if (parent == 0) {
      return;
    }
    parent--;
  }
}

/// libstdc++ の `std::__heap_select` と `std::__sort_heap`（`std::__partial_sort`）と同じ処理
template <typename It, typename Comp>
void HeapSelectAndSort(It first, It middle, It last, Comp& comp) {
  MakeHeap(first, middle, comp);
  for (It i = middle; i < last; ++i) {
    if (comp(*i, *first)) {
      typename std::iterator_traits<It>::value_type value = std::move(*i);
      *i = std::move(*first);
      AdjustHeap(first, 0, middle - first, std::move(value), comp);
    }
  }
  while (middle - first > 1) {
    --middle;
    typename std::iterator_traits<It>::value_type value = std::move(*middle);
    *middle = std::move(*first);
    AdjustHeap(first, 0, middle - first, std::move(value), comp);
  }
}

/// libstdc++ の `std::__move_median_to_first` と同じ処理
template <typename It, typename Comp>
void MoveMedianToFirst(It result, It a, It b, It c, Comp& comp) {
  using std::iter_swap;
  if (comp(*a, *b)) {
    if (comp(*b, *c)) {
      iter_swap(result, b);
    } else if (comp(*a, *c)) {
      iter_swap(result, c);
    } else {
      iter_swap(result, a);
    }
  } else if (comp(*a, *c)) {
    iter_swap(result, a);
  } else if (comp(*b, *c)) {
    iter_swap(result, c);
  } else {
    iter_swap(result, b);
  }
}

/// libstdc++ の `std::__unguarded_partition` と同じ処理
template <typename It, typename Comp>
It UnguardedPartition(It first, It last, It pivot, Comp& comp) {
  while (true) {
    while (comp(*first, *pivot)) {
      ++first;
    }
    --last;
    while (comp(*pivot, *last)) {
      --last;
    }
    if (!(first < last)) {
      return first;
    }
    std::iter_swap(first, last);
    ++first;
  }
}

/// libstdc++ の `std::__introsort_loop` と同じ処理
template <typename It, typename Comp>
void IntrosortLoop(It first, It last, std::ptrdiff_t depth_limit, Comp& comp) {
  while (last - first > kThreshold) {
    if (depth_limit == 0) {
      HeapSelectAndSort(first, last, last, comp);
      return;
    }
    --depth_limit;
    It mid = first + (last - first) / 2;
    MoveMedianToFirst(first, first + 1, mid, last - 1, comp);
    It cut = UnguardedPartition(first + 1, last, first, comp);
    IntrosortLoop(cut, last, depth_limit, comp);
    last = cut;
  }
}

/// libstdc++ の `std::__unguarded_linear_insert` と同じ処理
template <typename It, typename Comp>
void UnguardedLinearInsert(It last, Comp& comp) {
  typename std::iterator_traits<It>::value_type value = std::move(*last);
  It next = last;
  --next;
  while (comp(value, *next)) {
    *last = std::move(*next);
    last = next;
    --next;
  }
  *last = std::move(value);
}

/// libstdc++ の `std::__insertion_sort` と同じ処理
template <typename It, typename Comp>
void InsertionSort(It first, It last, Comp& comp) {
  if (first == last) {
    return;
  }
  for (It i = first + 1; i != last; ++i) {
    if (comp(*i, *first)) {
      typename std::iterator_traits<It>::value_type value = std::move(*i);
      std::move_backward(first, i, i + 1);
      *first = std::move(value);
    } else {
      UnguardedLinearInsert(i, comp);
    }
  }
}
}  // namespace psort
}  // namespace detail

/**
 * @brief 標準ライブラリによらず同じ結果になる `std::sort`
 *
 * `std::sort` は安定ではなく、等しい要素の並び順は標準ライブラリの実装に依存する。`LocalExpansion` の子局面の
 * 並べ替えは比較関数が等しいと判定する組を含むため、libstdc++ でビルドしたエンジン（g++、MSYS2 の mingw64 など）と
 * libc++ でビルドしたエンジン（macOS の clang、llvm-mingw など）とで探索順が変わり、同じ局面でも探索局面数が
 * 変わってしまう。
 *
 * この関数は libstdc++ の `std::sort`（median-of-three の introsort、深さ超過時のヒープソート、閾値 16 の最後の
 * 挿入ソート）を 1 手順ずつ再現する。そのため、どの標準ライブラリでビルドしても libstdc++ の `std::sort` と同じ
 * 並び順になる。
 *
 * @tparam It ランダムアクセスイテレータ
 * @tparam Comp 比較関数の型
 * @param first 範囲の先頭
 * @param last 範囲の末尾
 * @param comp 比較関数（strict weak ordering）
 */
template <typename It, typename Comp>
void PortableSort(It first, It last, Comp comp) {
  if (first == last) {
    return;
  }
  detail::psort::IntrosortLoop(first, last, detail::psort::Lg(last - first) * 2, comp);
  if (last - first > detail::psort::kThreshold) {
    detail::psort::InsertionSort(first, first + detail::psort::kThreshold, comp);
    for (It i = first + detail::psort::kThreshold; i != last; ++i) {
      detail::psort::UnguardedLinearInsert(i, comp);
    }
  } else {
    detail::psort::InsertionSort(first, last, comp);
  }
}
}  // namespace komori

#endif  // KOMORI_PORTABLE_SORT_HPP_

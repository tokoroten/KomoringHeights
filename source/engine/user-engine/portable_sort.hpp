/**
 * @file portable_sort.hpp
 *
 * TSUME fork: a std::sort whose result does not depend on the C++ standard library.
 *
 * `std::sort` is unstable, and the order of equal elements is implementation-defined. KomoringHeights sorts the
 * children of a node with `std::sort` (LocalExpansion), so libstdc++ (g++, MSYS2 mingw64) and libc++ (llvm-mingw,
 * macOS) builds explore in different orders and report different node counts for the same position.
 *
 * This header reproduces the libstdc++ algorithm (introsort with median-of-three pivot, heap sort fallback, final
 * insertion sort with threshold 16; unchanged in libstdc++ from GCC 4.x through GCC 14) step by step, so every build
 * visits nodes in the same order as the official 1.1.0 binaries (built with MSYS2 mingw64 g++/clang++ on libstdc++).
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
constexpr std::ptrdiff_t kThreshold = 16;

inline std::ptrdiff_t Lg(std::ptrdiff_t n) {
  std::ptrdiff_t k = 0;
  while (n > 1) {
    n >>= 1;
    ++k;
  }
  return k;
}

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

/// libstdc++ と同じ順序で並べる std::sort（標準ライブラリによらず同じ結果）
template <typename It, typename Comp>
void PortableSort(It first, It last, Comp comp) {
  using namespace detail::psort;
  if (first == last) {
    return;
  }
  IntrosortLoop(first, last, Lg(last - first) * 2, comp);
  if (last - first > kThreshold) {
    InsertionSort(first, first + kThreshold, comp);
    for (It i = first + kThreshold; i != last; ++i) {
      UnguardedLinearInsert(i, comp);
    }
  } else {
    InsertionSort(first, last, comp);
  }
}
}  // namespace komori

#endif  // KOMORI_PORTABLE_SORT_HPP_

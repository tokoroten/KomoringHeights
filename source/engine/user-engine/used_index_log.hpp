/**
 * @file used_index_log.hpp
 */
#ifndef KOMORI_USED_INDEX_LOG_HPP_
#define KOMORI_USED_INDEX_LOG_HPP_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace komori::tt {
/**
 * @brief 前回の消去のあとに使い始めた要素の添字を覚えておくクラス。
 *
 * 表を消すとき、表全体を走査する代わりに、ここに覚えた要素だけを空に戻す。覚えた数が `limit` を超えたときや、
 * 要素を動かす処理（GC のコンパクションなど）をしたときは「あふれ」とし、次の消去は表全体を走査する。
 * どちらで消しても、消したあとの表の中身は同じになる。
 */
class UsedIndexLog {
 public:
  /// 次の消去を表全体の走査にする
  void Overflow() noexcept {
    overflow_ = true;
    indices_.clear();
  }
  /**
   * @brief 覚える数の上限を設定し、次の消去を表全体の走査にする
   * @param limit      覚える数の上限
   * @param table_size 表の要素数。添字を 32 ビットで覚えるので、2^32 を超える表では使わない（常に全体を走査する）
   */
  void SetLimit(std::size_t limit, std::size_t table_size) {
    limit_ = static_cast<std::uint64_t>(table_size) > kMaxTableSize ? 0 : limit;
    // 探索中に確保し直さないよう、上限まで先に確保する（表の 1/8 × 4 バイト）。使わないときは確保しない
    indices_.clear();
    indices_.shrink_to_fit();
    if (enabled_) {
      indices_.reserve(limit_);
    }
    Overflow();
  }
  /**
   * @brief 記録を使うかどうかを設定し、次の消去を表全体の走査にする。
   *
   * 使わないあいだは常に「あふれ」のままで、`Add()` は何も書かない（多スレッドの探索から呼ばれてもよい）。
   * 使うあいだは 1 スレッドで探索すること。
   */
  void SetEnabled(bool enabled) {
    enabled_ = enabled;
    if (enabled_ && indices_.capacity() < limit_) {
      indices_.reserve(limit_);
    }
    Overflow();
  }
  /// 添字 `idx` の要素を使い始めたことを覚える
  void Add(std::size_t idx) {
    // In multi-thread searches GC can write overflow_ during compaction.
    // enabled_ is fixed before the workers start. Never read past it then.
    if (!enabled_ || overflow_) {
      return;
    }
    if (indices_.size() >= limit_ || indices_.size() >= indices_.capacity() ||
        static_cast<std::uint64_t>(idx) >= kMaxTableSize) {
      Overflow();
      return;
    }
    indices_.push_back(static_cast<std::uint32_t>(idx));
  }
  /// 覚えた要素だけを消せばよいなら true
  bool Usable() const noexcept { return !overflow_; }
  /// 覚えた添字
  const std::vector<std::uint32_t>& Indices() const noexcept { return indices_; }
  /// 消去が終わったので、覚えた添字を捨てて記録をやり直す
  void Reset() noexcept {
    indices_.clear();
    overflow_ = (limit_ == 0 || !enabled_);
  }

 private:
  /// 添字を 32 ビットで覚えられる表の大きさの上限
  static constexpr std::uint64_t kMaxTableSize = std::uint64_t{1} << 32;

  std::vector<std::uint32_t> indices_;  ///< 使い始めた要素の添字
  std::size_t limit_{0};                ///< 覚える数の上限
  bool overflow_{true};                 ///< 上限を超えたか、要素を動かしたか
  bool enabled_{false};                 ///< 記録を使うか（`SetEnabled()`）
};
}  // namespace komori::tt

#endif  // KOMORI_USED_INDEX_LOG_HPP_

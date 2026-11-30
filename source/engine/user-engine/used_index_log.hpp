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
    indices_.reserve(std::min<std::size_t>(limit_, 4096));
    Overflow();
  }
  /// 添字 `idx` の要素を使い始めたことを覚える
  void Add(std::size_t idx) {
    if (overflow_) {
      return;
    }
    if (indices_.size() >= limit_ || static_cast<std::uint64_t>(idx) >= kMaxTableSize) {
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
    overflow_ = (limit_ == 0);
  }

 private:
  /// 添字を 32 ビットで覚えられる表の大きさの上限
  static constexpr std::uint64_t kMaxTableSize = std::uint64_t{1} << 32;

  std::vector<std::uint32_t> indices_;  ///< 使い始めた要素の添字
  std::size_t limit_{0};                ///< 覚える数の上限
  bool overflow_{true};                 ///< 上限を超えたか、要素を動かしたか
};
}  // namespace komori::tt

#endif  // KOMORI_USED_INDEX_LOG_HPP_

/**
 * @file search_monitor.hpp
 */
#ifndef KOMORI_SEARCH_MONITOR_HPP_
#define KOMORI_SEARCH_MONITOR_HPP_

#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>

#include "../../thread.h"
#include "circular_array.hpp"
#include "periodic_alarm.hpp"
#include "typedefs.hpp"
#include "usi_info.hpp"

namespace komori {
/// GC をするタイミング。置換表使用率がこの値を超えていたら GC を行う。
constexpr double kExecuteGcHashRate = 0.5;
static_assert(kExecuteGcHashRate > 0 && kExecuteGcHashRate < 1.0,
              "kExecuteGcHashRate must be greater than 0 and less than 1");
/// GC をする Hashfull のしきい値
constexpr int kExecuteGcHashfullThreshold = std::max(static_cast<int>(1000 * kExecuteGcHashRate), 1);

namespace detail {
/// TSUME fork: 置換表を読む仕事の上限。探索局面数 1 あたり平均 kProbeStepsPerNode 歩（と最初の kProbeStepsFloor 歩）を
/// 越えたら、局面数の予算が残っていても止める（予算切れと同じく unknown）。ふつうの探索は 1 局面あたり 10 歩ほどで、
/// 同じ盤面の持ち駒違いが何百もある盤面がつながった表では 1 局面あたり数千歩になり、20M 局面に何時間もかかった
/// （2026-12-03 の再判定の hang）。1 スレッドなら歩数は決まるので、答えは決定的なまま
/// 既定値。tsume-batch の引数 probefloor= / probepernode= が問いのまとめの間だけ変える（試験で上限を小さくするため）
constexpr std::uint64_t kProbeStepsPerNode = 256;
constexpr std::uint64_t kProbeStepsFloor = 256ULL * 1'000'000;
inline std::uint64_t g_probe_steps_per_node = kProbeStepsPerNode;
inline std::uint64_t g_probe_steps_floor = kProbeStepsFloor;

/// floor + per_node * nodes（std::uint64_t の最大で飽和する）
constexpr std::uint64_t ProbeStepsThreshold(std::uint64_t floor, std::uint64_t per_node, std::uint64_t nodes) noexcept {
  constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
  if (per_node != 0 && nodes > (kMax - floor) / per_node) {
    return kMax;
  }
  return floor + per_node * nodes;
}
/// HashfullCheck をスキップする回数の割合
constexpr std::uint32_t kHashfullCheeckSkipRatio = 4096;
/// HashfullCheck の周期を計算する
constexpr std::uint64_t HashfullCheckInterval(std::uint64_t capacity) noexcept {
  return static_cast<std::uint64_t>(static_cast<double>(capacity) * (1.0 - kExecuteGcHashRate));
}
}  // namespace detail

/// TSUME fork（2026-12-06、threads=N の主線）: このスレッドの探索の、自分の局面数での上限（UINT64_MAX なら無し）。
/// 手順の組み立て（RuleF1Solve）の近道が KomoringHeights の探索 1 回を小さく抑えるのに使う。共有の上限
/// （SetMoveLimit）を動かすと、ほかのスレッドの探索まで止まり、スレッド 0 以外では効かないため
inline thread_local std::uint64_t tl_local_move_limit = std::numeric_limits<std::uint64_t>::max();

/// スレッド 0 以外が共有の上限を確かめる間隔の数え
inline thread_local std::uint32_t tl_limit_tick = 0;

/// このスレッドが進めた局面の数（Position::do_move が数える Thread::nodes）
inline std::uint64_t OwnMoveCount() {
  return Threads[tl_thread_id]->nodes.load(std::memory_order_relaxed);
}

/// tl_local_move_limit を、いまの自分の局面数 + nodes にする（抜けるときに戻す）
class LocalMoveLimit {
 public:
  explicit LocalMoveLimit(std::uint64_t nodes) : saved_{tl_local_move_limit} {
    const auto now = OwnMoveCount();
    const auto max = std::numeric_limits<std::uint64_t>::max();
    tl_local_move_limit = nodes > max - now ? max : now + nodes;
  }
  ~LocalMoveLimit() { tl_local_move_limit = saved_; }
  LocalMoveLimit(const LocalMoveLimit&) = delete;
  LocalMoveLimit& operator=(const LocalMoveLimit&) = delete;

 private:
  std::uint64_t saved_;
};

/**
 * @brief 探索局面数を観測して nps を計算したり探索中断の判断をしたりするクラス。
 */
class SearchMonitor {
 public:
  /**
   * @brief 変数を初期化して探索を開始する。
   * @param tt_capacity 置換表のサイズ
   * @param pv_interval PV出力の間隔[ms]
   * @param move_limit 探索局面数の上限
   */
  void NewSearch(std::uint64_t tt_capacity,
                 std::uint64_t pv_interval,
                 std::uint64_t move_limit,
                 bool exact_move_limit = false) {
    exact_move_limit_ = exact_move_limit;
    start_time_ = std::chrono::steady_clock::now();
    max_depth_ = 0;

    tp_hist_.Clear();
    mc_hist_.Clear();
    hist_idx_ = 0;

    move_limit_ = move_limit;
    if (Search::Limits.mate > 0) {
      time_limit_ = Search::Limits.mate;
    } else if (Search::Limits.movetime > 0) {
      time_limit_ = Search::Limits.movetime;
    } else {
      time_limit_ = std::numeric_limits<TimePoint>::max();
    }

    hashfull_check_interval_ = detail::HashfullCheckInterval(tt_capacity);
    ResetNextHashfullCheck();

    print_alarm_.Start(pv_interval);
    stop_check_.Start(100);
    stop_.store(false, std::memory_order_release);
    helpers_stop_.store(false, std::memory_order_release);
    probe_capped_ = false;
    line_probe_capped_ = false;
    StartProbePhase();
    line_phase_ = false;
  }

  /**
   * @brief TSUME fork: 置換表を読む仕事の上限を数え直す（NewSearch と、探索のあとの手順の組み立て RuleF1Solve の始め）。
   *
   * 手順の組み立て（F1、pv=canonical）は局面数の予算を新しく持つ（探索で予算を使い切っていても）。仕事の上限も同じく
   * 新しくする。止まった印（ProbeCapped）はこの問いの間は消さない
   */
  void StartProbePhase() {
    probe_base_ = tl_probe_steps;
    probe_node_base_ = MoveCount();
    phase_capped_ = false;
    line_phase_ = true;
  }

  /// TSUME fork: 手順の組み立て（StartProbePhase から）で上限を越えたことがあるか（tsume-batch の pvProbeCap）
  bool LineProbeCapped() const { return line_probe_capped_; }

  /**
   * @brief 深さ `depth` の局面に訪れたことを報告する
   * @param depth 深さ
   */
  void Visit(Depth depth) {
    const auto curr_max_depth = max_depth_.load(std::memory_order_relaxed);
    if (depth > curr_max_depth) {
      max_depth_.store(depth, std::memory_order_relaxed);
    }
  }

  /**
   * @brief 現在の探索情報を `UsiInfo` に詰めて返す。
   * @return 現在の探索情報
   */
  UsiInfo GetInfo() const {
    const auto curr_time = std::chrono::steady_clock::now();
    const auto time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(curr_time - start_time_).count();

    const auto move_count = MoveCount();
    std::uint64_t nps = 0;
    if (hist_idx_ >= kHistLen) {
      const auto tp = tp_hist_[hist_idx_];
      const auto mc = mc_hist_[hist_idx_];
      const auto tp_diff = std::chrono::duration_cast<std::chrono::milliseconds>(curr_time - tp).count();
      nps = (move_count - mc) * 1000ULL / tp_diff;
    } else {
      if (time_ms > 0) {
        nps = move_count * 1000ULL / time_ms;
      }
    }

    UsiInfo output;
    output.Set(UsiInfoKey::kSelDepth, max_depth_.load(std::memory_order_relaxed));
    output.Set(UsiInfoKey::kTime, time_ms);
    output.Set(UsiInfoKey::kNodes, move_count);
    output.Set(UsiInfoKey::kNps, nps);

    return output;
  }

  /// 現在の探索局面数
  std::uint64_t MoveCount() const { return Threads.nodes_searched(); }
  /// 今すぐ置換表使用率をチェックすべきなら true
  bool ShouldCheckHashfull() {
    hashfull_check_skip_--;
    if (hashfull_check_skip_ > 0) {
      return false;
    }

    hashfull_check_skip_ = detail::kHashfullCheeckSkipRatio;
    return MoveCount() >= next_hashfull_check_;
  }

  /// 次回の置換表使用率チェックタイミングを更新する
  void ResetNextHashfullCheck() {
    hashfull_check_skip_ = detail::kHashfullCheeckSkipRatio;
    next_hashfull_check_ = MoveCount() + hashfull_check_interval_;
  }

  /// TSUME fork: 探索局面数の上限を張り直し、止まっていた印を消す（証明書の組み立ての補いの探索に使う）
  void SetMoveLimit(std::uint64_t move_limit) {
    move_limit_ = move_limit;
    stop_.store(false, std::memory_order_release);
  }

  /// TSUME fork: スレッド 0 以外の探索を止める / 止めるのをやめる（スレッド 0 の探索は止めない）。threads=N で、
  /// 探索のあとスレッド 0 が手順の組み立てに移るとき、ほかのスレッドを探索から呼び戻すのに使う
  void StopHelpers(bool stop) { helpers_stop_.store(stop, std::memory_order_release); }

  /// 今すぐ探索をやめるべきなら true
  bool ShouldStop() {
    const auto stop = stop_.load(std::memory_order_acquire);
    if (tl_thread_id != 0) {
      // 問いの局面数の上限（全スレッドの合計）は、ほかのスレッドも 64 回に 1 回確かめる（スレッド 0 が気づくのを待つと、
      // 手順の組み立ての手伝いの近道の探索が予算を越えて走る。Codex のレビュー 2026-12-06 の指摘 1）
      return stop || Threads.stop || helpers_stop_.load(std::memory_order_acquire) || LocalLimitHit() ||
             (exact_move_limit_ && (++tl_limit_tick & 63) == 0 && MoveCount() >= move_limit_);
    } else if (LocalLimitHit()) {
      // TSUME fork: このスレッドの局面数の上限（近道 1 回の上限）。stop_ には残さない
      return true;
    } else if (stop) {
      // tick 状態に関係なく stop_ なら終了。
      return true;
    } else if (exact_move_limit_) {
      // TSUME fork: 毎回ノード数を確かめる。時間では止めない（外からの stop だけは受ける）。
      if (MoveCount() >= move_limit_ || Threads.stop || ProbeCapHit()) {
        stop_.store(true, std::memory_order_release);
        return true;
      }
      return false;
    } else if (!stop_check_.Tick()) {
      return false;
    }

    // stop_ かどうか改めて判定し直す
    const auto elapsed = Time.elapsed_from_ponderhit();
    stop_.store(MoveCount() >= move_limit_ || elapsed >= time_limit_ || Threads.stop || ProbeCapHit(),
                std::memory_order_release);
    return stop_;
  }

  /// TSUME fork: この探索（NewSearch から）で、置換表を読む仕事の上限で止まったことがあるか（スレッド 0）
  bool ProbeCapped() const { return probe_capped_; }

  /**
   * @brief TSUME fork: 置換表を読んだ歩数が上限（floor + per_node * 局面数、StartProbePhase から）を越えたか（スレッド 0 だけが呼ぶ）
   *
   * 一度越えたら、次の StartProbePhase まで越えたまま（局面数の上限と同じく、あとで局面数が増えても戻らない）。
   * SetMoveLimit が止まった印 stop_ を消しても、ShouldStop はこれで止まり続ける
   */
  bool ProbeCapHit() {
    if (phase_capped_) {
      return true;
    }
    const std::uint64_t steps = tl_probe_steps - probe_base_;
    if (steps <= detail::g_probe_steps_floor) {
      return false;
    }
    const std::uint64_t nodes = MoveCount() - probe_node_base_;
    if (steps > detail::ProbeStepsThreshold(detail::g_probe_steps_floor, detail::g_probe_steps_per_node, nodes)) {
      phase_capped_ = true;
      probe_capped_ = true;
      line_probe_capped_ = line_probe_capped_ || line_phase_;
    }
    return phase_capped_;
  }

  /// 今すぐ評価値を出力すべきかどうか。定期的に呼び出す必要がある。
  bool ShouldPrint() {
    if (!print_alarm_.Tick()) {
      return false;
    }
    // print のタイミングで nps も更新しておく
    tp_hist_[hist_idx_] = std::chrono::steady_clock::now();
    mc_hist_[hist_idx_] = MoveCount();
    hist_idx_++;

    return true;
  }

 private:
  /// nps の計算のために保持する探索局面数の履歴数
  static constexpr inline std::size_t kHistLen = 16;

  std::chrono::steady_clock::time_point start_time_;  ///< 探索開始時刻

  CircularArray<std::chrono::steady_clock::time_point, kHistLen> tp_hist_;  ///< mc_hist_ を観測した時刻
  CircularArray<std::uint64_t, kHistLen> mc_hist_;                          ///< 各時点での探索局面数
  std::size_t hist_idx_;  ///< `tp_hist_` と `mc_hist_` の現在の添字

  std::uint64_t move_limit_;               ///< 探索局面数の上限
  bool exact_move_limit_{false};           ///< 探索局面数の上限を毎回確かめるか（TSUME fork）
  TimePoint time_limit_;                   ///< 探索の時間制限[ms]
  std::uint64_t hashfull_check_interval_;  ///< 置換表使用率をチェックする周期[探索局面数]
  std::uint32_t hashfull_check_skip_;      ///< next_hashfull_check_ のチェックをスキップする回数
  std::uint64_t next_hashfull_check_;  ///< 次に置換表使用率をチェックするタイミング[探索局面数]

  PeriodicAlarm print_alarm_;  ///< PV出力用のタイマー
  PeriodicAlarm stop_check_;   ///< 探索停止判断用のタイマー

  std::uint64_t probe_base_{0};       ///< TSUME fork: StartProbePhase のときの tl_probe_steps（スレッド 0）
  std::uint64_t probe_node_base_{0};  ///< TSUME fork: StartProbePhase のときの探索局面数
  bool phase_capped_{false};          ///< TSUME fork: この段（StartProbePhase から）で上限を越えた（越えたまま）
  bool probe_capped_{false};          ///< TSUME fork: この問い（NewSearch から）で上限を越えたことがある
  bool line_phase_{false};            ///< TSUME fork: 今は手順の組み立て（RuleF1Solve）の段か
  bool line_probe_capped_{false};     ///< TSUME fork: 手順の組み立ての段で上限を越えたことがある
  static bool LocalLimitHit() {
    return tl_local_move_limit != std::numeric_limits<std::uint64_t>::max() && OwnMoveCount() >= tl_local_move_limit;
  }

  alignas(64) std::atomic<bool> stop_;  ///< 探索中止状態かどうか
  std::atomic<bool> helpers_stop_{false};  ///< TSUME fork: スレッド 0 以外の探索を止める（StopHelpers）
  std::atomic<Depth> max_depth_;        ///< 最大探索深さ
};
}  // namespace komori

#endif  // KOMORI_SEARCH_MONITOR_HPP_

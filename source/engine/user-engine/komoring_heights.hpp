/**
 * @file komoring_heights.hpp
 */
#ifndef KOMORI_KOMORING_HEIGHTS_HPP_
#define KOMORI_KOMORING_HEIGHTS_HPP_

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <vector>

#include "rule_f1.hpp"
#include "solution_graph.hpp"
#include "engine_option.hpp"
#include "expansion_stack.hpp"
#include "pv_list.hpp"
#include "score.hpp"
#include "search_monitor.hpp"
#include "search_result.hpp"
#include "transposition_table.hpp"
#include "usi_info.hpp"

namespace komori {
/// TSUME fork: rulef=1 の oracle の表の上限を USI_Hash[MB] から決める
rule_f1::Oracle::Caps RuleF1Caps(std::uint64_t hash_mb);

/// TSUME fork: 探索が深さ kDepthMax で打ち切ったか（打ち切りは千日手と同じ不詰の扱いになる）。探索の前に false に戻す
inline std::atomic<bool> g_depth_cutoff{false};

/**
 * @brief 詰将棋探索の本体
 */
class KomoringHeights {
 public:
  /// Default constructor(default)
  KomoringHeights() = default;
  /// Copy constructor(delete)
  KomoringHeights(const KomoringHeights&) = delete;
  /// Move constructor(delete)
  KomoringHeights(KomoringHeights&&) = delete;
  /// Copy assign operator(delete)
  KomoringHeights& operator=(const KomoringHeights&) = delete;
  /// Move assign operator(delete)
  KomoringHeights& operator=(KomoringHeights&&) = delete;
  /// Destructor(default)
  ~KomoringHeights() = default;

  /**
   * @brief エンジンを初期化する
   * @param option 探索オプション
   * @param num_threads スレッド数
   */
  void Init(const EngineOption& option, std::uint32_t num_threads);
  /// 置換表の内容をすべて削除する。ベンチマーク用。
  void Clear();
  /// TSUME fork: Clear() で使い始めたエントリだけを消す（1 スレッドのときだけ使うこと）
  void SetUsedEntryLog(bool enable) { tt_.SetUsedEntryLog(enable); }
  /// TSUME fork: 置換表を作り直さずに探索オプションだけを差し替える（まとめ流しで問いごとの予算を変える）
  void SetOption(const EngineOption& option) { option_ = option; }

  /**
   * @brief 詰み手順を取得する
   * @pre Search() の戻り値が `NodeState::kProven`
   * @return 詰み手順
   */
  const std::vector<Move>& BestMoves() const { return best_moves_; }
  /// TSUME fork: 直前の探索が最短手数を確かめ終えたか（PostSearchLevel=MinLength で、予算切れでないとき）
  bool MinLengthCertified() const { return min_length_certified_; }
  /// TSUME fork: 直前の探索が置換表を読む仕事の上限（search_monitor.hpp の kProbeStepsPerNode）で止まったか
  bool ProbeCapped() const { return monitor_.ProbeCapped(); }
  /// TSUME fork: そのうち、探索のあとの手順の組み立て（F1、pv=canonical の RuleF1Solve）で止まったか
  bool LineProbeCapped() const { return monitor_.LineProbeCapped(); }
  /// TSUME fork: 最後の探索で示した詰みの手数の上限（SearchResult::Len()。詰みを示していなければ -1）。
  /// BestMoves() は手順の復元なので、玉方が最長でない応手を選ぶとこれより短いことがある
  int ProvenLen() const { return proven_len_; }

  /**
   * @brief Search() の準備を行う。探索開始直前に main_thread から呼び出すこと。
   * @param n 現局面
   * @param is_root_or_node `n` が OR node かどうか
   * @pre メインスレッドから呼び出すこと
   */
  void NewSearch(const Position& n, bool is_root_or_node);

  /**
   * @brief 詰め探索を行う。（探索本体）
   * @param n 現局面
   * @param is_root_or_node `n` が OR node かどうか
   * @return 探索結果
   */
  NodeState Search(const Position& n, bool is_root_or_node);

  /**
   * @brief TSUME fork: 規約 F（F1 + F2、rulef=1）での詰み手数と主線、または pv=canonical の主線（rule_f1.hpp、docs/rules.md "Designated main line"）。Search() の直後に、同じスレッドから呼ぶ。
   * @param n 現局面（Search() と同じ根）
   * @param is_root_or_node `n` が OR node かどうか
   * @param upper この手数以内の詰みを調べる（F2 の詰み手数、または maxlen）
   * @param extra_nodes oracle の局面と、近道に使う KomoringHeights の有界探索のノードの合計の上限（0 は上限なし）
   * @param nodes_out 使ったノード数（KomoringHeights の数え方）
   * @param f1 規約 F の F1 を使うか（false: pv=canonical の主線を、MovePicker の応手のまま rulef=0 / 2 で作る）
   * @param len_known upper が最短の手数と分かっている（手数を探さず、主線だけ作る）
   * @param nomate_first f1 のとき、先に根が F2 で手数によらず詰まないかを小さな予算で確かめる（F2 の探索が根を詰ませ
   * なかった有界の問い。詰まなければ status を kNo にして返す）
   * @param graph null でなければ、主線が作れたあと、同じ oracle で TSUME の解のグラフ（solution_graph.hpp）を作る。予算は
   * もう一度 extra_nodes。そのノード数は graph->nodes に入り、nodes_out には入らない
   */
  rule_f1::Result RuleF1Solve(const Position& n,
                              bool is_root_or_node,
                              int upper,
                              std::uint64_t extra_nodes,
                              std::uint64_t& nodes_out,
                              bool f1 = true,
                              bool len_known = false,
                              bool nomate_first = false,
                              rule_f1::GraphRequest* graph = nullptr);

  /**
   * @brief TSUME fork（2026-12-06）: threads=N で、スレッド 0 以外が探索を終えたあとに待つ場所
   * @param root そのスレッドの根の局面（スレッド 0 の根と同じ局面の、そのスレッドの写し）
   *
   * スレッド 0 が手順の組み立て（RuleF1Solve）を手伝わせるあいだ、その仕事をする。EndPostSearch() で戻る。
   */
  void HelperLoop(Position& root);
  /// TSUME fork: スレッド 0 が探索のあとに呼ぶ。ほかのスレッドの探索を止め、全員が HelperLoop に来るまで待つ
  void BeginPostSearch();
  /// TSUME fork: スレッド 0 が Thread::search を抜ける前に必ず呼ぶ。HelperLoop で待つスレッドを帰す
  void EndPostSearch();

 private:
  /// TSUME fork: HelperLoop のスレッドに job を配り、スレッド 0 が main() を終えたら止めて、全員が抜けるまで待つ
  void RunWithHelpers(const std::function<void(Position&)>& job, const std::function<void()>& main);
  /// 手伝いのスレッドを止め、全員が仕事を抜けるまで待つ（RunWithHelpers の main の中からも呼べる。何度でもよい）
  void WaitHelpers();

  /**
   * @brief 詰み手順を探す
   * @param n 現局面
   * @return 探索結果と詰み手数
   *
   * `SearchEntry()` や `SearchImpl()` のような df-pn 探索では「詰みかどうか」の探索は得意だが
   * 「最短の詰み手順かどうか」の判定は難しい。この関数では、詰み手数を変えながら `SearchEntry()` を
   * 呼ぶことで局面 `n` の詰み手数の区間を狭めていくことが目的の関数である。
   */
  std::pair<NodeState, MateLen> SearchMainLoop(Node& n);

  /**
   * @brief `n` が `len` 手以下で詰むかを探索する
   * @param n 現局面
   * @param len 詰み手数
   * @return 探索結果
   *
   * `SearchImpl()` による再帰探索のエントリポイント。しきい値をいい感じに変化させることで探索の途中経過を
   * 標準出力に出しながら探索を進めることができる。
   */
  SearchResult SearchEntry(Node& n, MateLen len);

  /**
   * @brief 詰め探索の本体。root node専用の `SearchImpl()`。
   * @param n 現局面（root node）
   * @param thpn pn のしきい値
   * @param thdn dn のしきい値
   * @param len  残り手数
   * @return 探索結果
   */
  SearchResult SearchImplForRoot(Node& n, PnDn thpn, PnDn thdn, MateLen len);

  /**
   * @brief 詰め探索の本体。（再帰関数）
   * @param n 現局面
   * @param thpn pn のしきい値
   * @param thdn dn のしきい値
   * @param len  残り手数
   * @param inc_flag TCA の探索延長フラグ
   * @return 探索結果
   */
  SearchResult SearchImpl(Node& n, PnDn thpn, PnDn thdn, MateLen len, std::uint32_t& inc_flag);

  /**
   * @brief 現時点の探索結果から詰め手順を取得する
   * @param n 現局面
   * @param len 詰み手数の上限値
   * @param exact 正確に len 手詰を取得するか（default: false）
   * @return 詰み手順
   * @pre メインスレッドから呼び出すこと
   */
  /// TSUME fork: complete が null でなければ、手順が詰み（玉方の手番で応手が無い局面）で終わったかを書く
  std::vector<Move> GetMatePath(Node& n, MateLen len, bool exact = false, bool* complete = nullptr);

  /// TSUME fork: 局面 `n` を `len` 手以内の詰みかどうか、置換表の上で有界に探索する（RuleF1Solve の近道）
  SearchResult ProveWithin(Node& n, MateLen len);

  /**
   * @brief OR node `n` における len 手以下詰めの最善手とそのときの詰み手数を取得する
   * @param n 現局面
   * @param len 詰み手数の上限値
   * @param exact 正確に len 手詰を取得するか
   * @return 最善手とそのときの詰み手数
   */
  std::pair<Move, MateLen> GetBestMoveOrNode(Node& n, MateLen len, bool exact);
  /**
   * @brief AND node `n` における len 手以下詰めの最善手とそのときの詰み手数を取得する
   * @param n 現局面
   * @param len 詰み手数の上限値
   * @param exact 正確に len 手詰を取得するか
   * @return 最善手とそのときの詰み手数
   */
  std::pair<Move, MateLen> GetBestMoveAndNode(Node& n, MateLen len, bool exact);

  /**
   * @brief `move` に対する PV を構成して `pv_list_` を更新する
   * @param n       現局面
   * @param move    PV に追加する手
   * @param result  探索結果
   *
   * `move` が詰みのとき、詰みに至るまでの手順を1つ `pv_list_` へ登録する。このとき、`result.Len()` に書かれた
   * 手数以下の詰み手順が登録されることは保証されているが、厳密に `result.Len()` 手詰みであることは保証されない。
   *
   * `move` が（余詰探索関係なく）不詰のとき、`n` が OR node であれば `move` 直後に詰みを逃れる応手を PV へ追加して
   * 結果を登録する。
   */
  void UpdateFinalPv(Node& n, Move move, const SearchResult& result);

  /// 現在の探索情報を取得する
  /// @pre メインスレッドから呼び出すこと
  UsiInfo CurrentInfo() const;

  /**
   * @brief 探索情報を出力する
   * @param n 現局面
   * @pre メインスレッドから呼び出すこと
   */
  void Print(const Node& n);

  tt::TranspositionTable tt_;         ///< 置換表
  bool min_length_certified_{false};  ///< TSUME fork: MinLengthCertified() の値
  int proven_len_{-1};                ///< TSUME fork: ProvenLen() の値
  std::uint64_t tt_rule_tag_{0};      ///< 置換表の中身を作った規則の印（規約 F2、打ち歩詰め）。変わったら表を消す
  Hand tt_material_{HAND_ZERO};
  Color tt_attacker_{BLACK};
  EngineOption option_;               ///< エンジンオプション
  bool pv_search_{false};             ///< 現在PV探索中かどうか

  SearchMonitor monitor_;  ///< 探索モニター

  std::vector<Move> best_moves_;                 ///< 詰み手順
  std::deque<ExpansionStack> expansion_list_{};  ///< 局面展開のための一時領域
  Score score_{};  ///< 現在の探索評価値。余詰探索中に CurrentInfo() で取得できるようにここにおいておく

  PvList pv_list_;  ///< 各手に対する PV の一覧

  /// TSUME fork: threads=N の手伝い（HelperLoop）の状態
  std::mutex helper_mu_;
  std::condition_variable helper_cv_;
  std::uint32_t helpers_parked_{0};      ///< HelperLoop に来ているスレッドの数
  std::uint64_t helper_gen_{0};          ///< 配った仕事の番号
  std::uint32_t helpers_done_{0};        ///< いまの仕事を終えたスレッドの数
  bool helpers_released_{false};         ///< EndPostSearch で帰した
  std::function<void(Position&)> helper_job_;
};
}  // namespace komori

#endif  // KOMORI_KOMORING_HEIGHTS_HPP_

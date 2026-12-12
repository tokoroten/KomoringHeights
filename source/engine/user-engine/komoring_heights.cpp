#include "komoring_heights.hpp"

#include <algorithm>
#include <limits>
#include <string>

#include "../../usi.h"
#include "mate_len.hpp"
#include "search_result.hpp"
#include "typedefs.hpp"

namespace komori {
namespace {
/// GC で削除するエントリの割合
constexpr double kGcRemovalRatio = 0.5;
static_assert(kGcRemovalRatio > 0 && kGcRemovalRatio < 1.0, "kGcRemovalRatio must be greater than 0 and less than 1");

// 反復深化のしきい値を適当に伸ばす
std::pair<PnDn, PnDn> NextPnDnThresholds(PnDn pn, PnDn dn, PnDn curr_thpn, PnDn curr_thdn) {
  const auto thpn = static_cast<PnDn>(static_cast<double>(pn) * (1.7 + 0.3 * tl_thread_id)) + 1;
  const auto thdn = static_cast<PnDn>(static_cast<double>(dn) * (1.7 + 0.3 * tl_thread_id)) + 1;

  return std::make_pair(ClampPnDn(curr_thpn, thpn, kInfinitePnDn), ClampPnDn(curr_thdn, thdn, kInfinitePnDn));
}

/**
 * @brief AND node `n` において、詰みを逃れる手を1つ任意に選んで返す
 * @param tt  置換表
 * @param n   現局面（AND node）
 * @return `n` において詰みを逃れる手（あれば）
 */
std::optional<Move> GetEvasion(tt::TranspositionTable& tt, Node& n) {
  for (const auto move : MovePicker{n}) {
    const auto query = tt.BuildChildQuery(n, move);
    bool does_have_old_child = false;
    const auto result =
        query.LookUp(does_have_old_child, kDepthMaxMateLen, [&n, &move = move]() { return InitialPnDn(n, move.move); });
    if (result.Dn() == 0) {
      return {move};
    }
  }

  return std::nullopt;
}

std::pair<Move, MateLen> LookUpBestMove(tt::TranspositionTable& tt, Node& n, MateLen len) {
  Move best_move = MOVE_NONE;
  MateLen best_len = n.IsOrNode() ? kDepthMaxMateLen : kZeroMateLen;
  MateLen best_disproven_len = kZeroMateLen;
  for (const auto move : MovePicker{n}) {
    const auto query = tt.BuildChildQuery(n, move.move);
    const auto [disproven_len, proven_len] = query.FinalRange();
    if (n.IsOrNode() && proven_len < best_len) {
      best_move = move.move;
      best_len = proven_len;
      best_disproven_len = disproven_len;
    } else if (!n.IsOrNode()) {
      if (proven_len > best_len || (proven_len == best_len && best_disproven_len < disproven_len)) {
        best_move = move.move;
        best_len = proven_len;
        best_disproven_len = disproven_len;
      }
    }
  }

  if (len - 1 < best_len) {
    best_move = MOVE_NONE;
  }

  return {best_move, best_len};
}

std::pair<Move, MateLen> LookUpBestMoveOrNode(tt::TranspositionTable& tt, Node& n) {
  Move best_move = MOVE_NONE;
  MateLen best_proven_len = kDepthMaxPlus1MateLen;
  MateLen best_disproven_len = kMinus1MateLen;
  for (const auto move : MovePicker{n}) {
    const auto query = tt.BuildChildQuery(n, move.move);
    const auto [disproven_len, proven_len] = query.FinalRange();
    if (proven_len < best_proven_len || (proven_len == best_proven_len && disproven_len > best_disproven_len)) {
      best_move = move.move;
      best_proven_len = proven_len;
      best_disproven_len = disproven_len;
    }
  }

  return {best_move, best_proven_len};
}

std::pair<Move, MateLen> LookUpBestMoveAndNode(tt::TranspositionTable& tt, Node& n) {
  Move best_move = MOVE_NONE;
  MateLen best_proven_len = kMinus1MateLen;
  MateLen best_disproven_len = kDepthMaxPlus1MateLen;
  for (const auto move : MovePicker{n}) {
    const auto query = tt.BuildChildQuery(n, move.move);
    const auto [disproven_len, proven_len] = query.FinalRange();
    if (proven_len > best_proven_len || (proven_len == best_proven_len && disproven_len < best_disproven_len)) {
      best_move = move.move;
      best_proven_len = proven_len;
      best_disproven_len = disproven_len;
    }
  }

  return {best_move, best_proven_len};
}

std::pair<Move, MateLen> LookUpMaxDisprovenAndNode(tt::TranspositionTable& tt, Node& n) {
  Move best_move = MOVE_NONE;
  MateLen best_proven_len = kDepthMaxPlus1MateLen;
  MateLen best_disproven_len = kMinus1MateLen;
  for (const auto move : MovePicker{n}) {
    const auto query = tt.BuildChildQuery(n, move.move);
    const auto [disproven_len, proven_len] = query.FinalRange();
    if (disproven_len > best_disproven_len || (disproven_len == best_disproven_len && proven_len < best_proven_len)) {
      best_move = move.move;
      best_proven_len = proven_len;
      best_disproven_len = disproven_len;
    }
  }

  return {best_move, best_proven_len};
}
/// 探索結果を変える規則の印（置換表ファイルの印と、規則が変わったときの表の消去に使う）
/// TSUME fork: 規約 F2（g_rule_f2、tsume-batch の rulef=1 / 2）が 2、打ち歩詰めを合法とする規則（g_pawn_drop_mate_legal、
/// ufz=allow）が 4。tsume-batch は問いごとに規則を変えるので、いま探索が使う規則から作る
std::uint64_t RuleTag() {
  return (g_rule_f2.load(std::memory_order_relaxed) ? 2 : 0) | (g_pawn_drop_mate_legal ? 4 : 0);
}
}  // namespace

void KomoringHeights::Init(const EngineOption& option, std::uint32_t num_threads) {
  option_ = option;
  tt_.Resize(option_.hash_mb);
  if (tt_rule_tag_ != RuleTag()) {
    // 無駄合の扱いが変わると、以前の探索結果は使えない
    tt_.Clear();
    tt_rule_tag_ = RuleTag();
  }
  expansion_list_.resize(num_threads);
  expansion_list_.shrink_to_fit();

#if defined(USE_TT_SAVE_AND_LOAD)
  const auto& tt_read_path = option_.tt_read_path;
  if (!tt_read_path.empty()) {
    std::ifstream ifs(tt_read_path, std::ios::binary);
    if (ifs) {
      sync_cout << "info string load_path: " << tt_read_path << sync_endl;
      if (!tt_.Load(ifs, RuleTag())) {
        // 印の無い古い形式か、無駄合の扱い（rulef）や打ち歩詰めの扱い（ufz）が違う表は使わない
        sync_cout << "info string error: ignored " << tt_read_path << " (old format or saved under other rules)"
                  << sync_endl;
      }
    }
  }
#endif  // defined(USE_TT_SAVE_AND_LOAD)
}

void KomoringHeights::Clear() {
  tt_.Clear();
}

void KomoringHeights::NewSearch(const Position& n, bool is_root_or_node) {
  auto& nn = const_cast<Position&>(n);
  const Node node{nn, is_root_or_node};

  // TSUME fork: 表を作ったときと規則が違えば（tsume-batch のあとの go mate など）、表を消す
  // TT keys omit the defending hand and the attacker's color. They are
  // implicit only within a search tree with a fixed material inventory.
  auto material = CollectHand(n);
  for (Square sq = SQ_ZERO; sq < SQ_NB; ++sq) {
    const auto pt = raw_type_of(n.piece_on(sq));
    if (pt != NO_PIECE_TYPE) add_hand(material, pt);  // excludes kings
  }
  if (tt_rule_tag_ != RuleTag() || tt_material_ != material || tt_attacker_ != node.OrColor()) {
    tt_.Clear();
    tt_rule_tag_ = RuleTag();
    tt_material_ = material;
    tt_attacker_ = node.OrColor();
  }
  tt_.NewSearch();
  {
    // TSUME fork: 前の探索の手伝いの状態を戻す（どのスレッドもまだ探索を始めていない）
    std::lock_guard<std::mutex> lock(helper_mu_);
    helpers_parked_ = 0;
    helpers_done_ = 0;
    helpers_released_ = false;
    helper_job_ = nullptr;
  }
  monitor_.NewSearch(tt_.Capacity(), option_.pv_interval, option_.nodes_limit, option_.exact_nodes_limit);
  best_moves_.clear();
  score_ = Score{};
  pv_list_.NewSearch(node);

  if (tt_.Hashfull() >= kExecuteGcHashfullThreshold) {
    tt_.CollectGarbage(kGcRemovalRatio);
  }
}

NodeState KomoringHeights::Search(const Position& n, bool is_root_or_node) {
  auto& nn = const_cast<Position&>(n);
  Node node{nn, is_root_or_node};

  auto [state, len] = SearchMainLoop(node);

#if defined(USE_TT_SAVE_AND_LOAD)
  const auto tt_write_path = option_.tt_write_path;
  if (!tt_write_path.empty()) {
    std::ofstream ofs(tt_write_path, std::ios::binary);
    if (ofs) {
      sync_cout << "info string save_path: " << tt_write_path << sync_endl;
      tt_.Save(ofs, RuleTag());
    }
  }
#endif  // defined(USE_TT_SAVE_AND_LOAD)

  if (tl_thread_id == 0 && state == NodeState::kProven) {
    if (best_moves_.size() % 2 != static_cast<int>(is_root_or_node)) {
      sync_cout << "info string Failed to detect PV" << sync_endl;
    }
  }

  return state;
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
std::pair<NodeState, MateLen> KomoringHeights::SearchMainLoop(Node& n) {
  NodeState node_state = NodeState::kUnknown;
  auto len{kDepthMaxMateLen};
  // TSUME fork: 根からの手数の上限（maxlen）。上限の中に詰みが無ければ、答えは「上限の中では詰まない」
  if (option_.root_max_len >= 0 && option_.root_max_len < kDepthMax) {
    len = MateLen{static_cast<std::uint32_t>(option_.root_max_len)};
  }
  // TSUME fork: 一度でも詰みを示したか（上限なしなら len != kDepthMaxMateLen と同じ）
  bool proved_once = false;
  // TSUME fork: 最短手数を確かめ終えたか（MinLength で、予算切れでなく、短い詰みの不詰を示して終えたとき）
  if (tl_thread_id == 0) {
    min_length_certified_ = false;
    proven_len_ = -1;
  }

  for (Depth i = 0; i < kDepthMax; ++i) {
    const auto result = SearchEntry(n, len);
    if (monitor_.ShouldStop()) {
      break;
    }

    Score old_score{};
    if (tl_thread_id == 0) {
      old_score = score_;
      score_ = Score::Make(option_.score_method, result, n.IsRootOrNode());
    }
    // TSUME fork: score_ などを読むので、スレッド 0 だけが作る（ほかのスレッドは使わない）
    const auto info = tl_thread_id == 0 ? CurrentInfo() : UsiInfo{};

    if (result.Pn() == 0) {
      node_state = NodeState::kProven;
      proved_once = true;

      // len 以下の手数の詰みが帰ってくるはず
      KOMORI_PRECONDITION(result.Len().Len() <= len.Len());
      if (tl_thread_id == 0) {
        proven_len_ = static_cast<int>(std::min<std::uint32_t>(result.Len().Len(), static_cast<std::uint32_t>(kDepthMax)));
        best_moves_ = pv_list_.BestMoves();
        if (!option_.silent) {
          sync_cout << CurrentInfo() << "# " << OrdinalNumber(i + 1) << " result: mate in " << best_moves_.size()
                    << "(upper_bound:" << result.Len() << ")" << sync_endl;
          Print(n);
        }

        if (option_.post_search_level == PostSearchLevel::kNone ||
            (option_.post_search_level == PostSearchLevel::kUpperBound && best_moves_.size() == result.Len().Len())) {
          break;
        }
      }

      if (result.Len().Len() <= 1) {
        if (tl_thread_id == 0) {
          min_length_certified_ = true;
        }
        break;
      }

      // 余詰探索に突入する
      len = result.Len() - 2;
    } else {
      if (tl_thread_id == 0 && result.Dn() == 0 && result.Len() < len) {
        sync_cout << info << "Failed to detect PV" << sync_endl;
      }

      if (proved_once) {
        len = len + 2;
        if (tl_thread_id == 0) {
          // TSUME fork: 手順の復元が予算切れで途中で切れたら（詰みで終わらなければ）、前の詰み手順を残す。
          // 途中までの手順で置き換えると、完全な手順が失われ、手順の終わり（打ち歩で終わるか）も誤る
          bool complete = false;
          auto path = GetMatePath(n, len, true, &complete);
          if (complete) {
            best_moves_ = std::move(path);
            const auto final_result = SearchResult::MakeFinal<true>(n.OrHand(), len - 1, result.Amount());
            pv_list_.Update(best_moves_[0], final_result, 0, best_moves_);
          }
          score_ = old_score;
        }
        // 短い詰みが無いことを示して終えた（予算切れの break は上で抜けている）
        if (tl_thread_id == 0) {
          min_length_certified_ = result.Dn() == 0;
        }
      } else {
        node_state = result.GetNodeState();
      }

      if (tl_thread_id == 0 && !option_.silent) {
        sync_cout << info << "# " << OrdinalNumber(i + 1) << " result: " << result << sync_endl;
        Print(n);
      }
      break;
    }
  }

  return {node_state, len};
}

SearchResult KomoringHeights::SearchEntry(Node& n, MateLen len) {
  SearchResult result{};
  bool searched = false;
  PnDn thpn = (len == kDepthMaxMateLen) ? tl_thread_id : kInfinitePnDn;
  PnDn thdn = (len == kDepthMaxMateLen) ? tl_thread_id : kInfinitePnDn;

  expansion_list_[tl_thread_id].Emplace(tt_, n, len, true, BitSet64::Full(), option_.multi_pv);
  if (tl_thread_id == 0 && n.GetDepth() == 0) {
    for (const auto& [move, result] : expansion_list_[0].Root().GetAllResults()) {
      if (!result.IsFinal()) {
        continue;
      }

      // Final な手を見つけたとき、pv_list_ へその手順を記録しておく
      UpdateFinalPv(n, move, result);
    }
  }
  while (!monitor_.ShouldStop() && thpn <= kInfinitePnDn && thdn <= kInfinitePnDn) {
    searched = true;
    if (n.GetDepth() == 0) {
      result = SearchImplForRoot(n, thpn, thdn, len);
    } else {
      std::uint32_t inc_flag = 0;
      result = SearchImpl(n, thpn, thdn, len, inc_flag);
    }
    if (result.IsFinal() || monitor_.ShouldStop()) {
      break;
    }

    if (tl_thread_id == 0 && (result.Pn() >= kInfinitePnDn || result.Dn() >= kInfinitePnDn)) {
      auto info = CurrentInfo();
      sync_cout << info << "error: " << (result.Pn() >= kInfinitePnDn ? "pn" : "dn") << " overflow detected"
                << sync_endl;
      break;
    }

    std::tie(thpn, thdn) = NextPnDnThresholds(result.Pn(), result.Dn(), thpn, thdn);
  }

  if (!searched) {
    // TSUME fork: 一度も探索する前に打ち切られたとき、result は初期値（pn=0 に見える）のままなので、偽の詰みを
    // 置換表に書いたり返したりしないよう、展開を終えた局面の今の値にする
    result = expansion_list_[tl_thread_id].Current().CurrentResult(n);
  }
  auto query = tt_.BuildQuery(n);
  query.SetResult(result);
  expansion_list_[tl_thread_id].Pop();

  return result;
}

SearchResult KomoringHeights::SearchImplForRoot(Node& n, PnDn thpn, PnDn thdn, MateLen len) {
  // 実装内容は SearchImpl() とほぼ同様なので詳しいロジックについてはそちらも参照。

  const auto orig_thpn = thpn;
  const auto orig_thdn = thdn;
  std::uint32_t inc_flag = 0;
  auto& local_expansion = expansion_list_[tl_thread_id].Current();

  if (tl_thread_id == 0 && monitor_.ShouldPrint()) {
    Print(n);
  }
  expansion_list_[tl_thread_id].EliminateDoubleCount(tt_, n);

  auto curr_result = local_expansion.CurrentResult(n);
  if (local_expansion.DoesHaveOldChild()) {
    inc_flag++;
    ExtendSearchThreshold(curr_result, thpn, thdn);
  }

  while (!monitor_.ShouldStop() && (curr_result.Pn() < thpn && curr_result.Dn() < thdn)) {
    const auto best_move = local_expansion.BestMove();
    const bool is_first_search = local_expansion.FrontIsFirstVisit();
    const BitSet64 sum_mask = local_expansion.FrontSumMask();
    const auto [child_thpn, child_thdn] = local_expansion.FrontPnDnThresholds(thpn, thdn);

    n.DoMove(best_move);
    auto& child_expansion = expansion_list_[tl_thread_id].Emplace(tt_, n, len - 1, is_first_search, sum_mask);

    SearchResult child_result;
    if (is_first_search) {
      child_result = child_expansion.CurrentResult(n);
      if (inc_flag > 0) {
        inc_flag--;
      }

      if (child_result.Pn() >= child_thpn || child_result.Dn() >= child_thdn) {
        goto CHILD_SEARCH_END;
      }
    }
    child_result = SearchImpl(n, child_thpn, child_thdn, len - 1, inc_flag);

  CHILD_SEARCH_END:
    expansion_list_[tl_thread_id].Pop();
    n.UndoMove();

    local_expansion.UpdateBestChild(child_result);
    curr_result = local_expansion.CurrentResult(n);

    if (tl_thread_id == 0 && n.GetDepth() == 0 && child_result.IsFinal()) {
      // Final な手を見つけたとき、pv_list_ へその手順を記録しておく
      UpdateFinalPv(n, best_move, child_result);
    }

    thpn = orig_thpn;
    thdn = orig_thdn;

    if (inc_flag > 0) {
      ExtendSearchThreshold(curr_result, thpn, thdn);
    }
  }

  return curr_result;
}

SearchResult KomoringHeights::SearchImpl(Node& n, PnDn thpn, PnDn thdn, MateLen len, std::uint32_t& inc_flag) {
  const PnDn orig_thpn = thpn;
  const PnDn orig_thdn = thdn;
  const std::uint32_t orig_inc_flag = inc_flag;

  auto& local_expansion = expansion_list_[tl_thread_id].Current();
  monitor_.Visit(n.GetDepth());
  if (tl_thread_id == 0 && monitor_.ShouldPrint()) {
    Print(n);
  }

  if (n.GetDepth() >= kDepthMax) {
    // TSUME fork: 深さの打ち切りは千日手扱い（不詰）になり、本当の不詰と区別できない。印を付け、まとめ流しは
    // 不詰を unknown にする
    g_depth_cutoff.store(true, std::memory_order_relaxed);
    return SearchResult::MakeRepetition(n.OrHand(), len, 1, 0);
  }

  expansion_list_[tl_thread_id].EliminateDoubleCount(tt_, n);

  // 必要があれば TCA による探索延長をしたいので、このタイミングで現局面の pn/dn を取得する。
  auto curr_result = local_expansion.CurrentResult(n);
  // Threshold Controlling Algorithm(TCA).
  // 浅い結果を参照している場合、無限ループになる可能性があるので少しだけ探索を延長する
  if (local_expansion.DoesHaveOldChild()) {
    inc_flag++;
  }

  if (inc_flag > 0) {
    ExtendSearchThreshold(curr_result, thpn, thdn);
  }

  if (tl_gc_thread && monitor_.ShouldCheckHashfull()) {
    if (tt_.Hashfull() >= kExecuteGcHashfullThreshold) {
      tt_.CollectGarbage(kGcRemovalRatio);
    }
    monitor_.ResetNextHashfullCheck();
  }

  while (!monitor_.ShouldStop() && (curr_result.Pn() < thpn && curr_result.Dn() < thdn)) {
    // local_expansion.BestMove() にしたがい子局面を展開する
    // （curr_result.Pn() > 0 && curr_result.Dn() > 0 なので、BestMove が必ず存在する）
    const auto best_move = local_expansion.BestMove();
    const bool is_first_search = local_expansion.FrontIsFirstVisit();
    const BitSet64 sum_mask = local_expansion.FrontSumMask();
    const auto [child_thpn, child_thdn] = local_expansion.FrontPnDnThresholds(thpn, thdn);

    n.DoMove(best_move);

    // 子局面を展開する。展開した expansion は UndoMove() の直前に忘れずに開放しなければならない。
    auto& child_expansion = expansion_list_[tl_thread_id].Emplace(tt_, n, len - 1, is_first_search, sum_mask);

    SearchResult child_result;
    if (is_first_search) {
      child_result = child_expansion.CurrentResult(n);
      // 新規局面を展開したので、inc_flag を 1 つ減らしておく
      // オリジナルの TCA では inc_flag は bool 値なので単に false を代入していたが、KomoringHeights では
      // 非負整数へ拡張している。
      if (inc_flag > 0) {
        inc_flag--;
      }

      // 子局面を初展開する場合、child_result を計算した時点で threshold を超過する可能性がある
      // しかし、SearchImpl をコールしてしまうと TCA の探索延長によりすぐに返ってこない可能性がある
      // ゆえに、この時点で Exceed している場合は SearchImpl を呼ばないようにする。
      if (child_result.Pn() >= child_thpn || child_result.Dn() >= child_thdn) {
        goto CHILD_SEARCH_END;
      }
    }
    child_result = SearchImpl(n, child_thpn, child_thdn, len - 1, inc_flag);

  CHILD_SEARCH_END:
    expansion_list_[tl_thread_id].Pop();
    n.UndoMove();

    local_expansion.UpdateBestChild(child_result);
    curr_result = local_expansion.CurrentResult(n);

    // TCA で延長したしきい値はいったん戻す
    thpn = orig_thpn;
    thdn = orig_thdn;
    if (inc_flag > 0) {
      // TCA 継続中ならしきい値を伸ばす
      ExtendSearchThreshold(curr_result, thpn, thdn);
    } else if (inc_flag == 0 && orig_inc_flag > 0) {
      // TCA の展開が終わったので、いったん親局面に戻る
      break;
    }
  }

  /// `inc_flag` の値は探索前より小さくなっているはず
  inc_flag = std::min(inc_flag, orig_inc_flag);
  return curr_result;
}

std::vector<Move> KomoringHeights::GetMatePath(Node& n, MateLen len, bool exact, bool* complete) {
  std::vector<Move> best_moves;
  pv_search_ = true;
  while (len.Len() > 0) {
    if (n.GetDepth() >= kDepthMax) {
      g_depth_cutoff.store(true, std::memory_order_relaxed);
      break;
    }
    // 1手詰はTTに書かれていない可能性があるので先にチェックする
    const auto [move, hand] = CheckMate1Ply(n);
    if (move != MOVE_NONE) {
      best_moves.push_back(move);
      n.DoMove(move);
      break;
    }

    // 子ノードの中から最善っぽい手を選ぶ
    const auto [best_move, next_len] =
        (n.IsOrNode() ? GetBestMoveOrNode(n, len, exact) : GetBestMoveAndNode(n, len, exact));

    if (best_move == MOVE_NONE) {
      break;
    }

    len = next_len;
    n.DoMove(best_move);
    best_moves.push_back(best_move);
  }
  pv_search_ = false;

  if (complete != nullptr) {
    // 玉方の手番で、応手（KomoringHeights の手生成: 規約 F2 なら無駄合を除く）が無い局面で終われば詰み
    *complete = !n.IsOrNode() && n.Pos().in_check() && MovePicker{n}.size() == 0;
  }
  RollBack(n, best_moves);
  return best_moves;
}

SearchResult KomoringHeights::ProveWithin(Node& n, MateLen len) {
  expansion_list_[tl_thread_id].Emplace(tt_, n, len, true, BitSet64::Full(), 1);
  std::uint32_t inc_flag = 0;
  const auto result = SearchImpl(n, kInfinitePnDn, kInfinitePnDn, len, inc_flag);
  expansion_list_[tl_thread_id].Pop();
  return result;
}

namespace {
/// F1 の近道で KomoringHeights の有界探索を使う最小の手数（これより小さい問いは oracle が自分で調べる方が速い）
constexpr int kF1ShortcutMinBound = 7;
/// 近道 1 回の KomoringHeights のノード数の上限（詰みが早く見つからなければ近道はあきらめる。答えは変わらない）
constexpr std::uint64_t kF1ShortcutNodes = 1000;
/// 主線の正しい手 C(n) を集めるとき、王手のあとの局面が F2 で「そもそも詰まない」かを KomoringHeights で確かめる
/// 1 回のノード数の上限
constexpr std::uint64_t kF1NomateNodes = 2000;
/// 有界の問い（maxlen）で F2 の探索が根を詰ませなかったとき、F1 の前に根が F2 で手数によらず詰まないかを
/// 確かめるノード数の上限。F2 の有界の不詰（L 手以内に詰まない）は F1 には使えない（F1 は無駄合を除くので手数が
/// 短くなりうる）が、手数によらない不詰は使える（規約 F は詰むかどうかを変えない）。これが無いと F1 は L 手までの
/// 木を全部読んで退けるしかなく、L = 40 の不詰の王手 1 つで 2,000 万ノードを使い切って unknown になっていた
/// （t3-0003c9e4 の 2f2e: F2 の不詰は 2.4 万ノード）
constexpr std::uint64_t kF1RootNomateNodes = 200000;
/// 上の近道を試す最小の手数。小さい手数では F1 が自分で退ける方が安い（サイクルセットで、近道をすべての有界の問いで
/// 試すと、region の maxlen 11 以下の MultiPV の一覧が 1 行あたり 2.3 倍のノードになった: L 手より長く詰む王手で
/// 近道が予算を使い切るため）。出題する手数（15 手まで）より上、規約 B の深さの上限（41）より下
constexpr int kF1RootNomateMinBound = 17;
/// MainLine が組み立てる節の数の上限（超えたら、USI の順の貪欲な手順にする）
constexpr std::size_t kF1GraphCap = 200000;
/// threads=N のとき、oracle の表を分ける区画の数（区画ごとに鍵を持つ）
constexpr std::size_t kF1Shards = 256;
}  // namespace

rule_f1::Oracle::Caps RuleF1Caps(std::uint64_t hash_mb) {
  // F1 の表は USI_Hash に合わせる: 局面の表に 1/8（最低 2^22 エントリ、約 200 MB）、手の一覧に 1/16（最低 2^18、
  // 約 40 MB）。F2 の判定の覚えに 1/16（最低 2^20、約 50 MB）、主線の組み立てに約 40 MB。これで rulef=1 の追加の
  // メモリは max(USI_Hash / 4, 約 290 MB) と約 40 MB を超えない（予算 pvnodes によらない）。最低の大きさは、表が
  // 小さいと消しては作り直すことになり、例の図（11 手）で pvNodes が 355 万から 799 万に増えたため
  const std::uint64_t bytes = std::max<std::uint64_t>(hash_mb, 16) << 20;
  rule_f1::Oracle::Caps caps;
  caps.table = std::max<std::size_t>(static_cast<std::size_t>(bytes / 8 / 48), std::size_t{1} << 22);
  caps.moves = std::max<std::size_t>(static_cast<std::size_t>(bytes / 16 / 160), std::size_t{1} << 18);
  return caps;
}

void KomoringHeights::HelperLoop(Position& root) {
  std::unique_lock<std::mutex> lock(helper_mu_);
  ++helpers_parked_;
  helper_cv_.notify_all();
  // 前の探索までに配った仕事は済んでいる（スレッド 0 は全員がここに来てから次の仕事を配る）。0 から数えると、前の番号を
  // 新しい仕事と取り違えて空の仕事を「終えた」と数え、スレッド 0 がまだ走っている手伝いを待たずに表を捨てていた
  std::uint64_t seen = helper_gen_;
  for (;;) {
    helper_cv_.wait(lock, [&] { return helpers_released_ || helper_gen_ != seen; });
    if (helper_gen_ != seen) {
      seen = helper_gen_;
      const auto job = helper_job_;
      lock.unlock();
      if (job) {
        job(root);
      }
      lock.lock();
      ++helpers_done_;
      helper_cv_.notify_all();
      continue;
    }
    break;  // released
  }
}

void KomoringHeights::BeginPostSearch() {
  if (Threads.size() <= 1) {
    return;
  }
  monitor_.StopHelpers(true);
  std::unique_lock<std::mutex> lock(helper_mu_);
  helper_cv_.wait(lock, [&] { return helpers_parked_ + 1 >= Threads.size(); });
}

void KomoringHeights::EndPostSearch() {
  if (Threads.size() <= 1) {
    return;
  }
  std::lock_guard<std::mutex> lock(helper_mu_);
  helpers_released_ = true;
  helper_cv_.notify_all();
}

void KomoringHeights::RunWithHelpers(const std::function<void(Position&)>& job, const std::function<void()>& main) {
  if (Threads.size() <= 1) {
    main();
    return;
  }
  {
    std::lock_guard<std::mutex> lock(helper_mu_);
    helper_job_ = job;
    helpers_done_ = 0;
    ++helper_gen_;
    monitor_.StopHelpers(false);
  }
  helper_cv_.notify_all();
  main();
  WaitHelpers();
  std::lock_guard<std::mutex> lock(helper_mu_);
  helper_job_ = nullptr;
}

void KomoringHeights::WaitHelpers() {
  if (Threads.size() <= 1) {
    return;
  }
  // スレッド 0 の仕事が終わった: 手伝いの探索（近道の KomoringHeights の探索）を止め、全員が仕事を抜けるまで待つ
  // （仕事が使う表はスレッド 0 のこの関数の呼び手が持っている）。何度呼んでもよい
  monitor_.StopHelpers(true);
  std::unique_lock<std::mutex> lock(helper_mu_);
  helper_cv_.wait(lock, [&] { return helpers_done_ + 1 >= Threads.size(); });
}

rule_f1::Result KomoringHeights::RuleF1Solve(const Position& root,
                                             bool is_root_or_node,
                                             int upper,
                                             std::uint64_t extra_nodes,
                                             std::uint64_t& nodes_out,
                                             bool f1,
                                             bool len_known,
                                             bool nomate_first,
                                             rule_f1::GraphRequest* graph) {
  auto& nn = const_cast<Position&>(root);
  Node n{nn, is_root_or_node};
  // ノード数は KomoringHeights と同じ数え方（局面を進めた回数。oracle の局面も、近道の探索も、F2 の判定も入る）
  const auto start = Threads.nodes_searched();
  // 局面数の予算（extra_nodes）を新しく持つのと同じく、置換表を読む仕事の上限も数え直す
  monitor_.StartProbePhase();
  const auto limit = extra_nodes == 0 || start > std::numeric_limits<std::uint64_t>::max() - extra_nodes
                         ? std::numeric_limits<std::uint64_t>::max()
                         : start + extra_nodes;
  monitor_.SetMoveLimit(limit);
  pv_search_ = true;
  if (f1 && nomate_first && upper >= kF1RootNomateMinBound) {
    // 根が F2 で手数によらず詰まない（千日手による不詰は経路に依るので使わない）なら、F1 + F2 でもどの手数でも詰まない
    // （FinalRangeWithoutRepetition: FinalRange は経路の千日手の不詰も混ぜる。2026-12-06、docs/tsume/graph.md §4.2）
    bool nomate = tt_.BuildQuery(n).FinalRangeWithoutRepetition().first >= kDepthMaxMateLen;
    if (!nomate) {
      monitor_.SetMoveLimit(std::min(limit, start + kF1RootNomateNodes));
      const auto r = ProveWithin(n, kDepthMaxMateLen);
      monitor_.SetMoveLimit(limit);
      nomate = r.IsFinal() && r.Dn() == 0 && r.GetNodeState() == NodeState::kDisproven;
    }
    if (nomate) {
      pv_search_ = false;
      nodes_out = Threads.nodes_searched() - start;
      rule_f1::Result out;
      out.status = rule_f1::Tri::kNo;
      return out;
    }
  }
  // 近道: 置換表、または KomoringHeights の有界探索。
  // f1: F2 で bound 手以内に詰むと分かれば F1 + F2 でも詰む（詰まないとは言えない）。小さな予算で、7 手以上だけ。
  // f1 でない（pv=canonical、rulef=0 / 2）: oracle の問いは KomoringHeights の有界探索の問いそのもの。詰む・詰まない
  // の両方を使う（千日手による不詰は経路に依るので使わない）
  // 近道 1 回の上限はそのスレッドの局面数で数える（LocalMoveLimit。1 スレッドでは共有の上限を動かしていた
  // a600aa70 と同じところで止まる）。問いの予算 limit は全スレッドの合計
  const rule_f1::Oracle::Shortcut shortcut = [this, f1](Node& x, int bound) {
    using rule_f1::Tri;
    const MateLen len{static_cast<std::uint32_t>(bound)};
    const auto query = tt_.BuildQuery(x);
    // 千日手の表（経路に依る不詰）は混ぜない（FinalRange は混ぜる。2026-12-06、docs/tsume/graph.md §4.2）
    const auto [disproven_len, proven_len] = query.FinalRangeWithoutRepetition();
    if (proven_len <= len) {
      return Tri::kYes;
    }
    if (!f1) {
      const auto r = ProveWithin(x, len);
      if (r.Pn() == 0) {
        return Tri::kYes;
      }
      if (r.Dn() == 0 && r.GetNodeState() == NodeState::kDisproven) {
        return Tri::kNo;
      }
      return Tri::kUnknown;
    }
    // 不詰: 規約 F は詰むかどうかを変えない（rules.md、rule F: 長さだけを変える）。F2 で手数によらず詰まない
    // （置換表の不詰の長さが上限、または上限の手数の有界探索の不詰。千日手による不詰は経路に依るので使わない）なら、
    // F1 + F2 でもどの手数でも詰まない。間違った王手の「詰まない」を全幅で確かめずに済む（v2 のゲートの 3 行では、
    // 根の間違った王手 1 つを oracle で退けるのに 175 万の問いを使っていた。KH の不詰は 437 ノード）
    if (disproven_len >= kDepthMaxMateLen) {
      return Tri::kNo;
    }
    // 小さい手数は oracle が自分で調べる。F2 で bound 手以内に詰まないと分かっていれば、探索しても詰みは出ない
    if (bound < kF1ShortcutMinBound || len <= disproven_len) {
      return Tri::kUnknown;
    }
    const LocalMoveLimit local{kF1ShortcutNodes};
    const auto r = ProveWithin(x, len);
    return r.IsFinal() && r.Pn() == 0 ? Tri::kYes : Tri::kUnknown;
  };
  // 順の手がかり: 置換表にある F2 の結果（詰まない手数、詰む手数）
  const rule_f1::Oracle::Hint hint = [this](Node& x, Move m) {
    const auto query = tt_.BuildChildQuery(x, m);
    const auto [disproven_len, proven_len] = query.FinalRange();
    const auto clip = [](std::uint32_t v) {
      return static_cast<int>(std::min<std::uint32_t>(v, static_cast<std::uint32_t>(kDepthMax) + 1));
    };
    const int d = disproven_len == kMinus1MateLen ? -1 : clip(disproven_len.Len());
    const int p = clip(proven_len.Len());
    return std::make_pair(d, p);
  };
  // 「そもそも詰まない」: 規約 F は詰むかどうかを変えないので、F2 で手数によらず詰まない局面は F でも詰まない
  // （千日手による不詰は経路に依るので使わない）。主線の C(n) で、間違った王手を全幅で退けずに済む
  const rule_f1::Oracle::Nomate nomate = [this](Node& x) {
    const auto query = tt_.BuildQuery(x);
    if (query.FinalRangeWithoutRepetition().first >= kDepthMaxMateLen) {
      return true;
    }
    const LocalMoveLimit local{kF1NomateNodes};
    const auto r = ProveWithin(x, kDepthMaxMateLen);
    return r.IsFinal() && r.Dn() == 0 && r.GetNodeState() == NodeState::kDisproven;
  };

  // threads=N: oracle の表をスレッドの間で分け合う（1 スレッドなら区画 1 つ、鍵なし: a600aa70 と同じ）
  const auto threads = static_cast<std::size_t>(Threads.size());
  rule_f1::OracleShared shared{RuleF1Caps(option_.hash_mb), threads > 1 ? kF1Shards : 1};
  // スレッド 0 の答えが問いの答え。ほかのスレッドは同じ組み立てを自分の根の写しで走らせて、表に正確な事実を足すだけ
  // （答えは捨てる）。スレッド 0 が終われば止まる
  std::atomic<bool> main_done{false};
  rule_f1::Result result;
  const auto helper = [&](Position& pos) {
    Node x{pos, is_root_or_node};
    rule_f1::Oracle oracle{
        0, shortcut,
        // 予算切れ: スレッド 0 が終えたか、全スレッドの局面数が問いの予算に達した
        [&main_done, limit]() { return main_done.load(std::memory_order_relaxed) || Threads.nodes_searched() >= limit; },
        hint, f1, RuleF1Caps(option_.hash_mb), nomate, &shared};
    rule_f1::MainLine builder{oracle, kF1GraphCap};
    (void)builder.Solve(x, upper, len_known);
  };
  // スレッド 0 の oracle の予算の上限（解のグラフの段で、もう一度 extra_nodes に置き直す）
  std::uint64_t phase_limit = limit;
  const auto main = [&]() {
    rule_f1::Oracle oracle{
        0, shortcut,
        // 予算切れ: 局面数の上限か、置換表を読む仕事の上限（越えたまま）。oracle の表引き（BuildQuery）も歩数に入る
        [this, &phase_limit]() { return Threads.nodes_searched() >= phase_limit || monitor_.ProbeCapHit(); },
        hint, f1, RuleF1Caps(option_.hash_mb), nomate, &shared};
    rule_f1::MainLine builder{oracle, kF1GraphCap};
    result = builder.Solve(n, upper, len_known);
    main_done.store(true, std::memory_order_relaxed);
    if (graph == nullptr) {
      return;
    }
    // TSUME fork（2026-12-06、docs/tsume/graph.md）: 解のグラフ。主線と同じ oracle（表の事実をそのまま使う）で、
    // スレッド 0 だけが作る（ほかのスレッドは main_done で止まっている）。予算はもう一度 extra_nodes
    if (!f1 || result.status != rule_f1::Tri::kYes || !result.minimal || !result.canonical || !n.IsOrNode()) {
      graph->error = !n.IsOrNode()                         ? "defenceRoot"
                     : result.status == rule_f1::Tri::kNo ? "noMate"
                                                          : "noCanonicalLine";
      return;
    }
    // 手伝いのスレッドを止めて待つ（その残りの局面は主線の局面数に入る。グラフを頼まない問いと同じ数え方）
    WaitHelpers();
    const bool overflow_before = g_move_overflow.load();
    const auto graph_start = Threads.nodes_searched();
    monitor_.StartProbePhase();
    phase_limit = extra_nodes == 0 || graph_start > std::numeric_limits<std::uint64_t>::max() - extra_nodes
                      ? std::numeric_limits<std::uint64_t>::max()
                      : graph_start + extra_nodes;
    monitor_.SetMoveLimit(phase_limit);
    rule_f1::GraphBuilder graph_builder{oracle, kF1GraphCap};
    rule_f1::BuiltGraph built;
    const bool ok = graph_builder.Build(n, result.len, built);
    if (!overflow_before && g_move_overflow.load()) {
      // グラフの段だけで手の一覧が 110 手を越えた（切り詰めた一覧のグラフは使えない）: グラフだけ捨て、主線の答えは残す
      tt_.Clear();  // helpers are parked; no truncated entry may survive
      g_move_overflow.store(false);
      graph->error = "overflow";
      graph->nodes = Threads.nodes_searched() - graph_start;
      return;
    }
    if (!ok) {
      graph->error = rule_f1::GraphAbortName(graph_builder.Why());
      graph->nodes = Threads.nodes_searched() - graph_start;
      return;
    }
    graph->graph_nodes = built.nodes.size();
    const auto line = rule_f1::DesignatedLine(built);
    std::vector<std::string> pv;
    for (const Move m : result.pv) {
      pv.push_back(USI::move(m));
    }
    if (line.moves != pv) {
      // 主線の組み立て（MainLine）とグラフの主線は同じ問いの同じ読み方: 違えば作り方の誤り。グラフは出さない
      graph->error = "mainLineMismatch";
      graph->nodes = Threads.nodes_searched() - graph_start;
      return;
    }
    const bool coverage = rule_f1::CompleteDefenseCoverage(n, built);
    graph->nodes = Threads.nodes_searched() - graph_start;
    rule_f1::SolutionMeta meta;
    meta.nodes = graph->nodes;
    graph->json = rule_f1::SolutionJson(n, built, line, coverage, meta);
    graph->built = true;
  };
  RunWithHelpers(helper, main);
  pv_search_ = false;
  nodes_out = Threads.nodes_searched() - start - (graph != nullptr ? graph->nodes : 0);
  return result;
}

std::pair<Move, MateLen> KomoringHeights::GetBestMoveOrNode(Node& n, MateLen len, bool exact) {
  KOMORI_PRECONDITION(n.IsOrNode());
  if (!exact) {
    const auto [move, proven_len] = LookUpBestMoveOrNode(tt_, n);
    if (proven_len + 1 <= len) {  // proven_len <= len - 1
      return {move, proven_len};
    }
  }

  auto& expansion = expansion_list_[tl_thread_id].Emplace(tt_, n, len, true, BitSet64::Full(), option_.multi_pv);
  std::uint32_t inc_flag = 0;
  SearchImpl(n, kInfinitePnDn, kInfinitePnDn, len, inc_flag);
  // exclude を無視して最善手を取りたいので、expansion.BestMove() は使えないので注意。
  const auto [move, result] = *expansion.GetAllResults().begin();
  expansion_list_[tl_thread_id].Pop();

  // exact, !exact の両方のケースで len 手以下の詰みになるような手を返せば良い
  if (result.Pn() != 0 || result.Len() + 1 > len) {
    // TSUME fork: 上流はここで 1 秒眠っていた（25f2b111 から。手順の組み立てを諦める道で、答えには関わらず、USI や
    // 多スレッドもこれを当てにしていない。AND 節点の同じ道は眠らない）。keepTable で根が詰みと分かっている表に、
    // 予算 1 ノードの問い（regionReplies の listMoves）が来ると、手ごとに 1 秒ずつ止まっていた（2026-12-02 に削除）
    return {MOVE_NONE, kDepthMaxMateLen};
  }

  return {move, result.Len()};
}

std::pair<Move, MateLen> KomoringHeights::GetBestMoveAndNode(Node& n, MateLen len, bool exact) {
  KOMORI_PRECONDITION(!n.IsOrNode());
  if (exact) {
    auto& expansion = expansion_list_[tl_thread_id].Emplace(tt_, n, len - 2, true, BitSet64::Full(), option_.multi_pv);
    std::uint32_t inc_flag = 0;
    SearchImpl(n, kInfinitePnDn, kInfinitePnDn, len - 2, inc_flag);
    // exclude を無視して最善手を取りたいので、expansion.BestMove() は使えないので注意。
    const auto [move2, result] = *expansion.GetAllResults().begin();
    expansion_list_[tl_thread_id].Pop();

    // len - 2 手の探索で詰みを逃れる手が見つかるはずなので、それを返す
    if (result.Dn() != 0) {
      sync_cout << "info string error: failed to get best move (and node)@" << n.GetDepth() << sync_endl;
      return {MOVE_NONE, kDepthMaxMateLen};
    }
    return {move2, len - 1};
  } else {
    const auto [move, proven_len] = LookUpBestMoveAndNode(tt_, n);
    if (proven_len + 1 <= len) {  // proven_len <= len - 1
      return {move, proven_len};
    }

    auto& expansion = expansion_list_[tl_thread_id].Emplace(tt_, n, len, true, BitSet64::Full(), option_.multi_pv);
    std::uint32_t inc_flag = 0;
    SearchImpl(n, kInfinitePnDn, kInfinitePnDn, len, inc_flag);
    // exclude を無視して最善手を取りたいので、expansion.BestMove() は使えないので注意。
    const auto [move2, result] = *expansion.GetAllResults().begin();
    expansion_list_[tl_thread_id].Pop();

    if (result.Pn() != 0 || result.Len() + 1 > len) {
      sync_cout << "info string error: failed to get best move (and node)@" << n.GetDepth() << sync_endl;
      return {MOVE_NONE, kDepthMaxMateLen};
    }
    return {move2, result.Len()};
  }
}

void KomoringHeights::UpdateFinalPv(Node& n, Move move, const SearchResult& result) {
  if (result.Pn() == 0) {
    std::vector<Move> pv{move};
    n.DoMove(move);
    const auto best_moves = GetMatePath(n, result.Len());
    pv.insert(pv.end(), best_moves.begin(), best_moves.end());
    n.UndoMove();

    pv_list_.Update(move, result, 1, std::move(pv));
  } else if (result.Dn() == 0 && !pv_list_.IsProven(move)) {
    std::vector<Move> pv{move};
    if (n.IsOrNode()) {
      n.DoMove(move);
      if (const auto evasion_move = GetEvasion(tt_, n)) {
        pv.push_back(*evasion_move);
      }
      n.UndoMove();
    }

    pv_list_.Update(move, result, 1, std::move(pv));
  } else {  // (child_result.Dn() == 0 && pv_list_.IsProven(move))
    // 余詰探索中に不詰を見つけたときは何もしない
    // 余詰探索完了後に GetMatePath(n, len, true) を呼び出すことで最終的な詰み手順を構成する
  }
}

UsiInfo KomoringHeights::CurrentInfo() const {
  UsiInfo usi_output = monitor_.GetInfo();
  usi_output.Set(UsiInfoKey::kHashfull, tt_.Hashfull());
  usi_output.Set(UsiInfoKey::kScore, score_.ToString());

  return usi_output;
}

void KomoringHeights::Print(const Node& n) {
  if (option_.silent) {
    return;
  }

  auto usi_output = CurrentInfo();
  if (!expansion_list_[0].IsEmpty() && !pv_search_) {
    // 探索中なら現在の探索情報で pv_list_ を更新する
    const auto& root = expansion_list_[0].Root();
    const auto result = root.FrontResult();
    const auto& moves_from_start = n.MovesFromStart();
    std::vector<Move> best_moves(moves_from_start.begin(), moves_from_start.end());
    pv_list_.Update(root.BestMove(), result, n.GetDepth(), std::move(best_moves));

    usi_output.Set(UsiInfoKey::kCurrMove, USI::move(root.BestMove()));
    // pv_list_ を昇順に並び替えるために、multi_pv_ の値に関係なくすべての子の探索結果を更新しなければならない
    for (const auto& [move, result] : root.GetAllResults()) {
      if (move == root.BestMove() || result.IsFinal()) {
        // best_move -> 上で更新済み
        // final -> SearchImplForRoot で更新済み
        continue;
      }

      pv_list_.Update(move, result);
    }
  } else if (!pv_list_.BestMoves().empty()) {
    usi_output.Set(UsiInfoKey::kCurrMove, USI::move(pv_list_.BestMoves()[0]));
  }

  for (const auto& pv_info : Take(pv_list_.GetPvList(), option_.multi_pv)) {
    auto score = Score::Make(option_.score_method, pv_info.result, n.IsRootOrNode());
    score.AddOneIfFinal();
    usi_output.PushPVBack(pv_info.depth, score.ToString(), ToString(pv_info.pv));
  }

  sync_cout << usi_output << sync_endl;
}
}  // namespace komori

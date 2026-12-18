#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>

#include "../../usi.h"
#include "check_depth.hpp"
#include "komoring_heights.hpp"
#include "move_picker.hpp"
#include "node.hpp"
#include "path_keys.hpp"
#include "rule_f.hpp"
#include "thread_initialization.hpp"
#include "tsume_json.hpp"
#include "typedefs.hpp"

#if defined(USER_ENGINE)

namespace {
komori::KomoringHeights g_searcher;
komori::EngineOption g_option;
std::atomic_bool g_path_key_init_flag;

komori::NodeState g_search_result = komori::NodeState::kUnknown;
/// TSUME fork: まとめ流しの最中は USI の結果行を出さない
bool g_batch_mode = false;
/// TSUME fork: 探索のあとに詰み手順を決定的に選び直すか（pv=canonical）、その予算と結果
bool g_canon_mode = false;
std::uint64_t g_canon_budget = 0;
bool g_canon_tried = false;
bool g_canon_ok = false;
std::vector<Move> g_canon_pv;
std::uint64_t g_canon_nodes = 0;
/// TSUME fork: 規約 F（F1 + F2、rulef=1）。KomoringHeights の F2 の探索のあとに rule_f1.hpp で手数と主線を決める
bool g_f1_mode = false;
std::uint64_t g_f1_budget = 0;
bool g_f1_tried = false;
komori::rule_f1::Result g_f1_result;
/// F1 の手数と主線に使ったノード数（oracle の局面 + KomoringHeights の有界探索）と、そのうち KomoringHeights の分
std::uint64_t g_f1_nodes = 0;
std::uint64_t g_f1_kh_nodes = 0;
/// TSUME fork: 探索のあとの手順の組み立て（F1、主線）が、1 局面の手の数の上限を越えた（答えは探索のまま）
bool g_recon_overflow = false;
/// TSUME fork（2026-12-06）: 問いの "graph": true。rulef=1 の主線のあとに TSUME の解のグラフを作る（docs/tsume/graph.md）
bool g_graph_mode = false;
komori::rule_f1::GraphRequest g_graph_req;

/// TSUME fork: まとめ流しの MultiPV で、根を OR node（1）/ AND node（0）と決めて探索する。-1 なら IsPosOrNode の判断
int g_root_or_override = -1;

/// 局面が OR node っぽいかどうかを調べる。困ったら OR node として処理する。
bool IsPosOrNode(const Position& root_pos) {
  if (g_root_or_override >= 0) {
    return g_root_or_override != 0;
  }
  const Color us = root_pos.side_to_move();
  const Color them = ~us;

  if (root_pos.king_square(us) == SQ_NB) {
    return true;
  } else if (root_pos.king_square(them) == SQ_NB) {
    return false;
  }

  if (root_pos.in_check() && g_option.root_is_and_node_if_checked) {
    return false;
  }
  return true;
}

enum class LoseKind {
  kTimeout,
  kNoMate,
  kMate,
};

void PrintResult(bool is_mate_search, LoseKind kind, const std::string& pv_moves = "resign") {
  if (g_batch_mode) {
    return;
  }
  if (is_mate_search) {
    switch (kind) {
      case LoseKind::kTimeout:
        sync_cout << "checkmate timeout" << sync_endl;
        break;
      case LoseKind::kNoMate:
        sync_cout << "checkmate nomate" << sync_endl;
        break;
      default:
        sync_cout << "checkmate " << pv_moves << sync_endl;
    }
  } else {
    // `KomoringHeights::Search()` 内で出力しているはずなので、ここでは何もする必要がない。
  }
}
}  // namespace

// USI拡張コマンド"user"が送られてくるとこの関数が呼び出される。実験に使ってください。
void user_test(Position& pos, std::istringstream& is) {}

// USIに追加オプションを設定したいときは、この関数を定義すること。
// USI::init()のなかからコールバックされる。
void USI::extra_option(USI::OptionsMap& o) {
  komori::EngineOption::Init(o);
}

// 起動時に呼び出される。時間のかからない探索関係の初期化処理はここに書くこと。
void Search::init() {}

// isreadyコマンドの応答中に呼び出される。時間のかかる処理はここに書くこと。
void Search::clear() {
  Threads.main()->wait_for_search_finished();
  Threads.clear();

  if (!g_path_key_init_flag) {
    g_path_key_init_flag = true;
    komori::PathKeyInit();
  }
  g_option.Reload(Options);
  // TSUME fork: USI の探索は本来の規則（無駄合も応手、打ち歩詰めは反則）。規約 F と ufz は tsume-batch の問いだけ
  komori::g_rule_f2.store(false);
  g_pawn_drop_mate_legal = false;

#if defined(USE_DEEP_DFPN)
  auto d = g_option.deep_dfpn_d_;
  auto e = g_option.deep_dfpn_e_;
  komori::DeepDfpnInit(d, e);
#endif  // defined(USE_DEEP_DFPN)

  g_searcher.Init(g_option, Threads.size());
}

// 探索開始時に呼び出される。
// この関数内で初期化を終わらせ、slaveスレッドを起動してThread::search()を呼び出す。
// そのあとslaveスレッドを終了させ、ベストな指し手を返すこと。
void MainThread::search() {
  // `go mate` で探索開始したときは true、`go` で探索開始したときは false
  const bool is_mate_search = Search::Limits.mate != 0;
  const bool is_root_or_node = IsPosOrNode(rootPos);

  komori::g_depth_cutoff.store(false);
  komori::g_move_overflow.store(false);
  g_searcher.NewSearch(rootPos, is_root_or_node);
  Threads.start_searching();
  Thread::search();
  Threads.stop = true;
  Threads.wait_for_search_finished();
  // A truncated expansion can have stored ordinary-looking final entries.
  // Discard them before another child, keepTable question or USI search.
  if (komori::g_depth_cutoff.load() || komori::g_move_overflow.load() || g_recon_overflow) {
    g_searcher.Clear();
    if (!g_batch_mode) g_search_result = komori::NodeState::kUnknown;
  }

  Move best_move = MOVE_NONE;
  if (g_search_result == komori::NodeState::kProven) {
    auto best_moves = g_searcher.BestMoves();
    PrintResult(is_mate_search, LoseKind::kMate, komori::ToString(best_moves));

    if (!best_moves.empty()) {
      best_move = best_moves[0];
    }
  } else {
    if (g_search_result == komori::NodeState::kDisproven || g_search_result == komori::NodeState::kRepetition) {
      PrintResult(is_mate_search, LoseKind::kNoMate);
    } else {
      PrintResult(is_mate_search, LoseKind::kTimeout);
    }
  }

  if (Search::Limits.mate == 0 && !g_batch_mode) {
    // "go infinite"に対してはstopが送られてくるまで待つ。
    while (!Threads.stop && Search::Limits.infinite) {
      Tools::sleep(1);
    }
    if (best_move == MOVE_NONE) {
      sync_cout << "bestmove resign" << sync_endl;
    } else {
      sync_cout << "bestmove " << best_move << sync_endl;
    }
    return;
  }
}

// 探索本体。並列化している場合、ここがslaveのエントリーポイント。
void Thread::search() {
  komori::InitializeThread(id(), Threads.size());
  komori::tl_limit_tick = 0;
  // rulef=1: F2 の判定の覚えは問いごとに消す（打ち歩詰めの扱いが問いごとに変わりうる）
  komori::rule_f::ClearFutileMemo();
  const auto result = g_searcher.Search(rootPos, IsPosOrNode(rootPos));
  if (id() != 0) {
    // TSUME fork（2026-12-06）: threads=N では、探索のあとスレッド 0 の手順の組み立て（F1、主線）を手伝う
    g_searcher.HelperLoop(rootPos);
    return;
  }
  {
    // スレッド 0: ほかのスレッドの探索を止めて待たせ、抜けるときに必ず帰す
    g_searcher.BeginPostSearch();
    struct ReleaseHelpers {
      ~ReleaseHelpers() { g_searcher.EndPostSearch(); }
    } release_helpers;
    g_search_result = result;
    g_canon_tried = false;
    g_canon_ok = false;
    g_canon_pv.clear();
    g_canon_nodes = 0;
    g_f1_tried = false;
    g_f1_result = komori::rule_f1::Result{};
    g_f1_nodes = 0;
    g_f1_kh_nodes = 0;
    g_recon_overflow = false;
    g_graph_req = komori::rule_f1::GraphRequest{};
    // 探索そのものの手の数の上限越え（答えを "error" にする）。このあとの組み立ての上限越えは別に扱う
    const bool search_overflow = komori::g_move_overflow.load();
    // 探索で示した詰みの手数の上限（SearchResult::Len()）。手順の長さ（BestMoves）は、玉方が最長でない応手を選ぶと短く、
    // 上限にならない
    const int proven_len = g_searcher.ProvenLen() >= 0 ? g_searcher.ProvenLen()
                                                       : static_cast<int>(g_searcher.BestMoves().size());
    // 規約 F（F1 + F2）: F2 の詰みの手数（または maxlen）以内で、F の手数と主線を決める
    if (g_f1_mode && !search_overflow && !komori::g_depth_cutoff.load()) {
      int upper = -1;
      if (result == komori::NodeState::kProven) {
        // F2 で L 手以内に詰むなら、F1 + F2 でも L 手以内に詰む
        upper = proven_len;
      } else if (g_option.root_max_len >= 0) {
        // F2 では maxlen 手以内に詰まなくても（予算切れでも）、F1 が無駄合を除くと maxlen 手以内に詰むことがある
        upper = g_option.root_max_len;
      }
      if (upper >= 0) {
        const auto before = Threads.nodes_searched();
        // F2 の探索が根を詰ませなかった（有界の不詰、予算切れ）: 先に手数によらない不詰を確かめる
        g_f1_result = g_searcher.RuleF1Solve(rootPos, IsPosOrNode(rootPos), upper, g_f1_budget, g_f1_nodes, true,
                                             false, result != komori::NodeState::kProven,
                                             g_graph_mode ? &g_graph_req : nullptr);
        g_f1_kh_nodes = Threads.nodes_searched() - before;
        g_f1_tried = true;
        if (komori::g_move_overflow.load() || komori::g_depth_cutoff.load()) {
          // oracle の手の一覧が切り詰められた: F1 の答えは使えない（探索の答えと F2 の手順のまま）
          g_f1_result = komori::rule_f1::Result{};
          g_recon_overflow = komori::g_move_overflow.load();
          komori::g_move_overflow.store(false);
          if (g_graph_mode) {
            const auto graph_nodes = g_graph_req.nodes;
            g_graph_req = komori::rule_f1::GraphRequest{};
            g_graph_req.error = g_recon_overflow ? "overflow" : "noCanonicalLine";
            g_graph_req.nodes = graph_nodes;
          }
        }
      }
    }
    // 最短と確かめた詰みだけ選び直す（手数 L が最短でないと「攻方は最短、玉方は最長」の手順にならない）
    if (g_canon_mode && !g_f1_mode && result == komori::NodeState::kProven &&
        g_searcher.MinLengthCertified() && !komori::g_depth_cutoff.load() && !search_overflow) {
      {
        const auto before = Threads.nodes_searched();
        const auto len = proven_len;
        // 主線は docs/rules.md の "Designated main line"（Rust の designated_main_line と同じ、rule_f1.hpp の MainLine）
        std::uint64_t used = 0;
        auto r = g_searcher.RuleF1Solve(rootPos, IsPosOrNode(rootPos), len, g_canon_budget, used, false, true);
        g_canon_tried = true;
        g_canon_ok = r.status == komori::rule_f1::Tri::kYes && r.canonical && r.len == len;
        if (komori::g_move_overflow.load() || komori::g_depth_cutoff.load()) {
          // 主線の組み立てだけが読んだ局面で手の数の上限を越えた: 詰みの答えはそのまま、手順は KomoringHeights のもの
          g_canon_ok = false;
          g_recon_overflow = komori::g_move_overflow.load();
          komori::g_move_overflow.store(false);
        }
        g_canon_pv = g_canon_ok ? std::move(r.pv) : std::vector<Move>{};
        g_canon_nodes = Threads.nodes_searched() - before;
      }
    }
  }
}

// ---------------------------------------------------------------------------
// TSUME fork: batch mode
//
//   tsume-batch [hash=<MB>] [nodes=<default budget>] [in=<path>] [out=<path>] [rulef=0|1|2] [threads=<N>]
//               [probefloor=<steps>] [probepernode=<steps>]  (the probe cap, search_monitor.hpp; defaults 256M
//               and 256; test hooks only: test_batch lowers them to reach the cap inside shortening and the F1 /
//               canonical oracle)
// ufz, multipv, maxlen and pv are question fields only (the batch arguments of the same names were removed
// 2026-12-18: no caller set them; docs/tsume/OPTIONS.md).
//
// Reads one JSON object per line (stdin or in=), answers one JSON object per line (stdout or out=), until EOF or a
// line "end". Each question is searched with 1 thread (threads=N: one shared table; under rulef=1 / pv=canonical the
// helpers also share the rule-F oracle's table, docs/tsume/mt-line.md), an exact node
// limit, and a cleared transposition table, so the answer depends only on the question (and the hash size). A question
// with "keepTable": true keeps the table the previous questions of the batch left (the table is still cleared when the
// rules (rule F2, ufz) differ from those that filled it): its answer then depends on the questions since the last one
// without "keepTable" (TSUME's driver sends it on every question of a row but the first). An unknown batch argument
// is an error.
//
// Input fields : "id" (any JSON value, echoed), "sfen" + optional "moves" (array of USI moves), optional "nodes"
//                (the question's budget, 0 = unlimited: the search, the shortening (post) and the reconstruction of
//                rule F's length and main line (rulef=1) or of the canonical line (pv=canonical) each get it), optional
//                "rulef" (0; 2: rule F2, futile interpositions are no replies; 1: rule F classical = F1 + F2, lengths and
//                main line from rule_f1.hpp after the F2 search; overrides the batch's rulef), "ufz", "multipv",
//                "maxlen", "pv", "listMoves" (listMoves: "rootMoves", the root's moves in USI order),
//                "keepTable" (true: do not clear the table before this question; MultiPV children share it too),
//                "post" ("None" (default) | "UpperBound" | "MinLength": the shortening after the search; a question
//                field only, so one process serves TSUME's verdict and length questions and they share the table).
//                "checkDepth" (the ply cap, 1-255: instead of the mate search, the maximum number of consecutive checks,
//                check_depth.hpp and docs/tsume/OPTIONS.md; answer "verdict": "checkDepth", "checks", "checkPly", "exact",
//                "capped", "budgetOut", "mate", "nodes", "table"; the KomoringHeights table is not touched).
// Output fields: "id", "verdict" ("mate" | "nomate" | "notWithin" (maxlen) | "unknown" | "error"), "state" (root
//                NodeState), "nodes", "rootOr", "pv" and "pvComplete" (mate only; the PV is replayed from the root and is
//                complete when every move is legal and it ends in mate, under rule F2 when rulef != 0), "mateLen" (mate
//                with a complete PV only), "mateLenMinimal" ("post": "MinLength" only: true when the shortening finished, i.e.
//                no budget stop and no depth cutoff), "depthCutoff" (true when the search reached the depth limit 4000;
//                that cutoff counts as a repetition, so a nomate answer becomes "unknown"), "probeCap" (only when true: the search
//                stopped because it read too many table entries, kProbeStepsPerNode in search_monitor.hpp; the answer is
//                then unknown like a budget stop; also on a multipv entry), "gc"/"gcRep" (GC calls of the
//                regular / repetition table), "ttFull" (only when > 0: entries evicted because the regular table had no
//                free slot, a sign that the hash is too small), "clearMs" (TT clear before the question), "ms" (wall
//                time, not deterministic), "error".
//
// ufz=allow (or "ufz": "allow" / true in the question): pawn-drop mate (打ち歩詰め) is legal, for both sides
// (Position::legal_drop answers true; a pawn drop is then legal unless it is 二歩 or has no further move). A position
// with no legal reply after such a drop is mate. Default forbid (the real rule); with forbid every byte of the answer is
// as before. The answer carries "ufz":"allow".
//
// multipv=N (N >= 1, or "multipv" in the question, "all" for every check; 0 = off, the default): the root must be an
// attack node (attacker to move). Every legal check of the root is listed (KomoringHeights' own move generation:
// CHECKS_ALL, so a board move and its promotion are two checks; pawn, bishop and rook non-promotions included), in USI
// byte order, and searched in that order one by one as a question of its own: the position after the check, an AND
// root, a cleared table, the question's "nodes" as its budget, the question's post level and rulef / ufz. The listing stops
// after N mates ("stop":"multipv") or after the last check ("stop":"all"). Answer: "id", "verdict" ("mate" when a mate
// is listed, "nomate" / "notWithin" when every check was searched and refuted, else "unknown"), "multipv", "rootOr",
// "rootSfen", "checks" (the number of legal checks), "stop", "nodes" (the sum), "mates": [{"move", "mateLen" (plies
// from the root, the check included; only with a complete PV), "lenMinimal" (true when that length is proven minimal:
// "post": "MinLength" finished the shortening, or the check mates at once), "pvComplete", "pv" (from the root, the check
// first), "hand" (the attacker's hand where the PV ends, SFEN hand notation, "-" when empty; under rulef=2 the futile
// drops are not played), "komaAmari" (that hand is not empty), "endsPawnDrop" (the PV's last move is a pawn drop;
// under ufz=allow that last move is a pawn-drop mate, 打ち歩詰め under the real rule), "twin" (the promotion twin of the
// check, when it is listed as a mate too), "nodes", "depthCutoff" (only when true)}], "refuted" / "notWithin":
// [{"move", "nodes"}], "unknown": [{"move", "nodes", "depthCutoff" (only when true)}], "unsearched": ["usi", ...]
// (checks not searched after the stop), "errors": [{"move", "error"}], "ms". "endsPawnDrop" is given only with a
// complete PV.
//
// rulef=1 answers: "mateLen" is the length F1 proved (minimal when "mateLenMinimal"), present even when the main line
// did not fit in the budget; "pvLen" is the length of the complete PV printed (the F2 line when F1's main line is
// missing, so not rule F's length); "pvNodes" the nodes of the F1 phase; a MultiPV entry counts the check in both
// lengths. A maxlen of the other parity than the root's means the largest length of the root's parity below it.
// "pvOverflow": true when only the reconstruction (F1, pv=canonical) met a node with more than 110 moves (the answer
// stays the search's).
// The moves of a question are checked against the legal moves (a drop on a dead rank is an error). On exit the batch
// restores the USI options it changed (except Threads and USI_Hash, applied by isready), the real rules (no rule F,
// pawn-drop mate illegal) and the searcher's options (maxlen); the table is cleared when the next search runs under
// other rules than those that filled it, and a saved table carries the rules in effect.
// ---------------------------------------------------------------------------
namespace {
/// 根 `root` から `pv` を並べて、どの手も合法で、詰み（rule_f2 なら無駄合だけの局面も詰み）で終わるか
bool IsCompleteMatePv(const Position& root, const std::vector<Move>& pv, bool root_or, bool rule_f2) {
  // 玉方の根がすでに詰んでいれば、手順は空（0 手詰）
  if (pv.size() % 2 != (root_or ? 1U : 0U)) {
    return false;
  }
  Position p;
  StateInfo si0;
  p.set(root.sfen(), &si0, Threads.main());
  std::vector<StateInfo> st(pv.size());
  for (std::size_t i = 0; i < pv.size(); ++i) {
    bool found = false;
    for (const auto& m : MoveList<LEGAL_ALL>(p)) {
      if (m.move == pv[i]) {
        found = true;
        break;
      }
    }
    if (!found) {
      return false;
    }
    p.do_move(pv[i], st[i]);
  }
  if (!p.in_check()) {
    return false;
  }
  if (MoveList<LEGAL_ALL>(p).size() == 0) {
    return true;
  }
  return rule_f2 && komori::rule_f::IsFutileMated(p, 0);
}

/// 攻方の持ち駒を SFEN の持ち駒の書き方で（先手は大文字、後手は小文字。無ければ "-"）
std::string HandSfen(const Position& p, Color c) {
  static constexpr PieceType kOrder[] = {ROOK, BISHOP, GOLD, SILVER, KNIGHT, LANCE, PAWN};
  static constexpr char kName[] = {'R', 'B', 'G', 'S', 'N', 'L', 'P'};
  const Hand h = p.hand_of(c);
  std::string out;
  for (std::size_t i = 0; i < 7; ++i) {
    const int n = hand_count(h, kOrder[i]);
    if (n == 0) {
      continue;
    }
    if (n > 1) {
      out += std::to_string(n);
    }
    out.push_back(c == BLACK ? kName[i] : static_cast<char>(kName[i] - 'A' + 'a'));
  }
  return out.empty() ? std::string{"-"} : out;
}

/// 根 `root` から `pv` を並べた局面での、色 `c` の持ち駒（SFEN の書き方）。並べられなければ空文字列
std::string HandAfterPv(const Position& root, const std::vector<Move>& pv, Color c) {
  Position p;
  StateInfo si0;
  p.set(root.sfen(), &si0, Threads.main());
  std::vector<StateInfo> st(pv.size());
  for (std::size_t i = 0; i < pv.size(); ++i) {
    if (!p.pseudo_legal_s<true>(pv[i]) || !p.legal(pv[i])) {
      return std::string{};
    }
    p.do_move(pv[i], st[i]);
  }
  return HandSfen(p, c);
}

std::string BatchStateName(komori::NodeState s) {
  switch (s) {
    case komori::NodeState::kProven:
      return "proven";
    case komori::NodeState::kDisproven:
      return "disproven";
    case komori::NodeState::kRepetition:
      return "repetition";
    default:
      return "unknown";
  }
}

/// sfen と手から局面を作る。失敗したら理由を返す。
/// 盤（9 段 × 9 筋）、手番（b / w）、持ち駒の文字を確かめる。Position::set() は誤りを報告しないので先に見る。
std::optional<std::string> ValidateSfen(std::string& sfen, std::size_t move_count) {
  std::istringstream fields(sfen);
  std::string board, side, hand;
  if (!(fields >> board >> side >> hand)) return "bad sfen";
  std::string ply, extra;
  if (fields >> ply) {
    const auto number = komori::tjson::DecodeUint(ply);
    if (!number || *number > INT32_MAX || *number + move_count + komori::kDepthMax + 32 > INT32_MAX ||
        fields >> extra) {
      return "bad sfen ply";
    }
  }
  // Promoted pieces and both hands draw from the same stock.
  constexpr std::string_view pieces = "PLNSBRGKplnsbrgk";
  std::array<int, 7> remaining{18, 4, 4, 4, 2, 2, 4};
  bool black_king = false;
  bool white_king = false;
  int ranks = 1;
  int files = 0;
  bool promoted = false;
  for (const char c : board) {
    if (c == '/') {
      if (files != 9 || promoted) {
        return std::string{"bad sfen board"};
      }
      ++ranks;
      files = 0;
    } else if (c >= '1' && c <= '9') {
      if (promoted) {
        return std::string{"bad sfen board"};
      }
      files += c - '0';
    } else if (c == '+') {
      if (promoted) {
        return std::string{"bad sfen board"};
      }
      promoted = true;
    } else if (pieces.find(c) != std::string::npos) {
      if (promoted && std::string{"GKgk"}.find(c) != std::string::npos) {
        return std::string{"bad sfen board"};
      }
      if (c == 'K' || c == 'k') {
        auto& seen = c == 'K' ? black_king : white_king;
        if (seen) return "duplicate king";
        seen = true;
      } else if (--remaining[pieces.find(c) % 8] < 0) {
        return "excess material";
      }
      promoted = false;
      ++files;
    } else {
      return std::string{"bad sfen board"};
    }
    if (files > 9) {
      return std::string{"bad sfen board"};
    }
  }
  if (ranks != 9 || files != 9 || promoted) {
    return std::string{"bad sfen board"};
  }
  if (!black_king && !white_king) {
    return std::string{"bad sfen: no king"};
  }
  if (side != "b" && side != "w") {
    return std::string{"bad sfen side"};
  }
  if (hand != "-") {
    int count = 0;
    for (const char c : hand) {
      if (c >= '0' && c <= '9') {
        count = 10 * count + (c - '0');
        if (count == 0 || count > 18) return "bad sfen hand";
      } else {
        const auto i = pieces.find(c);
        if (i == pieces.npos || i % 8 == 7) return "bad sfen hand";
        if ((remaining[i % 8] -= std::max(1, count)) < 0) return "excess material";
        count = 0;
      }
    }
    if (count != 0) return "bad sfen hand";
  }
  // Position::set reads single separators with noskipws.
  sfen = board + " " + side + " " + hand;
  if (!ply.empty()) sfen += " " + ply;
  return std::nullopt;
}

std::optional<std::string> BatchSetPosition(Position& pos,
                                            StateListPtr& states,
                                            std::string sfen,
                                            const std::vector<std::string>& moves) {
  if (auto e = ValidateSfen(sfen, moves.size())) {
    return e;
  }
  states = StateListPtr(new StateList(1));
  pos.set(sfen, &states->back(), Threads.main());
  for (const auto& token : moves) {
    // USI::to_move also accepts trailing garbage. Match the complete
    // canonical token against legal moves under the question's ufz rule.
    const auto parsed = USI::to_move16(token);
    Move m = MOVE_NONE;
    for (const auto& lm : MoveList<LEGAL_ALL>(pos)) {
      if (Move16(lm.move) == parsed && USI::move(lm.move) == token) {
        m = lm.move;
        break;
      }
    }
    if (m == MOVE_NONE) return "illegal move " + token;
    states->emplace_back();
    pos.do_move(m, states->back());
  }
  // EVASIONS_ALL requires a check. A lone king to move is always
  // interpreted as a defence root, even on malformed input.
  if (pos.king_square(~pos.side_to_move()) == SQ_NB && !pos.in_check()) {
    return "defence root is not in check";
  }
  Threads.main()->game_root_sfen = sfen;
  Threads.main()->moves_from_game_root.clear();
  return std::nullopt;
}

/// 1 行の問いを読む。失敗したら理由を返す。
/// TSUME fork: 問いの行の欄のうち、ufz と multipv（まとめ流しの引数を上書き）
struct BatchExtra {
  std::int64_t maxlen{-1};
  bool list_moves{false};
  /// 前の問いの置換表を消さずに使う（"keepTable": true。TSUME の driver が 1 行の 2 問目から送る）
  bool keep_table{false};
  bool canonical{false};
  bool ufz_allow{false};
  /// 余詰探索の度合い（"post": "None"（既定） | "UpperBound" | "MinLength"。問いの欄だけ。まとめ流しの引数は無い）
  std::string post{"None"};
  /// TSUME の解のグラフも答える（"graph": true。問いの欄だけ。rulef=1 で、攻方の手番の根、multipv なし）
  bool graph{false};
  std::uint64_t multipv{0};
  /// TSUME fork (2026-12-18): 王手の続く最大の深さ（"checkDepth": 手数の上限、1 以上。check_depth.hpp）。0 = 普通の問い
  std::uint64_t check_depth{0};
};

std::optional<std::string> BatchParse(const std::string& line,
                                      BatchExtra& extra,
                                      std::string& id,
                                      std::string& sfen,
                                      std::vector<std::string>& moves,
                                      std::uint64_t& nodes,
                                      int& rulef) {
  std::map<std::string, std::string> obj;
  if (!komori::tjson::ParseObject(line, obj)) {
    return std::string{"bad json"};
  }
  {
    // id はそのまま返すので、文字列（引用し直す）か数・true・false・null だけ受け付ける
    const std::string raw = obj.count("id") ? obj["id"] : std::string{};
    if (!raw.empty()) {
      if (raw.front() == '"') {
        id = komori::tjson::Quote(*komori::tjson::DecodeString(raw));
      } else if (komori::tjson::IsScalar(raw)) {
        id = raw;
      } else {
        return std::string{"bad id (string, number, true, false or null)"};
      }
    }
  }
  if (obj.count("nodes")) {
    const auto v = komori::tjson::DecodeUint(obj["nodes"]);
    if (!v) {
      return std::string{"bad nodes"};
    }
    nodes = *v;
  }
  if (obj.count("rulef")) {
    const auto v = komori::tjson::DecodeUint(obj["rulef"]);
    if (!v || (*v != 0 && *v != 1 && *v != 2)) {
      return std::string{"bad rulef (0, 1 or 2)"};
    }
    rulef = static_cast<int>(*v);
  }
  if (obj.count("listMoves")) {
    extra.list_moves = (obj["listMoves"] == "true" || obj["listMoves"] == "1");
  }
  if (obj.count("post")) {
    const auto v = komori::tjson::DecodeString(obj["post"]);
    if (!v || (*v != "None" && *v != "UpperBound" && *v != "MinLength")) {
      return std::string{"bad post (\"None\", \"UpperBound\" or \"MinLength\")"};
    }
    extra.post = *v;
  }
  if (obj.count("graph")) {
    const auto& raw = obj["graph"];
    if (raw == "true") {
      extra.graph = true;
    } else if (raw == "false") {
      extra.graph = false;
    } else {
      return std::string{"bad graph (true or false)"};
    }
  }
  if (obj.count("checkDepth")) {
    const auto v = komori::tjson::DecodeUint(obj["checkDepth"]);
    if (!v || *v == 0 || *v > 255) {
      return std::string{"bad checkDepth (the ply cap, 1 to 255)"};
    }
    extra.check_depth = *v;
  }
  if (obj.count("keepTable")) {
    extra.keep_table = (obj["keepTable"] == "true" || obj["keepTable"] == "1");
  }
  if (obj.count("pv")) {
    const auto& raw = obj["pv"];
    if (raw == "\"canonical\"") {
      extra.canonical = true;
    } else if (raw == "\"kh\"") {
      extra.canonical = false;
    } else {
      return std::string{"bad pv (\"canonical\" or \"kh\")"};
    }
  }
  if (obj.count("ufz")) {
    const auto& raw = obj["ufz"];
    if (raw == "true" || raw == "\"allow\"") {
      extra.ufz_allow = true;
    } else if (raw == "false" || raw == "\"forbid\"") {
      extra.ufz_allow = false;
    } else {
      return std::string{"bad ufz (\"allow\", \"forbid\", true or false)"};
    }
  }
  if (obj.count("multipv") && obj["multipv"] == "\"all\"") {
    extra.multipv = std::numeric_limits<std::uint64_t>::max();
    obj.erase("multipv");
  }
  if (obj.count("maxlen")) {
    const auto v = komori::tjson::DecodeUint(obj["maxlen"]);
    if (!v || *v >= static_cast<std::uint64_t>(komori::kDepthMax)) {
      return std::string{"bad maxlen"};
    }
    extra.maxlen = static_cast<std::int64_t>(*v);
  }
  if (obj.count("multipv")) {
    const auto v = komori::tjson::DecodeUint(obj["multipv"]);
    if (!v) {
      return std::string{"bad multipv"};
    }
    extra.multipv = *v;
  }
  if (obj.count("sfen")) {
    const auto v = komori::tjson::DecodeString(obj["sfen"]);
    if (!v) {
      return std::string{"bad sfen"};
    }
    sfen = *v;
    if (obj.count("moves")) {
      const auto mv = komori::tjson::DecodeStringArray(obj["moves"]);
      if (!mv) {
        return std::string{"bad moves"};
      }
      moves = *mv;
    }
    return std::nullopt;
  }
  return std::string{"no sfen"};
}

/// TSUME fork: MultiPV の 1 手を、その手のあとの局面（AND の根）を 1 問として探索した結果
struct MpvChild {
  komori::NodeState state{komori::NodeState::kUnknown};
  std::uint64_t nodes{0};
  bool depth_cutoff{false};
  bool probe_cap{false};
  bool line_probe_cap{false};
  bool overflow{false};
  bool min_certified{false};
  std::vector<Move> pv;  ///< 子の局面からの詰み手順（根の手は含まない）
  bool canon_tried{false};
  bool canon_ok{false};
  std::uint64_t canon_nodes{0};
  /// rulef=1: F1 の答え（f1_tried が false なら F1 は走っていない）
  bool f1_tried{false};
  komori::rule_f1::Result f1;
  std::uint64_t f1_nodes{0};
  /// F1 が詰みを示した（手順が無くても）。f1_len はその手数（子の局面から）
  bool f1_yes{false};
  /// 探索・F1・主線の合計
  std::uint64_t total_nodes{0};
};

/// 局面 pos（子の局面、AND の根）を、表を消して（keep_table なら前の表のまま）nodes の予算で探索する
MpvChild SearchMpvChild(Position& pos, StateListPtr& states, std::uint64_t nodes, bool keep_table) {
  MpvChild out;
  g_option.nodes_limit = nodes == 0 ? std::numeric_limits<std::uint64_t>::max() : nodes;
  g_searcher.SetOption(g_option);
  if (!keep_table) g_searcher.Clear();
  komori::tt::g_gc_count_regular.store(0);
  komori::tt::g_tt_full_evictions.store(0);
  komori::tt::g_gc_count_repetition.store(0);
  g_search_result = komori::NodeState::kUnknown;
  g_root_or_override = 0;
  Search::LimitsType limits;
  limits.mate = INT32_MAX;
  Threads.start_thinking(pos, states, limits);
  Threads.main()->wait_for_search_finished();
  g_root_or_override = -1;
  out.state = g_search_result;
  out.canon_tried = g_canon_tried;
  out.canon_ok = g_canon_ok;
  out.canon_nodes = g_canon_nodes;
  out.total_nodes = Threads.nodes_searched();
  out.nodes = out.total_nodes - g_canon_nodes - g_f1_kh_nodes;
  out.depth_cutoff = komori::g_depth_cutoff.load();
  out.probe_cap = g_searcher.ProbeCapped();
  out.line_probe_cap = g_searcher.LineProbeCapped();
  out.overflow = komori::g_move_overflow.load();
  out.min_certified = g_searcher.MinLengthCertified();
  if (out.state == komori::NodeState::kProven) {
    out.pv = g_canon_ok ? g_canon_pv : g_searcher.BestMoves();
  }
  if (g_f1_mode && !g_f1_tried && out.state != komori::NodeState::kProven && g_option.root_max_len >= 0) {
    // F1 が走らなかった（深さの打ち切り、手の数の上限越え）: F2 で maxlen 手以内に詰まなくても、F では詰むかもしれない
    out.state = komori::NodeState::kUnknown;
  }
  if (g_f1_tried) {
    out.f1_tried = true;
    out.f1 = g_f1_result;
    out.f1_nodes = g_f1_nodes;
    using komori::rule_f1::Tri;
    if (out.f1.status == Tri::kYes) {
      // F1 の詰みの証明が答え。手順は F1 の主線、組み立てが予算切れなら F2 の手順（あれば）
      out.f1_yes = true;
      if (out.f1.len == 0 || !out.f1.pv.empty()) {
        out.pv = out.f1.pv;
      } else if (out.state != komori::NodeState::kProven) {
        out.pv.clear();
      }
      out.state = komori::NodeState::kProven;
      out.min_certified = out.f1.minimal;
    } else {
      // F の手数が決まらなかった: F2 の手順のまま、最短とは言わない。maxlen の内か外かも言えない
      out.min_certified = false;
      if (out.state != komori::NodeState::kProven && out.f1.status != Tri::kNo) {
        out.state = komori::NodeState::kUnknown;
      }
    }
  }
  return out;
}

/// TSUME fork: MultiPV の項目の probeCap / pvProbeCap（立っているときだけ）。refuted / notWithin では、手順の組み立て
/// （F1）の中だけで止まったとき（探索の不詰はそのまま）にしか立たない
std::string ProbeCapFields(const MpvChild& c) {
  std::string s;
  if (c.probe_cap) {
    s += ",\"probeCap\":true";
  }
  if (c.line_probe_cap) {
    s += ",\"pvProbeCap\":true";
  }
  return s;
}

/// TSUME fork: multipv の問い（根は攻方の手番）。根の王手を USI の順に 1 手ずつ 1 問として探索し、1 行の答えを返す
std::string RunMultiPv(Position& pos,
                       StateListPtr& states,
                       const std::string& id,
                       const std::string& sfen,
                       const std::vector<std::string>& moves,
                       std::uint64_t nodes,
                       std::uint64_t multipv,
                       int rulef,
                       bool ufz_allow,
                       const std::string& post,
                       std::int64_t maxlen,
                       bool keep_table) {
  const auto t0 = std::chrono::steady_clock::now();
  const bool root_or = IsPosOrNode(pos);
  const std::string root_sfen = pos.sfen();
  std::ostringstream os;
  os << "{\"id\":" << id;
  if (!root_or) {
    os << ",\"verdict\":\"error\",\"error\":\"multipv needs the attacker to move at the root\"}";
    return os.str();
  }
  if (maxlen == 0) {
    os << ",\"verdict\":\"error\",\"error\":\"maxlen with multipv counts the check: at least 1\"}";
    return os.str();
  }
  // maxlen は根からの手数（王手を含む）。子の局面（王手のあと）では maxlen - 1 手以内
  g_option.root_max_len = maxlen > 0 ? static_cast<std::int32_t>(maxlen - 1) : -1;
  const Color attacker = pos.side_to_move();
  // 根の王手（KomoringHeights の手生成そのもの: OR node の MovePicker）を、USI の文字列の順に
  std::vector<std::pair<std::string, Move>> check_moves;
  komori::g_move_overflow.store(false);
  {
    komori::Node node{pos, true};
    komori::MovePicker mp{node};
    for (const auto& m : mp) {
      check_moves.emplace_back(USI::move(m.move), m.move);
    }
  }
  if (komori::g_move_overflow.load()) {
    os << ",\"verdict\":\"error\",\"error\":\"more than " << komori::kMaxCheckMovesPerNode << " moves at a node\"}";
    return os.str();
  }
  std::sort(check_moves.begin(), check_moves.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<std::string> checks;
  for (const auto& cm : check_moves) {
    checks.push_back(cm.first);
  }

  struct Mate {
    std::string move;
    MpvChild child;
    bool complete{false};
    std::string hand;
    bool ends_pawn_drop{false};
    std::vector<Move> full_pv;
  };
  std::vector<Mate> mates;
  std::vector<std::pair<std::string, MpvChild>> refuted;
  std::vector<std::pair<std::string, MpvChild>> not_within;
  std::vector<std::pair<std::string, MpvChild>> unknown;
  std::vector<std::pair<std::string, std::string>> errors;
  std::vector<std::string> unsearched;
  std::string stop = "all";
  std::uint64_t used = 0;
  std::size_t i = 0;
  for (; i < checks.size(); ++i) {
    if (mates.size() >= multipv) {
      stop = "multipv";
      break;
    }
    auto child_moves = moves;
    child_moves.push_back(checks[i]);
    if (auto e = BatchSetPosition(pos, states, sfen, child_moves)) {
      errors.emplace_back(checks[i], *e);
      continue;
    }
    const Move check = check_moves[i].second;
    auto child = SearchMpvChild(pos, states, nodes, keep_table);
    used += child.total_nodes;
    if (child.overflow) {
      errors.emplace_back(checks[i],
                          "more than " + std::to_string(komori::kMaxCheckMovesPerNode) + " moves at a node");
      continue;
    }
    if (child.state == komori::NodeState::kProven) {
      Mate mt;
      mt.move = checks[i];
      // 手順の復元は予算切れで途中で止まることがあるので、子の局面から並べ直して詰みで終わるかを確かめる
      mt.complete = IsCompleteMatePv(pos, child.pv, false, rulef != 0);
      mt.full_pv.push_back(check);
      mt.full_pv.insert(mt.full_pv.end(), child.pv.begin(), child.pv.end());
      if (mt.complete) {
        mt.hand = HandAfterPv(pos, child.pv, attacker);
        // 手順の終わりの印は、詰みで終わると確かめた手順だけ（途中で切れた手順の最後の手は詰みの手ではない）
        const Move last = mt.full_pv.back();
        mt.ends_pawn_drop = is_drop(last) && move_dropped_piece(last) == PAWN;
      }
      mt.child = std::move(child);
      mates.push_back(std::move(mt));
    } else if ((child.state == komori::NodeState::kDisproven || child.state == komori::NodeState::kRepetition) &&
               !child.depth_cutoff) {
      // 深さの打ち切りは千日手（不詰）として扱われるので、打ち切りがあった探索の不詰は信用しない
      // maxlen があるときは「maxlen 手以内には詰まない」だけ
      (maxlen > 0 ? not_within : refuted).emplace_back(checks[i], std::move(child));
    } else {
      unknown.emplace_back(checks[i], std::move(child));
    }
  }
  for (; i < checks.size(); ++i) {
    unsearched.push_back(checks[i]);
  }
  // 根の局面に戻す
  (void)BatchSetPosition(pos, states, sfen, moves);

  std::string verdict = "unknown";
  if (!mates.empty()) {
    verdict = "mate";
  } else if (stop == "all" && unknown.empty() && errors.empty()) {
    verdict = maxlen > 0 ? "notWithin" : "nomate";
  }
  const auto twin_of = [](const std::string& usi) {
    if (!usi.empty() && usi.back() == '+') {
      return usi.substr(0, usi.size() - 1);
    }
    return usi + "+";
  };

  os << ",\"verdict\":\"" << verdict << "\",\"multipv\":";
  if (multipv == std::numeric_limits<std::uint64_t>::max()) {
    os << "\"all\"";
  } else {
    os << multipv;
  }
  os << ",\"rootOr\":true"
     << ",\"rootSfen\":" << komori::tjson::Quote(root_sfen);
  if (rulef != 0) {
    os << ",\"rulef\":" << rulef;
  }
  if (ufz_allow) {
    os << ",\"ufz\":\"allow\"";
  }
  if (maxlen > 0) {
    os << ",\"maxlen\":" << maxlen;
  }
  os << ",\"checks\":" << checks.size() << ",\"stop\":\"" << stop << "\",\"nodes\":" << used << ",\"mates\":[";
  for (std::size_t k = 0; k < mates.size(); ++k) {
    const auto& mt = mates[k];
    os << (k ? "," : "") << "{\"move\":" << komori::tjson::Quote(mt.move);
    if (rulef == 1) {
      // rulef=1: mateLen は F1 が示した詰みの手数（手順が無くても）。pvLen は載せた手順の長さ（F1 が決まらなければ
      // F2 の手順）
      if (mt.child.f1_yes) {
        os << ",\"mateLen\":" << (mt.child.f1.len + 1);
      }
      if (mt.complete) {
        os << ",\"pvLen\":" << mt.full_pv.size();
      }
    } else if (mt.complete) {
      os << ",\"mateLen\":" << mt.full_pv.size();
    }
    // 最短と言えるのは、MinLength が縮め終えたときか、王手した局面で玉方に応手が無いとき（1 手詰）
    // rulef=1: F1 が小さい手数をすべて退けたときだけ（手順の有無によらない）
    const bool minimal =
        rulef == 1 ? mt.child.f1_yes && mt.child.min_certified
                   : mt.complete && !mt.child.depth_cutoff &&
                         (mt.child.pv.empty() || (post == "MinLength" && mt.child.min_certified));
    os << ",\"lenMinimal\":" << (minimal ? "true" : "false") << ",\"pvComplete\":" << (mt.complete ? "true" : "false")
       << ",\"pv\":[";
    for (std::size_t j = 0; j < mt.full_pv.size(); ++j) {
      os << (j ? "," : "") << "\"" << USI::move(mt.full_pv[j]) << "\"";
    }
    os << "]";
    if (!mt.hand.empty()) {
      os << ",\"hand\":" << komori::tjson::Quote(mt.hand) << ",\"komaAmari\":" << (mt.hand != "-" ? "true" : "false");
    }
    if (mt.complete) {
      os << ",\"endsPawnDrop\":" << (mt.ends_pawn_drop ? "true" : "false");
    }
    const auto twin = twin_of(mt.move);
    for (const auto& other : mates) {
      if (other.move == twin) {
        os << ",\"twin\":" << komori::tjson::Quote(twin);
        break;
      }
    }
    if (rulef == 1) {
      const bool canonical = mt.complete && mt.child.f1_yes && mt.child.f1.canonical && !mt.child.f1.pv.empty();
      os << ",\"pvCanonical\":" << (canonical ? "true" : "false") << ",\"pvNodes\":" << mt.child.f1_nodes;
    } else if (g_canon_mode) {
      os << ",\"pvCanonical\":" << (mt.child.canon_ok ? "true" : "false") << ",\"pvNodes\":" << mt.child.canon_nodes;
    }
    os << ",\"nodes\":" << mt.child.nodes;
    if (mt.child.depth_cutoff) {
      os << ",\"depthCutoff\":true";
    }
    if (mt.child.probe_cap) {
      os << ",\"probeCap\":true";
    }
    if (mt.child.line_probe_cap) {
      os << ",\"pvProbeCap\":true";
    }
    os << "}";
  }
  os << "],\"refuted\":[";
  for (std::size_t k = 0; k < refuted.size(); ++k) {
    os << (k ? "," : "") << "{\"move\":" << komori::tjson::Quote(refuted[k].first)
       << ",\"nodes\":" << refuted[k].second.nodes << ProbeCapFields(refuted[k].second) << "}";
  }
  os << "]";
  if (maxlen > 0) {
    os << ",\"notWithin\":[";
    for (std::size_t k = 0; k < not_within.size(); ++k) {
      os << (k ? "," : "") << "{\"move\":" << komori::tjson::Quote(not_within[k].first)
         << ",\"nodes\":" << not_within[k].second.nodes << ProbeCapFields(not_within[k].second) << "}";
    }
    os << "]";
  }
  os << ",\"unknown\":[";
  for (std::size_t k = 0; k < unknown.size(); ++k) {
    os << (k ? "," : "") << "{\"move\":" << komori::tjson::Quote(unknown[k].first)
       << ",\"nodes\":" << unknown[k].second.nodes;
    if (unknown[k].second.depth_cutoff) {
      os << ",\"depthCutoff\":true";
    }
    if (unknown[k].second.probe_cap) {
      os << ",\"probeCap\":true";
    }
    if (unknown[k].second.line_probe_cap) {
      os << ",\"pvProbeCap\":true";
    }
    os << "}";
  }
  os << "],\"unsearched\":[";
  for (std::size_t k = 0; k < unsearched.size(); ++k) {
    os << (k ? "," : "") << komori::tjson::Quote(unsearched[k]);
  }
  os << "],\"errors\":[";
  for (std::size_t k = 0; k < errors.size(); ++k) {
    os << (k ? "," : "") << "{\"move\":" << komori::tjson::Quote(errors[k].first)
       << ",\"error\":" << komori::tjson::Quote(errors[k].second) << "}";
  }
  os << "],\"ms\":"
     << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() << "}";
  return os.str();
}
}  // namespace

void tsume_batch_cmd(Position& pos, std::istringstream& is, StateListPtr& states) {
  std::uint64_t hash_mb = 1024;
  std::uint64_t default_nodes = 0;
  std::string in_path;
  std::string out_path;
  int rulef_default = 0;
  std::uint64_t threads = 1;
  std::uint64_t probe_floor = komori::detail::kProbeStepsFloor;
  std::uint64_t probe_per_node = komori::detail::kProbeStepsPerNode;
  std::string arg;
  // 例外は使えない（-fno-exceptions）ので、数は DecodeUint で読む
  bool bad_arg = false;
  const auto read_uint = [&](const std::string& val, std::uint64_t& target) {
    if (const auto v = komori::tjson::DecodeUint(val)) {
      target = *v;
    } else {
      bad_arg = true;
    }
  };
  while (!bad_arg && is >> arg) {
    const auto eq = arg.find('=');
    if (eq == std::string::npos) {
      continue;
    }
    const auto key = arg.substr(0, eq);
    const auto val = arg.substr(eq + 1);
    std::uint64_t num = 0;
    if (key == "hash") {
      read_uint(val, hash_mb);
    } else if (key == "nodes") {
      read_uint(val, default_nodes);
    } else if (key == "in") {
      in_path = val;
    } else if (key == "out") {
      out_path = val;
    } else if (key == "rulef") {
      read_uint(val, num);
      rulef_default = num <= 2 ? static_cast<int>(num) : -1;
    } else if (key == "threads") {
      read_uint(val, threads);
      threads = std::max<std::uint64_t>(1, std::min<std::uint64_t>(threads, 512));
    } else if (key == "probefloor") {
      // 置換表を読む仕事の上限（search_monitor.hpp）。既定 256M 歩と 1 局面 256 歩。test_batch が小さくして、短縮や
      // 手順の組み立ての途中で上限に当たる経路を試す（このまとめ流しの間だけ）
      read_uint(val, probe_floor);
    } else if (key == "probepernode") {
      read_uint(val, probe_per_node);
    } else {
      // 知らない引数は誤り（消した引数を黙って無視しない）
      bad_arg = true;
    }
  }
  if (bad_arg) {
    sync_cout << "info string error: bad tsume-batch argument " << arg << sync_endl;
    return;
  }
  if (rulef_default < 0 || rulef_default > 2) {
    sync_cout << "info string error: rulef must be 0, 1 or 2" << sync_endl;
    return;
  }

  // まとめ流しが書き換える USI のオプション（抜けるときに戻す。Threads と USI_Hash は isready で効くので、
  // まとめ流しの値のまま）
  std::vector<std::pair<std::string, std::string>> saved_options;
  for (const char* name : {"PvInterval", "NodesLimit"}) {
    saved_options.emplace_back(name, static_cast<std::string>(Options[name]));
  }
  Options["Threads"] = std::to_string(threads);
  Options["USI_Hash"] = std::to_string(hash_mb);
  Options["PvInterval"] = std::string("0");
  Options["NodesLimit"] = std::string("0");
  komori::detail::g_probe_steps_floor = probe_floor;
  komori::detail::g_probe_steps_per_node = probe_per_node;
  is_ready();
  // eval_options.txt などが Threads を書き換えることがあるので、実際のスレッド数で決める
  if (Threads.size() != threads) {
    sync_cout << "info string error: tsume-batch asked for threads=" << threads << " but the engine has "
              << Threads.size() << " threads after isready (eval_options.txt?)" << sync_endl;
    return;
  }
  // 1 スレッドなので、問いごとの表の消去は使い始めたエントリだけでよい（全体を消したのと同じ中身になる）
  // 使った分だけ消すログは 1 スレッド用（通常表のエントリを作る手に共通のロックが無い）
  g_searcher.SetUsedEntryLog(threads == 1);
  // どの経路で抜けても、まとめ流し用の状態を戻す（ログは 1 スレッド用なので、後の普通の探索に残さない）
  // 問いの規則（ufz、rulef）、手数の上限（maxlen、MultiPV の子の上限）、予算、PostSearchLevel は g_option を通して
  // 探索側（g_searcher）にも写っているので、USI のオプションから読み直して探索側にも渡す。置換表は、規則が変われば
  // 次の探索の始めに消える（KomoringHeights::NewSearch の規則の印）
  struct BatchStateGuard {
    std::vector<std::pair<std::string, std::string>>& saved;
    ~BatchStateGuard() {
      g_searcher.SetUsedEntryLog(false);
      g_batch_mode = false;
      komori::detail::g_probe_steps_floor = komori::detail::kProbeStepsFloor;
      komori::detail::g_probe_steps_per_node = komori::detail::kProbeStepsPerNode;
      for (const auto& [name, value] : saved) {
        Options[name] = value;
      }
      g_option.Reload(Options);
      g_option.silent = false;
      g_option.exact_nodes_limit = false;
      g_option.root_max_len = -1;
      komori::g_rule_f2.store(false);
      g_pawn_drop_mate_legal = false;
      g_searcher.SetOption(g_option);
      g_root_or_override = -1;
      g_canon_mode = false;
      g_f1_mode = false;
      g_graph_mode = false;
      komori::g_rule_f_memo.store(false);
    }
  } batch_state_guard{saved_options};
  g_option.silent = true;
  // 1 ノード単位の打ち切り（時間では切らない）。まとめ流しでは常に入れる（USI のオプションは 2026-12-18 に外した）
  g_option.exact_nodes_limit = true;

  std::ifstream in_file;
  std::ofstream out_file;
  std::istream* in = &std::cin;
  std::ostream* out = &std::cout;
  if (!in_path.empty()) {
    in_file.open(in_path);
    if (!in_file) {
      sync_cout << "info string error: cannot open " << in_path << sync_endl;
      return;
    }
    in = &in_file;
  }
  if (!out_path.empty()) {
    out_file.open(out_path);
    if (!out_file) {
      sync_cout << "info string error: cannot open " << out_path << sync_endl;
      return;
    }
    out = &out_file;
  }

  g_batch_mode = true;
  std::string line;
  while (std::getline(*in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line == "end") {
      break;
    }
    if (line.find_first_not_of(" \t") == std::string::npos) {
      continue;
    }

    std::string id = "null";
    std::string sfen;
    std::vector<std::string> moves;
    std::uint64_t nodes = default_nodes;
    int rulef = rulef_default;
    BatchExtra extra;
    // 例外は使えない（-fno-exceptions）ので、読み取りはどれも誤りを値で返す
    auto error = BatchParse(line, extra, id, sfen, moves, nodes, rulef);
    // 打ち歩詰めの扱いは、問いの手（moves）を読む前に決める（緩めた規則では打ち歩詰めの手も合法）
    g_pawn_drop_mate_legal = !error && extra.ufz_allow;
    if (!error) {
      error = BatchSetPosition(pos, states, sfen, moves);
    }
    if (!error && extra.graph && (rulef != 1 || extra.multipv > 0)) {
      error = std::string{"graph needs rulef=1 and no multipv"};
    }
    if (!error && extra.graph && !IsPosOrNode(pos)) {
      error = std::string{"graph needs an attack root (attacker to move)"};
    }
    if (!error && extra.check_depth > 0 &&
        (extra.multipv > 0 || extra.graph || extra.maxlen >= 0 || extra.canonical || extra.list_moves)) {
      error = std::string{"checkDepth takes no multipv, graph, maxlen, pv or listMoves"};
    }
    if (!error && extra.check_depth > 0 && !IsPosOrNode(pos)) {
      error = std::string{"checkDepth needs an attack root (attacker to move)"};
    }
    g_graph_mode = false;
    if (id.empty()) {
      id = "null";
    }
    if (error) {
      *out << "{\"id\":" << id << ",\"verdict\":\"error\",\"error\":" << komori::tjson::Quote(*error) << "}"
           << std::endl;
      continue;
    }

    if (extra.check_depth > 0) {
      // 王手の続く最大の深さ（check_depth.hpp）。KomoringHeights の探索も置換表も使わない（表は次の問いにそのまま残る）。
      // 規約 F は当てない（無駄合も応手）。打ち歩詰めは ufz に従う
      const auto t0 = std::chrono::steady_clock::now();
      const std::string root_sfen = pos.sfen();
      komori::check_depth::Searcher cd{nodes};
      const auto r = cd.Run(pos, static_cast<std::uint32_t>(extra.check_depth));
      std::ostringstream os;
      os << "{\"id\":" << id << ",\"verdict\":\"checkDepth\",\"rootSfen\":" << komori::tjson::Quote(root_sfen)
         << ",\"plyCap\":" << extra.check_depth << ",\"checks\":" << r.checks
         << ",\"checkPly\":" << (r.checks == 0 ? 0 : 2 * r.checks - 1) << ",\"exact\":" << (r.exact ? "true" : "false")
         << ",\"capped\":" << (r.capped ? "true" : "false") << ",\"budgetOut\":" << (r.budget_out ? "true" : "false")
         << ",\"mate\":" << (r.mate ? "true" : "false") << ",\"nodes\":" << r.nodes << ",\"table\":" << r.table;
      if (extra.ufz_allow) {
        os << ",\"ufz\":\"allow\"";
      }
      os << ",\"ms\":"
         << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() << "}";
      *out << os.str() << std::endl;
      continue;
    }

    // rulef=1（F1 + F2）は、F2 で探索してから rule_f1.hpp で手数と主線を決める（threads=N なら、スレッド 0 の組み立てを
    // ほかのスレッドが表を分け合って手伝う。答えは 1 スレッドと同じ、docs/tsume/mt-line.md）
    komori::g_rule_f2.store(rulef != 0);
    g_option.post_search_level = extra.post == "MinLength"    ? komori::PostSearchLevel::kMinLength
                                 : extra.post == "UpperBound" ? komori::PostSearchLevel::kUpperBound
                                                              : komori::PostSearchLevel::kNone;
    g_canon_mode = extra.canonical;
    // 手順の組み立て（F1、pv=canonical）の予算は問いの nodes（探索と同じ。0 = 上限なし）
    g_canon_budget = nodes;
    g_f1_mode = rulef == 1;
    g_f1_budget = g_canon_budget;
    // listMoves and PV validation also run on the batch caller, outside Thread::search.
    komori::rule_f::ClearFutileMemo();
    komori::g_rule_f_memo.store(g_f1_mode);
    // F2 の判定の覚え: USI_Hash の 1/16（1 エントリ約 48 バイト）。スレッドごとの覚えなので、threads=N ではその 1/N
    komori::g_rule_f_memo_cap.store(std::max<std::size_t>(
        static_cast<std::size_t>((std::max<std::uint64_t>(hash_mb, 16) << 20) / 16 / 48 / threads), std::size_t{1} << 20));
    if (extra.multipv > 0) {
      *out << RunMultiPv(pos, states, id, sfen, moves, nodes, extra.multipv, rulef, extra.ufz_allow, extra.post, extra.maxlen,
                         extra.keep_table)
           << std::endl;
      g_option.root_max_len = -1;
      continue;
    }
    g_option.root_max_len = static_cast<std::int32_t>(extra.maxlen);
    g_graph_mode = extra.graph;
    const bool root_or = IsPosOrNode(pos);
    const std::string root_sfen = pos.sfen();
    // listMoves: 根の手（KomoringHeights の MovePicker、RuleF2 なら無駄合を除いた応手）を USI の順で
    std::vector<std::string> root_moves;
    if (extra.list_moves) {
      komori::Node node{pos, root_or};
      komori::MovePicker mp{node};
      for (const auto& m : mp) {
        root_moves.push_back(USI::move(m.move));
      }
      std::sort(root_moves.begin(), root_moves.end());
    }
    g_option.nodes_limit = nodes == 0 ? std::numeric_limits<std::uint64_t>::max() : nodes;
    g_searcher.SetOption(g_option);
    const auto tc0 = std::chrono::steady_clock::now();
    if (!extra.keep_table) g_searcher.Clear();
    const auto clear_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tc0);
    komori::tt::g_gc_count_regular.store(0);
    komori::tt::g_tt_full_evictions.store(0);
    komori::tt::g_gc_count_repetition.store(0);
    g_search_result = komori::NodeState::kUnknown;

    Search::LimitsType limits;
    limits.mate = INT32_MAX;
    const auto t0 = std::chrono::steady_clock::now();
    Threads.start_thinking(pos, states, limits);
    Threads.main()->wait_for_search_finished();
    const auto t1 = std::chrono::steady_clock::now();

    const auto state = g_search_result;
    const auto searched = Threads.nodes_searched() - g_canon_nodes - g_f1_kh_nodes;
    const bool depth_cutoff = komori::g_depth_cutoff.load();
    std::string verdict = "unknown";
    if (state == komori::NodeState::kProven) {
      verdict = "mate";
    } else if ((state == komori::NodeState::kDisproven || state == komori::NodeState::kRepetition) && !depth_cutoff) {
      // 深さの打ち切りは千日手（不詰）として扱われるので、打ち切りがあった探索の不詰は信用しない
      // maxlen があるときは「maxlen 手以内には詰まない」だけ
      verdict = extra.maxlen >= 0 ? "notWithin" : "nomate";
    }
    // rulef=1: F1 の答え。F2 では maxlen 手以内に詰まなくても F では詰むことがある。決まらなければ、言えることだけ言う。
    // 詰みの答えは F1 の証明で決め、手順があるか（pvComplete）、手数が最短か（mateLenMinimal）は別に言う
    using komori::rule_f1::Tri;
    const bool f1_mate = g_f1_tried && g_f1_result.status == Tri::kYes;
    const bool f1_line = f1_mate && (g_f1_result.len == 0 || !g_f1_result.pv.empty());
    if (f1_mate) {
      verdict = "mate";
    } else if (g_f1_tried && state != komori::NodeState::kProven && g_f1_result.status != Tri::kNo) {
      verdict = "unknown";
    }
    g_option.root_max_len = -1;

    if (komori::g_move_overflow.load()) {
      *out << "{\"id\":" << id << ",\"verdict\":\"error\",\"error\":\"more than " << komori::kMaxCheckMovesPerNode
           << " moves at a node\",\"nodes\":" << searched << "}" << std::endl;
      continue;
    }

    std::ostringstream os;
    os << "{\"id\":" << id << ",\"verdict\":\"" << verdict << "\",\"state\":\"" << BatchStateName(state)
       << "\",\"nodes\":" << searched << ",\"rootOr\":" << (root_or ? "true" : "false")
       << ",\"rootSfen\":" << komori::tjson::Quote(root_sfen);
    if (rulef != 0) {
      os << ",\"rulef\":" << rulef;
    }
    if (extra.ufz_allow) {
      os << ",\"ufz\":\"allow\"";
    }
    if (extra.maxlen >= 0) {
      os << ",\"maxlen\":" << extra.maxlen;
    }
    if (extra.list_moves) {
      os << ",\"rootMoves\":[";
      for (std::size_t k = 0; k < root_moves.size(); ++k) {
        os << (k ? "," : "") << komori::tjson::Quote(root_moves[k]);
      }
      os << "]";
    }
    if ((state == komori::NodeState::kProven || f1_mate) && verdict == "mate") {
      static const std::vector<Move> kNoLine;
      const auto& best = f1_line                                    ? g_f1_result.pv
                         : state != komori::NodeState::kProven      ? kNoLine
                         : g_canon_ok                                ? g_canon_pv
                                                                     : g_searcher.BestMoves();
      // 手順の復元は予算切れで途中で止まることがあるので、根から並べ直して詰みで終わるかを確かめる
      const bool complete = IsCompleteMatePv(pos, best, root_or, rulef != 0);
      if (rulef == 1) {
        // mateLen: F1 が示した詰みの手数（mateLenMinimal なら最短）。pvLen: 載せた手順の長さ（F1 の主線が予算切れなら
        // F2 の手順で、F の手数ではない）
        if (f1_mate) {
          os << ",\"mateLen\":" << g_f1_result.len;
        }
        if (complete) {
          os << ",\"pvLen\":" << best.size();
        }
      } else if (complete) {
        os << ",\"mateLen\":" << best.size();
      }
      os << ",\"pvComplete\":" << (complete ? "true" : "false") << ",\"pv\":[";
      for (std::size_t i = 0; i < best.size(); ++i) {
        os << (i ? "," : "") << "\"" << USI::move(best[i]) << "\"";
      }
      os << "]";
      if (rulef == 1) {
        // F の手数は、小さい手数をすべて退けたときだけ最短。主線は Rust の designated_main_line と同じ選び方
        os << ",\"mateLenMinimal\":" << (f1_mate && g_f1_result.minimal ? "true" : "false")
           << ",\"pvCanonical\":" << (complete && f1_line && g_f1_result.canonical ? "true" : "false")
           << ",\"pvNodes\":" << g_f1_nodes;
      } else if (extra.post == "MinLength") {
        os << ",\"mateLenMinimal\":"
           << (complete && g_searcher.MinLengthCertified() && !depth_cutoff ? "true" : "false");
      }
      if (g_canon_mode && rulef != 1) {
        os << ",\"pvCanonical\":" << (g_canon_ok ? "true" : "false") << ",\"pvNodes\":" << g_canon_nodes;
      }
    } else if (rulef == 1 && g_f1_tried) {
      // F1 が走って詰みと言えなかった（maxlen の問いなど）: F1 の局面数
      os << ",\"pvNodes\":" << g_f1_nodes;
    }
    if (g_graph_mode) {
      // 解のグラフ（docs/tsume/graph.md）: 作れたら solution、作れなければその理由。graphNodes は組み立ての局面数
      // （pvNodes にも nodes にも入らない）
      os << ",\"graphNodes\":" << g_graph_req.nodes;
      if (g_graph_req.built && verdict == "mate") {
        os << ",\"graphSize\":" << g_graph_req.graph_nodes << ",\"solution\":" << g_graph_req.json;
      } else {
        // noMate は不詰と言えたときだけ（F1 の前に探索が未決で止まった問いは noF1）
        const std::string why = !g_graph_req.error.empty() ? g_graph_req.error
                                : verdict == "nomate"        ? std::string{"noMate"}
                                : !g_f1_tried                ? std::string{"noF1"}
                                : verdict != "mate"          ? std::string{"noMate"}
                                                             : std::string{"noCanonicalLine"};
        os << ",\"graphError\":" << komori::tjson::Quote(why);
      }
    }
    if (depth_cutoff) {
      os << ",\"depthCutoff\":true";
    }
    if (g_searcher.ProbeCapped()) {
      // 置換表を読む仕事の上限で止まった（局面数の予算は残っている）。答えは同じところでの予算切れと同じ
      os << ",\"probeCap\":true";
    }
    if (g_searcher.LineProbeCapped()) {
      // そのうち、手順の組み立て（F1、pv=canonical）の中で止まった（組み立ての予算切れと同じ）
      os << ",\"pvProbeCap\":true";
    }
    if (g_recon_overflow) {
      // 手順の組み立て（F1、主線）だけが読んだ局面で手の数の上限を越えた。答えは探索のまま、手順は主線でない
      os << ",\"pvOverflow\":true";
    }
    os << ",\"gc\":" << komori::tt::g_gc_count_regular.load()
       << ",\"gcRep\":" << komori::tt::g_gc_count_repetition.load() << ",\"clearMs\":" << clear_ms.count();
    if (const auto evictions = komori::tt::g_tt_full_evictions.load(); evictions > 0) {
      // 通常表が空きなく埋まり、エントリを捨てて作った回数（表が小さすぎる印）
      os << ",\"ttFull\":" << evictions;
    }
    os << ",\"ms\":" << std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count() << "}";
    *out << os.str() << std::endl;
  }
  g_searcher.SetUsedEntryLog(false);
  g_batch_mode = false;
}


#endif  // USER_ENGINE

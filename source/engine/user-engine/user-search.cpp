#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>

#include "../../usi.h"
#include "komoring_heights.hpp"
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
/// TSUME fork: 探索のあとに証明書を作るか、その予算、結果
bool g_cert_mode = false;
std::uint64_t g_cert_nodes = 0;
std::uint64_t g_cert_steps = 0;
std::uint64_t g_cert_oracle = 0;
komori::CertificateResult g_cert_result;
double g_cert_ms = 0;

/// 局面が OR node っぽいかどうかを調べる。困ったら OR node として処理する。
bool IsPosOrNode(const Position& root_pos) {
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
  komori::g_rule_f2.store(g_option.rule_f2);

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

  g_searcher.NewSearch(rootPos, is_root_or_node);
  Threads.start_searching();
  Thread::search();
  Threads.stop = true;
  Threads.wait_for_search_finished();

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
  const auto result = g_searcher.Search(rootPos, IsPosOrNode(rootPos));
  if (id() == 0) {
    g_search_result = result;
    if (g_cert_mode && Threads.size() == 1) {
      const auto t0 = std::chrono::steady_clock::now();
      g_cert_result =
          g_searcher.BuildCertificate(rootPos, IsPosOrNode(rootPos), result, g_cert_nodes, g_cert_steps, g_cert_oracle);
      g_cert_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
  }
}

// ---------------------------------------------------------------------------
// TSUME fork: batch mode
//
//   tsume-batch [hash=<MB>] [nodes=<default budget>] [post=None|UpperBound|MinLength] [in=<path>] [out=<path>]
//               [rulef=0|2] [threads=<N>] [clearlog=1|0] [cert=0|1] [certnodes=<extra nodes>] [certsteps=<builder
//               steps>] [certoracle=<nodes per nm2 query>]
//
// Reads one JSON object per line (stdin or in=), answers one JSON object per line (stdout or out=), until EOF or a
// line "end". Each question is searched with 1 thread, an exact node limit, and a cleared transposition table, so the
// answer depends only on the question (and the hash size).
//
// Input fields : "id" (any JSON value, echoed; "qid" also accepted), "sfen" + optional "moves" (array of USI moves)
//                or "position" (the USI position command without the word "position"), optional "nodes"
//                (budget, 0 = unlimited), optional "rulef" (0 or 2: rule F2, futile interpositions are no replies),
//                optional "cert", "certNodes", "certSteps", "certOracle" (override the batch arguments).
// Output fields: "id", "verdict" ("mate" | "nomate" | "unknown" | "error"), "state" (root NodeState), "nodes",
//                "rootOr", "pv" and "pvComplete" (mate only; the PV is replayed from the root and is complete when
//                every move is legal and it ends in mate, under rule F2 when rulef=2), "mateLen" (mate with a complete
//                PV only), "mateLenMinimal" (post=MinLength only: true when the shortening finished, i.e. no budget
//                stop and no depth cutoff), "depthCutoff" (true when the search reached the depth limit 4000; that
//                cutoff counts as a repetition, so a nomate answer becomes "unknown"), "gc"/"gcRep" (GC calls of the
//                regular / repetition table), "ttFull" (only when > 0: entries evicted because the regular table had
//                no free slot, a sign that the hash is too small), "clearMs" (TT clear before the question), "ms" (wall
//                time, not deterministic), "error". With cert=1 (or "cert": true in the question): "cert" = {"kind",
//                "built", "certificate", "positions", "choices", "bytes", "steps", "searchNodes", "maxDepth", "reason",
//                "ms"} for mate / nomate answers.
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
std::optional<std::string> ValidateSfen(const std::string& sfen) {
  std::istringstream fields(sfen);
  std::string board, side, hand;
  fields >> board >> side >> hand;
  int ranks = 1;
  int files = 0;
  bool promoted = false;
  int kings = 0;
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
    } else if (std::string{"PLNSBRGKplnsbrgk"}.find(c) != std::string::npos) {
      if (promoted && std::string{"GKgk"}.find(c) != std::string::npos) {
        return std::string{"bad sfen board"};
      }
      kings += (c == 'K' || c == 'k') ? 1 : 0;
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
  if (kings == 0) {
    return std::string{"bad sfen: no king"};
  }
  if (side != "b" && side != "w") {
    return std::string{"bad sfen side"};
  }
  if (hand != "-") {
    for (const char c : hand) {
      if (!(c >= '0' && c <= '9') && std::string{"PLNSBRGplnsbrg"}.find(c) == std::string::npos) {
        return std::string{"bad sfen hand"};
      }
    }
  }
  return std::nullopt;
}

std::optional<std::string> BatchSetPosition(Position& pos,
                                            StateListPtr& states,
                                            const std::string& sfen,
                                            const std::vector<std::string>& moves) {
  std::istringstream fields(sfen);
  std::string f;
  int nf = 0;
  while (fields >> f) {
    ++nf;
  }
  if (nf < 3) {
    return std::string{"bad sfen"};
  }
  if (auto e = ValidateSfen(sfen)) {
    return e;
  }
  states = StateListPtr(new StateList(1));
  pos.set(sfen, &states->back(), Threads.main());
  for (const auto& token : moves) {
    const Move m = USI::to_move(pos, token);
    if (m == MOVE_NONE || m == MOVE_NULL || m == MOVE_RESIGN || m == MOVE_WIN) {
      return "illegal move " + token;
    }
    states->emplace_back();
    pos.do_move(m, states->back());
  }
  Threads.main()->game_root_sfen = sfen;
  Threads.main()->moves_from_game_root.clear();
  return std::nullopt;
}

/// 1 行の問いを読む。失敗したら理由を返す。
std::optional<std::string> BatchParse(const std::string& line,
                                      std::string& id,
                                      std::string& sfen,
                                      std::vector<std::string>& moves,
                                      std::uint64_t& nodes,
                                      bool& cert,
                                      int& rulef,
                                      std::uint64_t& cert_nodes,
                                      std::uint64_t& cert_steps,
                                      std::uint64_t& cert_oracle) {
  std::map<std::string, std::string> obj;
  if (!komori::tjson::ParseObject(line, obj)) {
    return std::string{"bad json"};
  }
  {
    // id はそのまま返すので、文字列（引用し直す）か数・true・false・null だけ受け付ける
    const std::string raw = obj.count("id") ? obj["id"] : obj.count("qid") ? obj["qid"] : std::string{};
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
    if (!v || (*v != 0 && *v != 2)) {
      return std::string{"bad rulef (0 or 2)"};
    }
    rulef = static_cast<int>(*v);
  }
  if (obj.count("cert")) {
    cert = (obj["cert"] == "true" || obj["cert"] == "1");
  }
  // 証明書を作る予算（問いごとに上書き）: certNodes（追加の探索ノード）、certSteps（作る手順の数）、certOracle
  for (const auto& [name, target] : {std::pair<const char*, std::uint64_t*>{"certNodes", &cert_nodes},
                                     std::pair<const char*, std::uint64_t*>{"certSteps", &cert_steps},
                                     std::pair<const char*, std::uint64_t*>{"certOracle", &cert_oracle}}) {
    if (obj.count(name)) {
      const auto v = komori::tjson::DecodeUint(obj[name]);
      if (!v) {
        return std::string{"bad "} + name;
      }
      *target = *v;
    }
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
  if (obj.count("position")) {
    const auto v = komori::tjson::DecodeString(obj["position"]);
    if (!v) {
      return std::string{"bad position"};
    }
    std::istringstream ps(*v);
    std::string token;
    ps >> token;
    if (token == "startpos") {
      sfen = SFEN_HIRATE;
      ps >> token;  // "moves"
    } else {
      if (token != "sfen") {
        sfen += token + " ";
      }
      while (ps >> token && token != "moves") {
        sfen += token + " ";
      }
    }
    while (ps >> token) {
      moves.push_back(token);
    }
    return std::nullopt;
  }
  return std::string{"no sfen"};
}
}  // namespace

void tsume_batch_cmd(Position& pos, std::istringstream& is, StateListPtr& states) {
  std::uint64_t hash_mb = 1024;
  std::uint64_t default_nodes = 0;
  std::string post = "None";
  std::string in_path;
  std::string out_path;
  bool cert_default = false;
  std::uint64_t cert_nodes = 10000000;
  std::uint64_t cert_steps = 1000000;
  std::uint64_t cert_oracle = 200000;
  int rulef_default = 0;
  bool clear_log = true;
  std::uint64_t threads = 1;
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
    } else if (key == "post") {
      // Full は MinLength の別名（以前の説明の名前）。ほかの名前は誤り（エンジンは知らない名前を None にしてしまう）
      post = val == "Full" ? std::string("MinLength") : val;
      if (post != "None" && post != "UpperBound" && post != "MinLength") {
        bad_arg = true;
      }
    } else if (key == "in") {
      in_path = val;
    } else if (key == "out") {
      out_path = val;
    } else if (key == "cert") {
      cert_default = (val == "1" || val == "true");
    } else if (key == "certnodes") {
      read_uint(val, cert_nodes);
    } else if (key == "certsteps") {
      read_uint(val, cert_steps);
    } else if (key == "certoracle") {
      read_uint(val, cert_oracle);
    } else if (key == "rulef") {
      read_uint(val, num);
      rulef_default = num == 0 || num == 2 ? static_cast<int>(num) : -1;
    } else if (key == "threads") {
      read_uint(val, threads);
      threads = std::max<std::uint64_t>(1, std::min<std::uint64_t>(threads, 512));
    } else if (key == "clearlog") {
      clear_log = (val == "1" || val == "true");
    }
  }
  if (bad_arg) {
    sync_cout << "info string error: bad tsume-batch argument " << arg << sync_endl;
    return;
  }
  if (rulef_default != 0 && rulef_default != 2) {
    sync_cout << "info string error: rulef must be 0 or 2" << sync_endl;
    return;
  }

  Options["Threads"] = std::to_string(threads);
  Options["USI_Hash"] = std::to_string(hash_mb);
  Options["PvInterval"] = std::string("0");
  Options["PostSearchLevel"] = post;
  Options["NodesLimit"] = std::string("0");
  Options["ExactNodesLimit"] = std::string("true");
  is_ready();
  // eval_options.txt などが Threads を書き換えることがあるので、実際のスレッド数で決める
  if (Threads.size() != threads) {
    sync_cout << "info string error: tsume-batch asked for threads=" << threads << " but the engine has "
              << Threads.size() << " threads after isready (eval_options.txt?)" << sync_endl;
    return;
  }
  // 1 スレッドなので、問いごとの表の消去は使い始めたエントリだけでよい（全体を消したのと同じ中身になる）
  // 使った分だけ消すログは 1 スレッド用（通常表のエントリを作る手に共通のロックが無い）
  g_searcher.SetUsedEntryLog(clear_log && threads == 1);
  // どの経路で抜けても、まとめ流し用の状態を戻す（ログは 1 スレッド用なので、後の普通の探索に残さない）
  struct BatchStateGuard {
    ~BatchStateGuard() {
      g_searcher.SetUsedEntryLog(false);
      g_batch_mode = false;
    }
  } batch_state_guard;
  g_option.silent = true;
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
    bool cert = cert_default;
    int rulef = rulef_default;
    std::uint64_t q_cert_nodes = cert_nodes;
    std::uint64_t q_cert_steps = cert_steps;
    std::uint64_t q_cert_oracle = cert_oracle;
    // 例外は使えない（-fno-exceptions）ので、読み取りはどれも誤りを値で返す
    auto error = BatchParse(line, id, sfen, moves, nodes, cert, rulef, q_cert_nodes, q_cert_steps, q_cert_oracle);
    if (!error) {
      error = BatchSetPosition(pos, states, sfen, moves);
    }
    if (id.empty()) {
      id = "null";
    }
    if (error) {
      *out << "{\"id\":" << id << ",\"verdict\":\"error\",\"error\":" << komori::tjson::Quote(*error) << "}"
           << std::endl;
      continue;
    }

    const bool root_or = IsPosOrNode(pos);
    const std::string root_sfen = pos.sfen();
    g_option.nodes_limit = nodes == 0 ? std::numeric_limits<std::uint64_t>::max() : nodes;
    g_option.rule_f2 = (rulef == 2);
    komori::g_rule_f2.store(g_option.rule_f2);
    g_searcher.SetOption(g_option);
    const auto tc0 = std::chrono::steady_clock::now();
    g_searcher.Clear();
    const auto clear_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tc0);
    komori::tt::g_gc_count_regular.store(0);
    komori::tt::g_tt_full_evictions.store(0);
    komori::tt::g_gc_count_repetition.store(0);
    g_search_result = komori::NodeState::kUnknown;
    // 証明書は TSUME の検査器の規約（無駄合も応手）で作るので、無駄合を除いた探索からは作れない
    g_cert_mode = cert && rulef == 0 && threads == 1;
    g_cert_nodes = q_cert_nodes;
    g_cert_steps = q_cert_steps;
    g_cert_oracle = q_cert_oracle;
    g_cert_result = komori::CertificateResult{};
    g_cert_ms = 0;

    komori::g_move_overflow.store(false);
    komori::g_depth_cutoff.store(false);
    Search::LimitsType limits;
    limits.mate = INT32_MAX;
    const auto t0 = std::chrono::steady_clock::now();
    Threads.start_thinking(pos, states, limits);
    Threads.main()->wait_for_search_finished();
    const auto t1 = std::chrono::steady_clock::now();

    const auto state = g_search_result;
    const auto searched = Threads.nodes_searched() - g_cert_result.search_nodes;
    const bool depth_cutoff = komori::g_depth_cutoff.load();
    std::string verdict = "unknown";
    if (state == komori::NodeState::kProven) {
      verdict = "mate";
    } else if ((state == komori::NodeState::kDisproven || state == komori::NodeState::kRepetition) && !depth_cutoff) {
      // 深さの打ち切りは千日手（不詰）として扱われるので、打ち切りがあった探索の不詰は信用しない
      verdict = "nomate";
    }

    if (cert && (rulef != 0 || threads != 1) && (verdict == "mate" || verdict == "nomate")) {
      g_cert_result.kind = verdict == "mate" ? "m1" : "nm2";
      g_cert_result.built = false;
      g_cert_result.reason = rulef != 0 ? "certificates need rulef=0" : "certificates need threads=1";
    }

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
    if (state == komori::NodeState::kProven) {
      const auto& best = g_searcher.BestMoves();
      // 手順の復元は予算切れで途中で止まることがあるので、根から並べ直して詰みで終わるかを確かめる
      const bool complete = IsCompleteMatePv(pos, best, root_or, rulef == 2);
      if (complete) {
        os << ",\"mateLen\":" << best.size();
      }
      os << ",\"pvComplete\":" << (complete ? "true" : "false") << ",\"pv\":[";
      for (std::size_t i = 0; i < best.size(); ++i) {
        os << (i ? "," : "") << "\"" << USI::move(best[i]) << "\"";
      }
      os << "]";
      if (post == "MinLength") {
        os << ",\"mateLenMinimal\":"
           << (complete && g_searcher.MinLengthCertified() && !depth_cutoff ? "true" : "false");
      }
    }
    if (depth_cutoff) {
      os << ",\"depthCutoff\":true";
    }
    if (cert && !g_cert_result.kind.empty()) {
      const auto& c = g_cert_result;
      os << ",\"cert\":{\"kind\":\"" << c.kind << "\",\"built\":" << (c.built ? "true" : "false");
      if (c.built) {
        os << ",\"certificate\":" << komori::tjson::Quote(c.certificate);
      } else {
        os << ",\"reason\":" << komori::tjson::Quote(c.reason);
      }
      if (!c.method.empty()) {
        os << ",\"method\":\"" << c.method << "\"";
      }
      os << ",\"positions\":" << c.positions << ",\"choices\":" << c.choices << ",\"bytes\":" << c.bytes
         << ",\"steps\":" << c.steps << ",\"searchNodes\":" << c.search_nodes << ",\"maxDepth\":" << c.max_depth
         << ",\"ms\":" << static_cast<std::uint64_t>(g_cert_ms) << "}";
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

// TSUME fork (debug): tsume-describe [verbose=1] -- reads {"sfen", "certificate"} per line from stdin and prints what
// the certificate proves under this engine's move generation (the same rules as TSUME's checker).
void tsume_describe_cmd(std::istringstream& is) {
  bool verbose = false;
  std::string arg;
  while (is >> arg) {
    if (arg == "verbose=1") {
      verbose = true;
    }
  }
  is_ready();
  std::string line;
  while (std::getline(std::cin, line)) {
    if (line == "end") {
      break;
    }
    std::map<std::string, std::string> obj;
    if (!komori::tjson::ParseObject(line, obj) || !obj.count("sfen") || !obj.count("certificate")) {
      std::cout << "bad line" << std::endl;
      continue;
    }
    const auto sfen = komori::tjson::DecodeString(obj["sfen"]);
    const auto cert = komori::tjson::DecodeString(obj["certificate"]);
    if (!sfen || !cert) {
      std::cout << "bad line" << std::endl;
      continue;
    }
    std::cout << komori::DescribeCertificate(*sfen, *cert, verbose) << std::endl;
  }
}

#endif  // USER_ENGINE

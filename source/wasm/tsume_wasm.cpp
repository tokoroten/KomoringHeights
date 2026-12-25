// TSUME fork: the entry point of the WebAssembly build (README.md in this directory).  It takes the place of main.cpp:
// no USI loop, one question in, one answer out, both JSON lines of tsume-batch (user-search.cpp).
#include <emscripten/emscripten.h>

#include <iostream>
#include <sstream>
#include <string>

#include "../bitboard.h"
#include "../evaluate.h"
#include "../misc.h"
#include "../position.h"
#include "../search.h"
#include "../thread.h"
#include "../usi.h"

void tsume_batch_cmd(Position& pos, std::istringstream& is, StateListPtr& states);

namespace {
bool g_ready = false;
std::string g_answer;

void Initialize() {
  if (g_ready) {
    return;
  }
  USI::init(Options);
  Bitboards::init();
  Position::init();
  Search::init();
  Threads.set(1);
  Eval::init();
  g_ready = true;
}
}  // namespace

extern "C" {
/// `question` is one JSON line of tsume-batch.  The return value is its JSON answer, valid until the next call.  Every
/// call starts the batch command anew, so an answer depends on the question and on `hash_mb` only.
EMSCRIPTEN_KEEPALIVE const char* tsume_ask(const char* question, int hash_mb) {
  Initialize();
  std::istringstream in(std::string(question) + "\n");
  std::ostringstream out;
  std::istringstream args("hash=" + std::to_string(hash_mb));
  std::streambuf* const cin_buf = std::cin.rdbuf(in.rdbuf());
  std::streambuf* const cout_buf = std::cout.rdbuf(out.rdbuf());
  std::cin.clear();
  {
    Position pos;
    StateListPtr states(new StateList(1));
    tsume_batch_cmd(pos, args, states);
  }
  std::cin.rdbuf(cin_buf);
  std::cout.rdbuf(cout_buf);
  // The engine may print "info string" lines before the answer.
  std::istringstream lines(out.str());
  std::string line;
  g_answer.clear();
  while (std::getline(lines, line)) {
    if (!line.empty() && line[0] == '{') {
      g_answer = line;
    }
  }
  if (g_answer.empty()) {
    g_answer = "{\"id\":null,\"verdict\":\"error\",\"error\":\"no answer\"}";
  }
  return g_answer.c_str();
}
}

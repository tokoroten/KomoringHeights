// Link with the USER_ENGINE objects except main.cpp. No GoogleTest dependency.
#include "../source/search.h"
#include "../source/thread.h"
#include "../source/usi.h"
#include "../source/engine/user-engine/komoring_heights.hpp"
#include "../source/engine/user-engine/thread_initialization.hpp"

#include <iostream>
#include <thread>

int main() {
  using namespace komori;
  static_assert(kDepthMaxMateLen - 1 == kDepthMaxMateLen);
  static_assert(MateLen{3999} - 1 == MateLen{3998});
  USI::init(Options);
  Bitboards::init();
  Position::init();
  Search::init();
  Threads.set(1);
  PathKeyInit();
  InitializeThread(0, 1);
  int failures = 0;
  auto check = [&](bool ok, const char* name) {
    std::cout << name << (ok ? " PASS" : " FAIL") << std::endl;
    failures += !ok;
  };
  {
    Position p;
    StateInfo si;
    p.set("k8/1G7/9/9/9/9/9/9/9 w - 1", &si, Threads.main());
    Node node{p, false, 0, kDepthMax};
    tt::TranspositionTable table;
    table.Resize(1);
    Threads.main()->nodes = 0;
    LocalExpansion expansion{table, node, kDepthMaxMateLen, true};
    check(!expansion.empty() && Threads.nodes_searched() == 0, "NoSpeculativeMoveAtDepthLimit");
  }
  Threads.set(0);
  InitializeThread(1, 2);
  const auto values = detail::tl_pt_values;
  const auto defense = detail::tl_dfpn_plus_parameters.or_defense;
  const auto interval = tt::detail::tt_noise_interval;
  InitializeThread(1, 2);
  check(values == detail::tl_pt_values && defense == detail::tl_dfpn_plus_parameters.or_defense &&
            interval == 6 && interval == tt::detail::tt_noise_interval,
        "RepeatHelperInitialization");

  tt::RegularTable table;
  table.Resize(668);
  for (int i = 1; i < 668; i += 2) table.begin()[i].Init(i, HAND_ZERO);
  check(table.CalculateHashRate() == 1.0, "OddSlotsTriggerGC");
  table.CollectGarbage(0.5);
  check(table.CalculateHashRate() == 0.0, "GCWithoutEvenSlots");
  table.Resize(1);
  table.begin()->Init(1, HAND_ZERO);
  table.CollectGarbage(0.5);
  check(table.CalculateHashRate() == 0.0, "GCOneSlot");

  // Run under ThreadSanitizer where available. This models NoteUsed
  // racing with CompactEntries while single-thread logging is disabled.
  tt::UsedIndexLog log;
  log.SetEnabled(false);
  log.SetLimit(8, 64);
  log.Reset();
  std::thread writer([&] {
    for (int i = 0; i < 10000; ++i) log.Overflow();
  });
  for (int i = 0; i < 10000; ++i) log.Add(i % 64);
  writer.join();
  check(!log.Usable() && log.Indices().empty(), "DisabledLogDuringGC");
  // Updating a path refreshes its generation without counting as a new
  // insertion. Even the normal 20-generation layout can fill completely.
  tt::RepetitionTable paths{20};
  for (Key i = 1; i <= 20; ++i) {
    for (Key j = 1; j <= i; ++j) paths.Insert(j, 1, MateLen{3});
  }
  check(paths.Contains(20, MateLen{3}).has_value(), "FullRepetitionHit");
  check(!paths.Contains(21, MateLen{3}) && !paths.Contains(20, MateLen{5}), "FullRepetitionMiss");
  paths.Insert(21, 1, MateLen{3});
  check(paths.Contains(21, MateLen{3}).has_value(), "FullRepetitionInsert");
  paths.Clear();
  check(!paths.Contains(21, MateLen{3}), "FullRepetitionClear");
  return failures != 0;
}

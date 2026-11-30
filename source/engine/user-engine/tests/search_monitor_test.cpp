#include <gtest/gtest.h>

#include <limits>

#include "../../../search.h"
#include "../../../thread.h"
#include "../search_monitor.hpp"

namespace {
class SearchMonitorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    Search::Limits.mate = 0;
    Search::Limits.movetime = 0;
    Threads.stop = false;
    Threads.main()->nodes = 0;
  }

  void TearDown() override { Threads.main()->nodes = 0; }
};
}  // namespace

TEST_F(SearchMonitorTest, StopsExactlyAtNodesLimit) {
  komori::SearchMonitor monitor;
  monitor.NewSearch(1024, 1000, 334);

  Threads.main()->nodes = 333;
  EXPECT_FALSE(monitor.ShouldStop());

  Threads.main()->nodes = 334;
  EXPECT_TRUE(monitor.ShouldStop());
  // 一度止まったら止まったまま
  EXPECT_TRUE(monitor.ShouldStop());
}

TEST_F(SearchMonitorTest, NoNodesLimit) {
  komori::SearchMonitor monitor;
  monitor.NewSearch(1024, 1000, std::numeric_limits<std::uint64_t>::max());

  Threads.main()->nodes = 334;
  EXPECT_FALSE(monitor.ShouldStop());
}

TEST_F(SearchMonitorTest, NewSearchResetsStop) {
  komori::SearchMonitor monitor;
  monitor.NewSearch(1024, 1000, 10);
  Threads.main()->nodes = 10;
  EXPECT_TRUE(monitor.ShouldStop());

  Threads.main()->nodes = 0;
  monitor.NewSearch(1024, 1000, 10);
  EXPECT_FALSE(monitor.ShouldStop());
}

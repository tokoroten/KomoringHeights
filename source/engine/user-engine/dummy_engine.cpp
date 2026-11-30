#include "../../extra/all.h"

void user_test(Position&, std::istringstream&) {}
void USI::extra_option(USI::OptionsMap&) {}
void Search::init() {}
void Search::clear() {}
void MainThread::search() {}
void Thread::search() {}
// TSUME fork: usi.cpp の tsume-batch / tsume-describe コマンド（本体は user-search.cpp）
void tsume_batch_cmd(Position&, std::istringstream&, StateListPtr&) {}
void tsume_describe_cmd(std::istringstream&) {}

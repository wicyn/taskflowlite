/// @brief 为 topology.hpp 独立翻译单元提供有效的 Executor。
#include "../taskflowlite/taskflowlite.hpp"
#include "../tools/run_program.hpp"

void check_topology_header(tfl::Executor& executor);

static int run_topology_check() {
    tfl::Executor executor(1);
    check_topology_header(executor);
    return 0;
}

int main() {
    return tfl_tools::run_program(run_topology_check);
}

/// @file 12_loop_workflow.cpp
/// @brief 演示如何利用 Jump 节点构建合法的带环拓扑（状态机/循环迭代）

#include "../tools/run_program.hpp"
#include "../taskflowlite/taskflowlite.hpp"
#include <iostream>
#include <syncstream>

static int run_example() {
    tfl::Flow flow;

    int current_epoch = 0;
    const int max_epochs = 5;
    double accuracy = 0.0;
    int saves = 0;

    // 1. 初始化任务
    tfl::Task init = flow.emplace([]{
                             std::osyncstream(std::cout) << "[1. Init] Loading dataset and initializing model weights...\n";
                         }).name("Init");

    // 2. 核心训练任务 (被循环的主体)
    tfl::Task train = flow.emplace([&]{
                              current_epoch++;
                              std::osyncstream(std::cout) << "[2. Train] Running Epoch " << current_epoch << "/" << max_epochs << "...\n";
                              accuracy += 0.15; // 模拟精度提升
                          }).name("Train");

    // 3. 评估任务
    tfl::Task evaluate = flow.emplace([&]{
                                 std::osyncstream(std::cout) << "[3. Evaluate] Current Model Accuracy: " << (accuracy * 100) << "%\n";
                             }).name("Evaluate");

    // 4. 条件跳转任务 (这是一个 Jump 类型的节点)
    tfl::Task check_and_jump = flow.emplace([&](tfl::Jump& jump_ctrl) {
                                       if (accuracy < 0.8 && current_epoch < max_epochs) {
                                           std::osyncstream(std::cout) << "[4. Check] Accuracy not met criteria. Jumping back to Train...\n\n";
                                           jump_ctrl.select(0);
                                       } else {
                                           std::osyncstream(std::cout) << "[4. Check] Training finished! Criteria met or max epochs reached.\n\n";
                                           jump_ctrl.select(1);
                                       }
                                   }).name("CheckAndJump");

    // 5. 导出与保存模型
    tfl::Task save_model = flow.emplace([&saves]{
                                   ++saves;
                                   std::osyncstream(std::cout) << "[5. Save] Exporting model to ONNX format...\n";
                               }).name("SaveModel");

    // ========================================================================
    //  拓扑编排 (Topology Orchestration)
    // ========================================================================

    init.precede(train);
    train.precede(evaluate);
    evaluate.precede(check_and_jump);

    // Jump 按连边顺序选择后继，0 回到训练，1 保存模型并结束。
    check_and_jump.precede(train, save_model);

    // ========================================================================
    //  执行与验证
    // ========================================================================

    std::osyncstream(std::cout) << "=== Starting Loop Workflow ===\n";
    tfl::Executor executor(4);
    executor.async(flow).get();

    return current_epoch == max_epochs && saves == 1 ? 0 : 1;
}

int main() {
    return tfl_tools::run_program(run_example);
}

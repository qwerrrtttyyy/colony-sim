#pragma once
// ============================================================
// LuaTuning.hpp —— 进程内 Lua 沙箱（热更新脚本引擎）
//
// 为什么是 Lua：游戏本体 .text 532K；vendor 裁剪版 Lua .text 175K（链接增量
// 189K，36%），Node 二进制 121M（206 倍），QuickJS .text 962K（1.8 倍）。
// Lua 是唯一「引擎比游戏小」且能真实执行脚本的选项。
//
// 沙箱约束：
//   - 只开 base / math / table 三个库，不编 io / os / package / debug / coroutine
//   - base 中 load / loadfile / dofile / require / print 等置 nil
//   - 自定义 allocator：总分配上限 4 MiB
//   - 指令数 hook：上限 200000 条指令，死循环立即中断（无需 fork/kill）
//   - 脚本只能返回一个 tuning 表；字段读取后仍走 parseTuningText 的
//     白名单 + 硬范围 + 原子替换校验，不另开一套规则
// ============================================================
#include <col/Tuning.hpp>

namespace col {

// 执行 path 里的 Lua 脚本，取全局 `tuning` 表并转成 "key: value" 文本，
// 再交给 parseTuningText 校验。失败时 out 保持不变，err 给出原因。
bool runLuaTuning(const std::string& path, TuningParams& out, std::string& err,
                  size_t memoryLimitBytes = 4ull * 1024 * 1024,
                  uint64_t instructionLimit = 200000);

} // namespace col

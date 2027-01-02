#pragma once
// ============================================================
// Tuning.hpp —— 热更新脚本（JS 子集 / 可选 Node 引擎）
//
// 设计约束：
//   1) 零第三方依赖：默认用极小的 JS 对象字面量解析器读 scripts/tuning.js；
//      --script-engine node 时才 fork/exec 真实执行 JS（带超时与输出上限）。
//   2) 白名单 + 硬范围 + 原子替换：脚本只能在安全区间内调参，
//      解析/执行失败保留上一版参数，绝不把半成品写进模拟。
//   3) 默认值逐项等于加固前的常量，保证确定性指纹不因启用热更新而漂移。
// ============================================================
#include <cstdint>
#include <string>

namespace col {

inline constexpr size_t MAX_SCRIPT_BYTES = 64 * 1024;

struct TuningParams {
    // 效用 AI 重估周期（模拟秒）与按 id 错峰步长
    float aiEvalInterval = 0.45f;
    float aiEvalStagger = 0.04f;
    // 预算制 A*：每 tick 扩展预算 / 排队上界
    int pathBudgetPerTick = 6000;
    int pathQueueLimit = 4096;
    // 事件日志环形容量
    int logCapacity = 12;
    // 服务层：只读 API 令牌桶每秒额度 / 单连接 WS 发送队列上限（字节）
    int apiTokensPerSec = 240;
    int wsOutQueueLimit = 512 * 1024;
    // 服务层：脚本 mtime 检查周期（毫秒）
    int scriptCheckMs = 1000;

    [[nodiscard]] std::string json() const;
};

// 解析 JS 对象字面量文本（容忍 // 注释、"key":v 与 key: v 两种写法）。
// 只认白名单字段；未知字段跳过以便脚本前向兼容；重复 key 视为错误。
// out 在成功时被完整覆盖，失败时保持原值不变（调用方可直接回滚）。
bool parseTuningText(const std::string& text, TuningParams& out, std::string& err);

// 直接对 TuningParams 做同一套范围/语义校验（与 parseTuningText 共用 FIELDS）。
// 供加载器底座在写入应用前复核第三方加载器构造的候选值，口径唯一。
bool validateTuningParams(const TuningParams& p, std::string& err);

// 读文件并解析。文件超限 / 打不开返回 false。
bool loadTuningFile(const std::string& path, TuningParams& out, std::string& err);

// 可选 Node 引擎：fork/exec `node <path>`，捕获 stdout 后按同一解析器处理。
// 超时 / 输出超限 / node 不存在 / 非零退出均返回 false（调用方保留上一版）。
// timeoutMs 上限 5000，输出上限 MAX_SCRIPT_BYTES。
bool runNodeTuning(const std::string& path, TuningParams& out, std::string& err,
                   int timeoutMs = 1500, size_t maxOutputBytes = MAX_SCRIPT_BYTES);

// 文件修改时间（毫秒）；不存在返回 0。用于低频 mtime 轮询触发热重载。
uint64_t scriptMtimeMs(const std::string& path);

} // namespace col

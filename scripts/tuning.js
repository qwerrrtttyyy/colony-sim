// ============================================================
// colony-sim 热更新调参脚本 · builtin / node 引擎示例（默认引擎见 tuning.lua）
//
// 改完保存即可生效，无需重启：
//   - 服务端每秒检查 mtime 自动重载
//   - 或 kill -HUP <pid> / POST /api/reload 立即重载
// 解析失败会保留上一版参数，并在 /api/hotreload 里留下错误与计数。
//
// 两种引擎读同一份文件：
//   默认（零依赖）：C++ 内置 JS 对象字面量解析器，只读下面的 key: value
//   --script-engine node：真实执行本文件，取 stdout 的 JSON
// 字段白名单与范围见 include/col/Tuning.hpp；未列出的字段会被忽略。
// ============================================================
const tuning = {
  // 效用 AI 重估周期与错峰步长（模拟秒）
  aiEvalInterval: 0.45,
  aiEvalStagger: 0.04,
  // 预算制 A*
  pathBudgetPerTick: 6000,
  pathQueueLimit: 4096,
  // 事件日志环形容量
  logCapacity: 12,
  // 服务层限流与背压
  apiTokensPerSec: 240,
  wsOutQueueLimit: 524288,
  // 脚本 mtime 检查周期（毫秒）
  scriptCheckMs: 1000,
};

// Node 引擎下输出同一组参数的 JSON；C++ 内置解析器会跳过这些语句。
if (typeof module !== 'undefined' && require.main === module) {
  console.log(JSON.stringify(tuning));
}

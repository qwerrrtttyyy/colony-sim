-- ============================================================
-- colony-sim 热更新调参脚本（v0.0.1.alpha.5）
--
-- 引擎：内嵌 Lua 5.4.6 进程内沙箱（.text 229K，小于游戏本体 532K）
-- 改完保存即可生效，无需重启：
--   - 服务端每秒检查 mtime 自动重载
--   - 或 kill -HUP <pid> / POST /api/reload 立即重载
-- 失败会保留上一版参数，并在 /api/hotreload 留下错误与计数。
--
-- 沙箱只开 base / math / table，无 io / os / package / debug / require；
-- 有 200000 条指令上限与 4 MiB 内存上限，死循环会被直接中断。
-- 可用 math 与表做计算，例如 aiEvalInterval = 0.30 + pop * 0.01。
--
-- 字段白名单与硬范围见 include/col/Tuning.hpp；未列出的字段被忽略，
-- 便于脚本前向兼容。默认值逐项等于加固前常量。
-- ============================================================
local pop = 32

tuning = {
  -- 效用 AI 重估周期与错峰步长（模拟秒）
  aiEvalInterval = 0.45,
  aiEvalStagger = 0.04,
  -- 预算制 A*
  pathBudgetPerTick = 6000,
  pathQueueLimit = 4096,
  -- 事件日志环形容量
  logCapacity = 12,
  -- 服务层限流与背压
  apiTokensPerSec = 240,
  wsOutQueueLimit = 512 * 1024,
  -- 脚本 mtime 检查周期（毫秒）
  scriptCheckMs = 1000,
}

-- 演示 Lua 真在算（默认仍等于原常量；改下面这行即可热更）：
-- tuning.aiEvalInterval = 0.30 + pop * 0.0046875   -- = 0.45

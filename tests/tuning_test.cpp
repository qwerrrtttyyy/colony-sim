// ============================================================
// tuning_test.cpp —— 热更新脚本运行时回归（无 SDL / 无 socket）
// 覆盖：白名单解析、范围与语法拒绝、失败回滚语义、Node 引擎与超时保护。
// ============================================================
#include <col/Tuning.hpp>
#include <col/LuaTuning.hpp>
#include <cstdio>
#include <string>

using namespace col;

static int g_fail = 0;
#define CHECK(name, cond) do { \
    const bool ok_ = (cond); \
    std::printf("%s  %s\n", ok_ ? "PASS" : "FAIL", name); \
    if (!ok_) ++g_fail; \
} while (0)

static std::string tmpPath(const char* name) {
    return std::string("/data/workspace/") + name;
}
static bool writeFile(const std::string& p, const std::string& s) {
    FILE* f = std::fopen(p.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(s.data(), 1, s.size(), f) == s.size();
    std::fclose(f);
    return ok;
}

int main() {
    // 1) 默认脚本（仓库内真实文件）能被内置解析器读取且等于默认参数
    {
        TuningParams p; std::string err;
        CHECK("默认脚本载入成功", loadTuningFile("scripts/tuning.js", p, err));
        CHECK("默认脚本参数等于内置默认", p.aiEvalInterval == 0.45f
              && p.aiEvalStagger == 0.04f && p.pathBudgetPerTick == 6000
              && p.pathQueueLimit == 4096 && p.logCapacity == 12
              && p.apiTokensPerSec == 240 && p.wsOutQueueLimit == 524288
              && p.scriptCheckMs == 1000);
    }
    // 2) 两种写法：JS 对象字面量（带注释）与 JSON.stringify 单行输出
    {
        TuningParams a, b; std::string err;
        const std::string js = "// 注释\nconst tuning = {\n  aiEvalInterval: 0.80, // 行内注释\n  logCapacity: 20,\n};\n"
                               "if (typeof module !== 'undefined') console.log(1);\n";
        const std::string json = "{\"aiEvalInterval\":0.80,\"logCapacity\":20}";
        CHECK("JS 对象字面量解析", parseTuningText(js, a, err) && a.aiEvalInterval == 0.80f
              && a.logCapacity == 20);
        CHECK("单行 JSON 输出解析", parseTuningText(json, b, err) && b.aiEvalInterval == 0.80f
              && b.logCapacity == 20);
        CHECK("两种写法结果一致", a.json() == b.json());
        CHECK("未知字段被忽略", parseTuningText("unknownFutureField: 999,\naiEvalInterval: 0.5,", b, err));
    }
    // 3) 拒绝与回滚：坏输入绝不改动 out
    {
        TuningParams p; p.logCapacity = 77; std::string err;
        const std::string before = p.json();
        CHECK("超范围被拒", !parseTuningText("pathBudgetPerTick: 99999999,", p, err) && p.json() == before);
        CHECK("重复 key 被拒", !parseTuningText("logCapacity: 4, logCapacity: 5", p, err) && p.json() == before);
        CHECK("整数字段拒绝小数", !parseTuningText("logCapacity: 4.5", p, err) && p.json() == before);
        CHECK("尾随夹带被拒", !parseTuningText("logCapacity: 4; process.exit(1)", p, err) && p.json() == before);
        CHECK("错峰步长不得 >= 周期", !parseTuningText("aiEvalInterval: 0.05, aiEvalStagger: 0.4", p, err)
              && p.json() == before);
        CHECK("超大文本被拒", !parseTuningText(std::string(MAX_SCRIPT_BYTES + 1, 'x'), p, err)
              && p.json() == before);
        CHECK("错误信息非空", !err.empty());
    }
    // 4) 文件层：不存在 / 正常
    {
        TuningParams p; std::string err;
        CHECK("缺失文件被拒", !loadTuningFile("/data/workspace/definitely_missing_tuning.js", p, err));
        const std::string path = tmpPath("tuning_file_test.js");
        CHECK("写测试脚本", writeFile(path, "aiEvalInterval: 0.7,\nlogCapacity: 25,\n"));
        CHECK("文件载入生效", loadTuningFile(path, p, err) && p.aiEvalInterval == 0.7f
              && p.logCapacity == 25);
        CHECK("mtime 可观测", scriptMtimeMs(path) > 0);
        CHECK("缺失文件 mtime 为 0", scriptMtimeMs("/data/workspace/definitely_missing_tuning.js") == 0);
    }
    // 5) 可选 Node 引擎：真实执行 JS、动态算参、超时与坏输出
    {
        TuningParams p; std::string err;
        const std::string js = "const tuning = { aiEvalInterval: 0.75, logCapacity: 18 };"
                              "if (typeof module !== 'undefined' && require.main === module) "
                              "console.log(JSON.stringify(tuning));";
        const std::string path = tmpPath("tuning_node_test.js");
        CHECK("写 Node 脚本", writeFile(path, js));
        const bool ok = runNodeTuning(path, p, err, 1500);
        CHECK("Node 引擎执行成功", ok && p.aiEvalInterval == 0.75f && p.logCapacity == 18);
        const std::string hang = tmpPath("tuning_node_hang.js");
        CHECK("写挂死脚本", writeFile(hang, "while (true) {}"));
        const std::string before = p.json();
        CHECK("挂死脚本超时被拒且不改参数", !runNodeTuning(hang, p, err, 300) && p.json() == before
              && err == "node script timeout");
        const std::string bad = tmpPath("tuning_node_bad.js");
        CHECK("写超范围输出脚本", writeFile(bad, "console.log('{\"logCapacity\":99999999}');"));
        CHECK("Node 坏输出被拒且不改参数", !runNodeTuning(bad, p, err, 1500)
              && p.json() == before && err == "out of range: logCapacity");
    }
    // 6) Lua 进程内沙箱：真实执行、越权阻断、指令上限、回滚
    {
        TuningParams p; std::string err;
        CHECK("默认 Lua 脚本载入", runLuaTuning("scripts/tuning.lua", p, err));
        CHECK("默认 Lua 参数等于内置默认", p.aiEvalInterval == 0.45f
              && p.pathBudgetPerTick == 6000 && p.wsOutQueueLimit == 524288);
        const std::string path = tmpPath("tuning_lua_run.lua");
        CHECK("写 Lua 计算脚本", writeFile(path,
            "local n = 32\ntuning = {\n  aiEvalInterval = 0.30 + n * 0.009375,\n"
            "  pathBudgetPerTick = math.floor(6000 * 1.2),\n  logCapacity = 12 + n % 5,\n}\n"));
        CHECK("Lua 真实执行并动态算参", runLuaTuning(path, p, err)
              && p.aiEvalInterval == 0.60f && p.pathBudgetPerTick == 7200 && p.logCapacity == 14);
        const std::string before = p.json();
        const std::string sandbox = tmpPath("tuning_lua_sandbox.lua");
        CHECK("写越权断言脚本", writeFile(sandbox,
            "assert(os == nil and io == nil and require == nil and load == nil and dofile == nil)\n"
            "assert(package == nil and debug == nil and print == nil)\n"
            "tuning = { aiEvalInterval = 0.7 }\n"));
        CHECK("沙箱无 IO/OS/加载能力", runLuaTuning(sandbox, p, err) && p.aiEvalInterval == 0.7f);
        const std::string hang = tmpPath("tuning_lua_hang.lua");
        CHECK("写死循环脚本", writeFile(hang, "while true do end\n"));
        const std::string beforeHang = p.json();
        CHECK("指令上限中断死循环且不改参数", !runLuaTuning(hang, p, err)
              && p.json() == beforeHang && err == "instruction limit exceeded");
        const std::string bad = tmpPath("tuning_lua_bad.lua");
        CHECK("写超范围脚本", writeFile(bad, "tuning = { pathBudgetPerTick = 99999999 }\n"));
        CHECK("Lua 坏参数走统一校验并回滚", !runLuaTuning(bad, p, err)
              && p.json() == beforeHang && err == "out of range: pathBudgetPerTick");
        const std::string noTable = tmpPath("tuning_lua_notable.lua");
        CHECK("写无 tuning 脚本", writeFile(noTable, "local x = 1 + 1\n"));
        CHECK("缺 tuning 表被拒", !runLuaTuning(noTable, p, err) && p.json() == beforeHang);
        const std::string huge = tmpPath("tuning_lua_huge.lua");
        CHECK("写超大脚本", writeFile(huge, std::string(MAX_SCRIPT_BYTES + 1, ' ')));
        CHECK("Lua 脚本过大被拒", !runLuaTuning(huge, p, err) && p.json() == beforeHang);
        const std::string syntax = tmpPath("tuning_lua_syntax.lua");
        CHECK("写语法错误脚本", writeFile(syntax, "this is not lua !!"));
        CHECK("Lua 语法错误被拒且不改参数", !runLuaTuning(syntax, p, err) && p.json() == beforeHang);
    }
    std::printf("\n%s（失败 %d 项）\n", g_fail ? "存在失败" : "全部通过", g_fail);
    return g_fail ? 1 : 0;
}

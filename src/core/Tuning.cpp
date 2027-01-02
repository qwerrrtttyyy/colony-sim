// ============================================================
// Tuning.cpp —— 热更新脚本运行时（零依赖解析 + 可选 Node 执行）
// ============================================================
#include <col/Tuning.hpp>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <array>
#include <string>
#include <vector>

namespace col {

namespace {

struct Field {
    const char* name;
    float TuningParams::* fp = nullptr;
    int TuningParams::* ip = nullptr;
    double lo, hi;
};

// 白名单即安全边界：脚本里的其它字段一律忽略，不能碰任何未审过的状态。
constexpr std::array<Field, 8> FIELDS{{
    {"aiEvalInterval",    &TuningParams::aiEvalInterval,    nullptr, 0.05, 5.0},
    {"aiEvalStagger",     &TuningParams::aiEvalStagger,     nullptr, 0.0,  0.5},
    {"pathBudgetPerTick", nullptr, &TuningParams::pathBudgetPerTick, 100.0, 100000.0},
    {"pathQueueLimit",    nullptr, &TuningParams::pathQueueLimit,     16.0,  65536.0},
    {"logCapacity",       nullptr, &TuningParams::logCapacity,         4.0,   200.0},
    {"apiTokensPerSec",   nullptr, &TuningParams::apiTokensPerSec,    10.0,  10000.0},
    {"wsOutQueueLimit",   nullptr, &TuningParams::wsOutQueueLimit,  4096.0,  4.0 * 1024 * 1024},
    {"scriptCheckMs",     nullptr, &TuningParams::scriptCheckMs,     100.0,  60000.0},
}};

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

} // namespace

std::string TuningParams::json() const {
    char b[512];
    std::snprintf(b, sizeof(b),
        "{\"aiEvalInterval\":%.4f,\"aiEvalStagger\":%.4f,"
        "\"pathBudgetPerTick\":%d,\"pathQueueLimit\":%d,\"logCapacity\":%d,"
        "\"apiTokensPerSec\":%d,\"wsOutQueueLimit\":%d,\"scriptCheckMs\":%d}",
        aiEvalInterval, aiEvalStagger, pathBudgetPerTick, pathQueueLimit,
        logCapacity, apiTokensPerSec, wsOutQueueLimit, scriptCheckMs);
    return b;
}

bool parseTuningText(const std::string& text, TuningParams& out, std::string& err) {
    if (text.size() > MAX_SCRIPT_BYTES) { err = "script too large"; return false; }
    TuningParams cand;                     // 候选：全部字段先落默认值
    std::array<bool, FIELDS.size()> seen{};
    // 去掉 // 行注释，再把 JS 对象字面量与 JSON.stringify 输出统一切成
    // 「key: value」片段：逗号/换行/花括号/分号都是分隔符。
    std::string cleaned;
    cleaned.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (i + 1 < text.size() && text[i] == '/' && text[i + 1] == '/') {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        const char c = text[i++];
        // 分号故意不作为分隔符：保留在段内才会被「尾随只允许空白」检出口，
        // 否则 `key: 1; 任意语句` 会被切成合法段从而绕过语法约束。
        cleaned += (c == ',' || c == '{' || c == '}' || c == '[' || c == ']')
                 ? '\n' : c;
    }
    size_t lineNo = 0;
    for (size_t pos = 0; pos < cleaned.size();) {
        const size_t eol = cleaned.find('\n', pos);
        const size_t end = (eol == std::string::npos) ? cleaned.size() : eol;
        std::string line = cleaned.substr(pos, end - pos);
        pos = (eol == std::string::npos) ? cleaned.size() : eol + 1;
        ++lineNo;
        size_t p = 0;
        while (p < line.size() && isSpace(line[p])) ++p;
        if (p >= line.size() || line[p] == '#' || line[p] == '*') continue;
        if (line[p] == '"' || line[p] == '\'') ++p;   // 容忍 JSON 风格的 "key"
        const size_t ks = p;
        while (p < line.size() && (std::isalnum(static_cast<unsigned char>(line[p])) || line[p] == '_')) ++p;
        if (p == ks) continue;
        const std::string key = line.substr(ks, p - ks);
        if (p < line.size() && (line[p] == '"' || line[p] == '\'')) ++p;
        while (p < line.size() && isSpace(line[p])) ++p;
        if (p >= line.size() || line[p] != ':') continue;   // 普通 JS 语句 / 声明行
        ++p;
        while (p < line.size() && isSpace(line[p])) ++p;
        char* endp = nullptr;
        const double v = std::strtod(line.c_str() + p, &endp);
        if (endp == line.c_str() + p) {
            err = "bad number at line " + std::to_string(lineNo);
            return false;
        }
        // 值后只允许空白：夹带语句一律视为坏脚本
        for (const char* q = endp; *q; ++q)
            if (!isSpace(*q)) {
                err = "trailing junk at line " + std::to_string(lineNo);
                return false;
            }
        size_t fi = 0;
        for (; fi < FIELDS.size(); ++fi) if (key == FIELDS[fi].name) break;
        if (fi == FIELDS.size()) continue;             // 未知字段：忽略
        if (seen[fi]) { err = "duplicate key: " + key; return false; }
        if (!std::isfinite(v) || v < FIELDS[fi].lo || v > FIELDS[fi].hi) {
            err = "out of range: " + key;
            return false;
        }
        if (FIELDS[fi].fp) cand.*(FIELDS[fi].fp) = static_cast<float>(v);
        else {
            if (std::floor(v) != v) { err = "expect integer: " + key; return false; }
            cand.*(FIELDS[fi].ip) = static_cast<int>(v);
        }
        seen[fi] = true;
    }
    if (!validateTuningParams(cand, err)) return false;
    out = cand;                                     // 全部通过才一次性替换
    err.clear();
    return true;
}

bool validateTuningParams(const TuningParams& p, std::string& err) {
    for (const auto& f : FIELDS) {
        const double v = f.fp ? static_cast<double>(p.*(f.fp))
                              : static_cast<double>(p.*(f.ip));
        if (!std::isfinite(v) || v < f.lo || v > f.hi) {
            err = "out of range: " + std::string(f.name); return false;
        }
        if (f.ip && std::floor(v) != v) {
            err = "expect integer: " + std::string(f.name); return false;
        }
    }
    // 错峰步长不能超过重估周期，否则 evalT 恒负导致每 tick 全量重估
    if (p.aiEvalStagger >= p.aiEvalInterval) {
        err = "aiEvalStagger >= aiEvalInterval"; return false;
    }
    err.clear();
    return true;
}

bool loadTuningFile(const std::string& path, TuningParams& out, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open script"; return false; }
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); err = "seek failed"; return false; }
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0 || static_cast<size_t>(n) > MAX_SCRIPT_BYTES) {
        std::fclose(f); err = "script too large"; return false;
    }
    std::string text(static_cast<size_t>(n), '\0');
    if (!text.empty() && std::fread(text.data(), 1, text.size(), f) != text.size()) {
        std::fclose(f); err = "read failed"; return false;
    }
    std::fclose(f);
    return parseTuningText(text, out, err);
}

bool runNodeTuning(const std::string& path, TuningParams& out, std::string& err,
                   int timeoutMs, size_t maxOutputBytes) {
    timeoutMs = std::clamp(timeoutMs, 100, 5000);
    maxOutputBytes = std::clamp<size_t>(maxOutputBytes, 1024, MAX_SCRIPT_BYTES);
    int fds[2];
    if (::pipe(fds) != 0) { err = "pipe failed"; return false; }
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]); ::close(fds[1]); err = "fork failed"; return false;
    }
    if (pid == 0) {
        ::dup2(fds[1], STDOUT_FILENO);
        ::close(fds[0]); ::close(fds[1]);
        ::execlp("node", "node", path.c_str(), static_cast<char*>(nullptr));
        _exit(127);   // node 不存在 / exec 失败
    }
    ::close(fds[1]);
    const int fl = ::fcntl(fds[0], F_GETFL, 0);
    ::fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(timeoutMs);
    std::string buf;
    bool overflow = false, timedOut = false;
    char tmp[4096];
    while (true) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) { timedOut = true; break; }
        const int wait = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - now).count());
        pollfd pfd{fds[0], POLLIN, 0};
        const int pr = ::poll(&pfd, 1, wait);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) { timedOut = true; break; }
        const ssize_t n = ::read(fds[0], tmp, sizeof(tmp));
        if (n > 0) {
            if (buf.size() + static_cast<size_t>(n) > maxOutputBytes) { overflow = true; break; }
            buf.append(tmp, static_cast<size_t>(n));
        } else if (n == 0) break;                       // EOF
        else if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        else break;
    }
    if (timedOut || overflow) ::kill(pid, SIGKILL);    // 绝不让脚本挂住服务端时钟
    ::close(fds[0]);
    int st = 0;
    ::waitpid(pid, &st, 0);                            // SIGKILL 后必然回收，无僵尸
    if (timedOut) { err = "node script timeout"; return false; }
    if (overflow) { err = "node output too large"; return false; }
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) { err = "node script failed"; return false; }
    return parseTuningText(buf, out, err);
}

uint64_t scriptMtimeMs(const std::string& path) {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) return 0;
    return static_cast<uint64_t>(st.st_mtim.tv_sec) * 1000ull
         + static_cast<uint64_t>(st.st_mtim.tv_nsec) / 1000000ull;
}

} // namespace col

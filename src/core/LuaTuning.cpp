// ============================================================
// LuaTuning.cpp —— 进程内 Lua 沙箱（无子进程、无 IO、无动态加载）
// ============================================================
#include <col/LuaTuning.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

namespace col {
namespace {

struct MemCtx { size_t used = 0; size_t limit = 4ull * 1024 * 1024; };

void* boundedAlloc(void* ud, void* ptr, size_t osize, size_t nsize) {
    auto* m = static_cast<MemCtx*>(ud);
    (void)osize;
    if (nsize == 0) {
        if (ptr) {
            // Lua 保证 osize 是原块大小；用它回退计数，避免额外簿记
            m->used = (m->used > osize) ? m->used - osize : 0;
            std::free(ptr);
        }
        return nullptr;
    }
    const size_t newUsed = (m->used > osize ? m->used - osize : 0) + nsize;
    if (newUsed > m->limit) return nullptr;   // OOM 由 Lua 转成可捕获错误
    void* p = std::realloc(ptr, nsize);
    if (p) m->used = newUsed;
    return p;
}

// 每 N 条指令回调一次：死循环无需 fork/kill，直接在 VM 内中断
void insnHook(lua_State* L, lua_Debug*) {
    luaL_error(L, "instruction limit exceeded");
}

const char* const UNSAFE_BASE[] = {
    "dofile", "loadfile", "load", "loadstring", "require", "print",
    "collectgarbage", "debug", "package", "io", "os", "rawset", "rawget",
    "setmetatable", "getmetatable", nullptr
};

void openSafeLibs(lua_State* L) {
    // 不用 luaL_openlibs（会打开 io/os/package/debug）；只开三个纯计算库
    static const luaL_Reg libs[] = {
        {"_G",     luaopen_base},
        {"math",   luaopen_math},
        {"table",  luaopen_table},
        {nullptr, nullptr}
    };
    for (const luaL_Reg* l = libs; l->func; ++l) {
        luaL_requiref(L, l->name, l->func, 1);
        lua_pop(L, 1);
    }
    // 收窄 base：脚本里不需要任何加载/输出/元表能力
    for (const char* const* p = UNSAFE_BASE; *p; ++p) {
        lua_pushnil(L);
        lua_setglobal(L, *p);
    }
    // 沙箱内不提供任何模块搜索路径
    lua_pushnil(L); lua_setglobal(L, "arg");
}

// 把全局 tuning 表序列化成 "key: value" 文本，交给统一解析器校验。
// 只接受 number 值；非 number 字段写成一个必然被拒的标记。
std::string tableToText(lua_State* L, int idx, std::string& err) {
    if (!lua_istable(L, idx)) { err = "tuning must be a table"; return {}; }
    std::string text;
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        // key 在 -2，value 在 -1（idx 为绝对索引，不受压栈影响）
        if (!lua_isstring(L, -2)) { err = "tuning keys must be strings"; lua_pop(L, 2); return {}; }
        const char* key = lua_tostring(L, -2);
        if (!lua_isnumber(L, -1)) { err = std::string("non-number field: ") + key; lua_pop(L, 2); return {}; }
        char b[96];
        std::snprintf(b, sizeof(b), "%.17g", static_cast<double>(lua_tonumber(L, -1)));
        text += key; text += ": "; text += b; text += ",\n";
        lua_pop(L, 1);   // 弹出 value，保留 key 供 lua_next
    }
    return text;
}

} // namespace

bool runLuaTuning(const std::string& path, TuningParams& out, std::string& err,
                  size_t memoryLimitBytes, uint64_t instructionLimit) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open lua script"; return false; }
    if (std::fseek(f, 0, SEEK_END) != 0) { std::fclose(f); err = "seek failed"; return false; }
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (n < 0 || static_cast<size_t>(n) > MAX_SCRIPT_BYTES) {
        std::fclose(f); err = "lua script too large"; return false;
    }
    std::string src(static_cast<size_t>(n), '\0');
    if (!src.empty() && std::fread(src.data(), 1, src.size(), f) != src.size()) {
        std::fclose(f); err = "read failed"; return false;
    }
    std::fclose(f);

    MemCtx mem;
    mem.limit = std::clamp<size_t>(memoryLimitBytes, 64 * 1024, 64ull * 1024 * 1024);
    const int insnLimit = static_cast<int>(std::clamp<uint64_t>(instructionLimit, 1000, 10000000));
    lua_State* L = lua_newstate(boundedAlloc, &mem);
    if (!L) { err = "lua state alloc failed"; return false; }
    openSafeLibs(L);
    // LUA_MASKCOUNT：每 LUA_INSN_LIMIT 条指令触发一次 hook
    lua_sethook(L, insnHook, LUA_MASKCOUNT, insnLimit);

    bool ok = false;
    if (luaL_loadbuffer(L, src.data(), src.size(), "=tuning.lua") != LUA_OK) {
        err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "lua compile error";
    } else if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "lua runtime error";
    } else {
        lua_getglobal(L, "tuning");
        std::string text = tableToText(L, lua_gettop(L), err);
        if (!text.empty()) {
            TuningParams cand;
            if (parseTuningText(text, cand, err)) { out = cand; ok = true; }
        } else if (err.empty()) {
            err = "empty tuning table";
        }
    }
    lua_close(L);     // 每次重载新建/销毁状态，无跨次残留与累积内存
    return ok;
}

} // namespace col

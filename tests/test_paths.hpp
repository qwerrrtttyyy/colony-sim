#pragma once
// Termux / Android 没有 /tmp，统一走 $TMPDIR（Termux 为 $PREFIX/tmp）
#include <cstdlib>
#include <string>
inline std::string testPath(const char* name) {
    const char* d = std::getenv("TMPDIR");
    std::string base = (d && *d) ? d : "/tmp";
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    return base + "/" + name;
}

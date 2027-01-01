#pragma once
// ============================================================
// Version.hpp —— 单一版本源
//
// 版本重置为 0.0.1.alpha.1：所有对外可见的版本号都从这里取，
// 避免 Makefile / CMake / 健康接口 / 页面页脚各自漂移。
// ============================================================
namespace col {

constexpr const char* COLONY_VERSION = "0.0.1.alpha.1";
constexpr int COLONY_VERSION_MAJOR = 0;
constexpr int COLONY_VERSION_MINOR = 0;
constexpr int COLONY_VERSION_PATCH = 1;

} // namespace col

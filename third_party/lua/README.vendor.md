# Vendored Lua 5.4.6 核心

只保留编译进程内沙箱所必需的源文件：VM/编译器/状态机、辅助库、以及
`base` / `math` / `table` 三个安全库。

**刻意不包含**：`lua.c`（CLI）、`linit.c`（`luaL_openlibs`，会打开 io/os/package/debug）、
`liolib.c` / `loslib.c` / `loadlib.c` / `ldblib.c` / `lcorolib.c` / `lutf8lib.c` /
`lstrlib.c`、`ltests.c`、测试与文档。

沙箱在 `src/core/LuaTuning.cpp` 里自行调用 `luaL_requiref` 只开三个库，
并把 base 中 `dofile` / `loadfile` / `load` / `require` / `print` 等置 nil；
同时设指令数上限（hook）与自定义 allocator 内存上限。
因此即便源码在仓库里，也没有任何文件/进程/动态加载能力。

体积实测（`-O2`，x86-64）：静态库 .text ≈ 229K，低于游戏本体 .text 532K。
授权见 `LICENSE`（MIT）。

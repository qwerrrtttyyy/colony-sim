# 殖民地模拟 · C++20 核心库 + 可插拔前端 · v0.0.1.alpha.7
#
#   make              原生 SDL2 前端（Termux 下为 server）
#   make deltatest     帧差分算法回归
#   make sdl           显式构建原生 SDL2 前端
#   make sdl3          显式构建原生 SDL3 前端（需 SDL3 + SDL3_ttf）
#   make server       HTTP + WebSocket 后端（前后端结构主路径，零第三方依赖）
#   make e2e          启动后端，跑 HTTP 轮询 + WebSocket 两套端到端验证
#   make wse2e        只跑 WebSocket 端到端
#   make locale2e      Termux 本地单用户模式端到端
#   make wstest       WebSocket 协议层回归（RFC 6455 标准向量）
#   make test         逻辑 / 协议 / 会话 / 插件回归（无需 SDL）
#   make dump         导出离线帧快照 frame.json（回放 / 渲染回归夹具）
#   make perfbench    浏览器前端 JS 侧帧成本基准（100fps 预算 10ms）
#   make fpsprobe     起 100Hz 后端并验证主动推帧率达标
#   make balance       模拟实况探针（CSV：人口/死因/库存/行为分布）
#   make lineage       代际探针（CSV：房屋/入住/可育/年龄结构）
#   make wasm         [备选] 整体编译到 WASM（需 emcc，含 SDL2 前端）
#   make list         列出已注册前端插件
# 服务端参数：--version / --allow-lan / --admin-token / --fps / --port / --seed / --agents
#              --manifest <path> / --script <path> / --script-engine lua|builtin|node
#   make tuningtest  热更新脚本运行时回归（解析/回滚/Lua 沙箱/Node 超时）
#   make loadertest  Plugin Loader 统一底座回归（注册/清单/协商/生命周期/第三方）
# 默认引擎为内嵌 Lua 沙箱（.text 229K，小于游戏本体 532K），无外部依赖
# --script-engine builtin 为零依赖 JS 子集解析；node 是外部可选（121M）
# ---------- Termux / Android 适配 ----------
# Termux 无显示服务，默认构建 HTTP+WebSocket 后端；工具链用 clang++。
TERMUX := $(shell if [ -n "$$TERMUX_VERSION" ] || uname -o 2>/dev/null | grep -qi android; then echo 1; else echo 0; fi)
ifeq ($(TERMUX),1)
  # GNU make 内建 CXX=g++，Termux 通常只有 clang++：
  # 只要用户没在命令行显式指定，就优先用存在的 clang++。
  # 只在 CXX 完全未指定（make 内建默认）时接管；
  # 环境变量 CXX=... 与命令行 make CXX=... 都视为用户显式选择，予以尊重。
  ifeq ($(origin CXX),default)
    CXX := $(shell command -v clang++ >/dev/null 2>&1 && echo clang++ || echo $(CXX))
  endif
  # 用户显式指定的工具链若不存在（如 export CXX=g++ 但只装了 clang 包），回落到 clang++
  CXX := $(shell command -v $(CXX) >/dev/null 2>&1 && echo $(CXX) || echo clang++)
endif
# Termux 若未设 TMPDIR，$PREFIX/tmp 才是可用临时目录；最后兜底 /tmp
TMPROOT := $(if $(TMPDIR),$(TMPDIR),$(if $(PREFIX),$(PREFIX)/tmp,/tmp))
COLONY_VERSION := $(shell cat VERSION 2>/dev/null || echo 0.0.1.alpha.7)
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra
INCLUDES := -Iinclude -Ithird_party/lua
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 SDL2_ttf 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl2 SDL2_ttf 2>/dev/null)
SDL3_CFLAGS := $(shell pkg-config --cflags sdl3 SDL3_ttf 2>/dev/null)
SDL3_LIBS := $(shell pkg-config --libs sdl3 SDL3_ttf 2>/dev/null)

BUILD := build
CORE_SRCS := src/core/World.cpp src/core/Sim.cpp src/core/Names.cpp src/core/Frame.cpp src/core/FrameDelta.cpp \
             src/core/Frontend.cpp src/core/App.cpp src/core/Session.cpp src/core/capi.cpp src/core/Tuning.cpp src/core/LuaTuning.cpp src/core/Loader.cpp
SDL_SRCS := frontends/sdl/Art.cpp frontends/sdl/Render.cpp \
            frontends/sdl/SDLFrontend.cpp frontends/sdl/main.cpp
CORE_OBJS := $(patsubst src/core/%.cpp,$(BUILD)/core/%.o,$(CORE_SRCS))
SDL_OBJS := $(patsubst frontends/sdl/%.cpp,$(BUILD)/sdl/%.o,$(SDL_SRCS))
SDL3_SRCS := frontends/sdl3/Art.cpp frontends/sdl3/Render.cpp \
             frontends/sdl3/SDLFrontend.cpp frontends/sdl3/main.cpp
SDL3_OBJS := $(patsubst frontends/sdl3/%.cpp,$(BUILD)/sdl3/%.o,$(SDL3_SRCS))
NET_SRCS := frontends/net/NetworkFrontend.cpp frontends/net/server.cpp
NET_OBJS := $(patsubst frontends/net/%.cpp,$(BUILD)/net/%.o,$(NET_SRCS))
DEPS := $(CORE_OBJS:.o=.d) $(SDL_OBJS:.o=.d) $(SDL3_OBJS:.o=.d) $(NET_OBJS:.o=.d)
CORE_LIB := $(BUILD)/libcolony_core.a
# 内嵌 Lua 5.4.6 核心（C 源码，MIT）：只编 VM + base/math/table 三个安全库
CC ?= cc
LUA_DIR := third_party/lua
LUA_SRCS := $(wildcard $(LUA_DIR)/*.c)
LUA_OBJS := $(patsubst $(LUA_DIR)/%.c,$(BUILD)/lua/%.o,$(LUA_SRCS))
LUA_LIB := $(BUILD)/liblua.a
LUA_CFLAGS := -O2 -std=c99 -Wall -I$(LUA_DIR)

.PHONY: all sdl sdl3 check-sdl3 server e2e wse2e locale2e wstest deltatest tuningtest loadertest test dump wasm list webcheck synthcheck bench balance lineage perfbench fpsprobe clean

ifeq ($(TERMUX),1)
all: server          # 手机无 X11：默认只编后端，浏览器即前端
sdl: $(BUILD)/colony
else
all: $(BUILD)/colony
sdl: $(BUILD)/colony
endif

$(BUILD)/core $(BUILD)/sdl $(BUILD)/sdl3 $(BUILD)/net $(BUILD)/lua:
	mkdir -p $@

$(BUILD)/lua/%.o: $(LUA_DIR)/%.c | $(BUILD)/lua
	$(CC) $(LUA_CFLAGS) -c $< -o $@

$(LUA_LIB): $(LUA_OBJS)
	ar rcs $@ $^

$(BUILD)/net/%.o: frontends/net/%.cpp | $(BUILD)/net
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(BUILD)/core/%.o: src/core/%.cpp | $(BUILD)/core
	$(CXX) $(CXXFLAGS) $(INCLUDES) -MMD -MP -c $< -o $@

$(BUILD)/sdl/%.o: frontends/sdl/%.cpp | $(BUILD)/sdl
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(SDL_CFLAGS) -MMD -MP -c $< -o $@

check-sdl3:
	@pkg-config --exists sdl3 SDL3_ttf || { echo "未找到 SDL3 / SDL3_ttf（需 pkg-config 与开发包），跳过 sdl3 前端"; exit 1; }
	@pkg-config --atleast-version=3.4.0 sdl3 || { echo "sdl3 前端需要 SDL3 >= 3.4.0（PIXELART 缩放 / 渲染器级默认缩放）"; exit 1; }

$(BUILD)/sdl3/%.o: frontends/sdl3/%.cpp | $(BUILD)/sdl3 check-sdl3
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(SDL3_CFLAGS) -MMD -MP -c $< -o $@

$(CORE_LIB): $(CORE_OBJS)
	ar rcs $@ $^

$(BUILD)/colony_server: $(NET_OBJS) $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(NET_OBJS) $(CORE_LIB) $(LUA_LIB) -o $@

server: $(BUILD)/colony_server

# 帧差分算法精确回归（无网络）
$(BUILD)/delta_protocol_test: tests/delta_protocol.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

deltatest: $(BUILD)/delta_protocol_test
	./$(BUILD)/delta_protocol_test

# WebSocket 协议层精确回归（RFC 6455 标准向量，无需网络）
$(BUILD)/ws_protocol_test: tests/ws_protocol.cpp
	$(CXX) $(CXXFLAGS) $< -o $@

wstest: $(BUILD)/ws_protocol_test
	./$(BUILD)/ws_protocol_test

# 自动起后端 → 跑 WS + HTTP 两套端到端 → 关后端
e2e: server
	@set -e; \
	./build/colony_server --port 18089 --seed 2026 --agents 800 --admin-token testtoken \
	  > $(TMPROOT)/colony_e2e_server.log 2>&1 & \
	pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; \
	sleep 1; \
	node tools/e2e.mjs http://127.0.0.1:18089 && \
	node tools/ws-e2e.mjs http://127.0.0.1:18089

# 真实浏览器里的 DOM HUD / 响应式回归（Chromium + Puppeteer）
uie2e: server
	@set -e; \
	./build/colony_server --port 18092 --seed 2026 --agents 600 \
	  > $(TMPROOT)/colony_uie2e_server.log 2>&1 & \
	pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; \
	sleep 1; \
	node tools/ui-e2e.cjs http://127.0.0.1:18092

# Termux / 本地单用户模式端到端（无 token，验证管理员命令可用）
locale2e: server
	node tools/local-e2e.mjs ./build/colony_server

# 只跑 WebSocket 端到端（自动起后端）
wse2e: server
	@set -e; \
	./build/colony_server --port 18091 --seed 2026 --agents 800 --admin-token testtoken \
	  > $(TMPROOT)/colony_wse2e_server.log 2>&1 & \
	pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; \
	sleep 1; \
	node tools/ws-e2e.mjs http://127.0.0.1:18091

$(BUILD)/colony: $(SDL_OBJS) $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(SDL_OBJS) $(CORE_LIB) $(LUA_LIB) -o $@ $(SDL_LIBS)

sdl3: $(BUILD)/colony_sdl3

$(BUILD)/colony_sdl3: $(SDL3_OBJS) $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(SDL3_OBJS) $(CORE_LIB) $(LUA_LIB) -o $@ $(SDL3_LIBS)

# 热更新脚本运行时回归（无 SDL / 无 socket，可选 Node 引擎）
$(BUILD)/tuning_test: tests/tuning_test.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

tuningtest: $(BUILD)/tuning_test
	./$(BUILD)/tuning_test

$(BUILD)/loader_test: tests/loader_test.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

loadertest: $(BUILD)/loader_test
	./$(BUILD)/loader_test

# 逻辑 + 帧协议 + 插件注册表回归（不依赖 SDL）
$(BUILD)/colony_tests: tests/Tests.cpp tests/plugin_tests.inc tests/carrying_birth_tests.inc tests/plan_tests.inc tests/test_paths.hpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

test: $(BUILD)/colony_tests $(BUILD)/tuning_test $(BUILD)/loader_test
	./$(BUILD)/colony_tests
	./$(BUILD)/tuning_test
	./$(BUILD)/loader_test

# 帧快照导出：离线回放 / 渲染回归夹具
$(BUILD)/colony_dump: tools/dump_frame.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

dump: $(BUILD)/colony_dump
	./$(BUILD)/colony_dump

list: $(BUILD)/colony_dump
	@echo "殖民地模拟 v$(COLONY_VERSION)"
	@echo "已注册前端（C ABI: col_frontend_names / 可执行文件: --list-frontends）"

# 浏览器前端插件的无头回归（Node + mock Canvas）
webcheck: dump
	@command -v node >/dev/null || { echo "未找到 node：跳过 webcheck"; exit 1; }
	node tools/webcheck.mjs

# 浏览器前端 JS 侧帧成本基准：100fps 帧预算 10ms，看 P95 余量
perfbench: $(BUILD)/colony_dump
	@command -v node >/dev/null || { echo "未找到 node：跳过 perfbench"; exit 1; }
	node tools/perfbench.mjs

# 100Hz 推帧达标探针（自动起后端，端口 18099）
fpsprobe: server
	@set -e; \
	./build/colony_server --port 18099 --seed 2026 --agents 800 --fps 100 \
	  > $(TMPROOT)/colony_fpsprobe_server.log 2>&1 & \
	pid=$$!; trap 'kill $$pid 2>/dev/null || true' EXIT; \
	sleep 1; \
	node tools/fps-probe.mjs http://127.0.0.1:18099 100 2000

# 无 SDL2 开发库时，用头文件桩校验原生前端的编译与链接
synthcheck: $(CORE_LIB) $(LUA_LIB)
	@for f in frontends/sdl/Art.cpp frontends/sdl/Render.cpp frontends/sdl/SDLFrontend.cpp frontends/sdl/main.cpp; do \
	  $(CXX) $(CXXFLAGS) $(INCLUDES) -Itools/sdl-stub -fsyntax-only $$f || exit 1; \
	done
	$(CXX) $(CXXFLAGS) $(INCLUDES) -Itools/sdl-stub $(SDL_SRCS) $(CORE_LIB) $(LUA_LIB) -o $(BUILD)/colony_stub
	@echo "原生前端：4 个源文件语法 + 完整链接校验通过（stub 不可运行）"

# [备选路线] 整体编译到 WASM：核心 + frontends/sdl 全部一起编，
# SDL2 的 Emscripten 后端直接映射到 HTML Canvas，闭环全在浏览器内，
# 不需要服务端、不需要网络协议。需 emcc 与 SDL2/SDL2_ttf 端口。
# FONT=/path/to/CJK.ttf make wasm 可把中文字体预加载进虚拟 FS。
WASM_OUT := dist-wasm
WASM_FONT := $(if $(FONT),--preload-file $(FONT)@/assets/font.ttf,)
wasm:
	@command -v emcc >/dev/null || { echo "未找到 emcc：跳过（前后端主路线无需 WASM）"; exit 1; }
	@mkdir -p $(WASM_OUT)
	emcc $(CXXFLAGS) $(INCLUDES) $(CORE_SRCS) $(SDL_SRCS) \
	  -s USE_SDL=2 -s USE_SDL_TTF=2 -s WASM=1 -s ALLOW_MEMORY_GROWTH=1 \
	  -s EXPORTED_RUNTIME_METHODS='["cwrap","ccall"]' $(WASM_FONT) \
	  -o $(WASM_OUT)/colony.html

# 核心模拟 / 出帧 / 差分 的微基准与确定性指纹
$(BUILD)/colony_bench: tools/bench.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

bench: $(BUILD)/colony_bench
	./$(BUILD)/colony_bench $(BENCH_ARGS)

# 用法：make balance BALANCE_ARGS="2026 800 9000 1500"
$(BUILD)/colony_balance_probe: tools/balance_probe.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

balance: $(BUILD)/colony_balance_probe
	./$(BUILD)/colony_balance_probe $(BALANCE_ARGS)

# 用法：make lineage LINEAGE_ARGS="2026 800 60000 5000"
$(BUILD)/colony_lineage_probe: tools/lineage_probe.cpp $(CORE_LIB) $(LUA_LIB)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< $(CORE_LIB) $(LUA_LIB) -o $@

lineage: $(BUILD)/colony_lineage_probe
	./$(BUILD)/colony_lineage_probe $(LINEAGE_ARGS)

clean:
	rm -rf $(BUILD) $(WASM_OUT)

-include $(DEPS)

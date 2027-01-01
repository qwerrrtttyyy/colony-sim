# Termux 适配说明

在 Android 手机的 Termux 里跑 C++ 后端，用手机浏览器作为渲染前端。不需要 root、不需要 WASM、不需要桌面环境。

> **版本**：本轮重置为 `0.0.1.alpha.1`（见根目录 `VERSION` 与 `/api/health` 的 `version` 字段）。

> ⚠️ **不要直接在 `/storage/emulated/0/colony-sim` 里编译运行**。共享存储是 FUSE/sdcardfs 挂载且带 `noexec`：
> `bash termux-setup.sh` 能跑、`make` 能编译，但 `make test` 执行 `./build/colony_tests` 与最后
> `exec ./build/colony_server` 都会 `Permission denied`。`termux-setup.sh` 已自动检测并把项目
> 复制进 `$HOME/colony-sim` 再继续；手动流程请自己先 `cp -a` 到家目录。

## 一键启动

```bash
pkg install -y clang make pkg-config nodejs
cd <项目根>
bash termux-setup.sh
```

脚本会装依赖、编译 `build/colony_server`、跑三套回归自检，然后启动：

```
http://localhost:8088
```

同一 WiFi 下也可用手机 IP 从别的设备访问。停止按 Ctrl+C。

不带 `--admin-token` 启动即**本地单用户模式**，且默认**只监听 127.0.0.1**：
同 WiFi 设备无法访问（避免出现"无鉴权管理员接口暴露在局域网"）。
确实需要局域网访问时显式加 `--allow-lan`（建议同时配 `--admin-token` 进入多用户模式）：

```bash
./build/colony_server --port 8088 --allow-lan --admin-token 自定义口令
```

不带 `--admin-token` 启动即**本地单用户模式**：帮助面板上的空格暂停、1/2/3 速度、
F5 保存、F9 载入、N 新世界、F12 截图都真的生效（`make locale2e` 已验证）。

可配环境变量：

| 变量 | 默认 | 说明 |
| --- | --- | --- |
| `PORT` | 8088 | HTTP + WebSocket 端口 |
| `AGENTS` | 400 | 初始人口（手机 CPU 建议 200~800） |
| `FPS` | 15 | 服务端推帧频率（手机建议 15，桌面 30） |
| `SEED` | 2026 | 世界种子 |

只构建不启动：`bash termux-setup.sh --build`

## 手动流程

```bash
cp -a ~/storage/shared/colony-sim ~/colony-sim && cd ~/colony-sim
make              # Termux 下默认等价于 make server
make sdl          # 需要 SDL2 + Termux:X11 时才编原生窗口版
make sdl3         # 需要 SDL3 3.4.0+ / SDL3_ttf / Termux:X11 时编原生窗口版（推荐新环境）
pkg install -y sdl2 sdl2-ttf x11-repo   # 可选，原生前端用
make test wstest deltatest               # 回归自检
./build/colony_server --port 8088 --agents 400 --fps 15
./build/colony_server --version    # 0.0.1.alpha.1
```

## 做了哪些适配

0. **共享存储 noexec**：脚本自动把项目搬进 `$HOME` 再编译运行；见文首警告。
1. **默认目标切换**：检测到 `$TERMUX_VERSION` 或 `uname -o = Android` 时，`make` 直接构建 `server`（手机无 X11），原生 SDL 版改由 `make sdl` 显式构建。
   **100fps 配置**（需 120Hz 高刷屏）：`./build/colony_server --port 8088 --agents 400 --fps 100`，浏览器打开 `http://localhost:8088/?fps=100`，按 `F3` 看「帧预算 / 达标」行；60Hz 屏物理上限为 60fps。
2. **工具链**：Termux 主流是 `clang` 包，Makefile 在 `CXX` 未被显式指定时改用 `clang++`（GNU make 内建 `CXX=g++`，因此用 `$(origin CXX)` 判断而非 `?=`）。
3. **无 `/tmp`**：Termux 的临时目录是 `$PREFIX/tmp`（`$TMPDIR`）。所有测试存档路径走 `tests/test_paths.hpp` 的 `testPath()`，e2e 脚本日志走 `$(TMPROOT)`，不再硬编码 `/tmp`。
4. **bionic 兼容**：`MSG_NOSIGNAL` 缺失时退化为 0；POSIX `poll/fcntl/socket` 全可用；存档裸内存写入隐含小端，ARM64 也是小端，格式一致。
5. **Node 版本**：`tools/ws-e2e.mjs` 优先用全局 `WebSocket`（Node 22+），否则回退 `undici`/`node:undici`，兼容 Termux 较旧的 nodejs 包。
6. **资源自适应**：新增 `--fps`（1~60，默认 30），降频周期按 `fps/8、fps/5、fps/2` 换算成固定 Hz；手机建议 15Hz + 400 人，配合差分帧后下行约 **0.03 MiB/s**。
8. **并发上限**：脚本最多 `-j2`，避免中低端手机 8 核并发编译被 LMKD 杀掉。
7. **零第三方依赖后端**：`frontends/net/server.cpp` 只用 POSIX socket，不需要 boost/asio/libwebsockets。

## 手机上的性能口径

桌面实测（800 人，30Hz）：`libcolony_core` 模拟约 0.17 ms/tick，帧构建走世界级缓存 + 桶索引，WS 差分帧均值约 8 KiB、稳态约 0.03 MiB/s/客户端。

手机 ARM 芯片单核性能通常弱于桌面，建议：

- `--agents 200~400`、`--fps 15`
- 浏览器用本机 `localhost`，避免 WiFi 往返
- 不需要跑 `make e2e/wse2e`（Node 端验证脚本，可选）
- 第七轮的季节色调与雨雪雾/风暴粒子在**浏览器端**绘制，低端机若发烫可先按 `F3` 关调试面板；粒子数随天气强度（最多约 170 条）自适应，不额外增加后端推帧量

`/api/health` 可直接观察运行状态：

```bash
curl -s http://localhost:8088/api/health
# {"ok":true,"pop":400,"tick":...,"tickMs":...,"fps":15,"wsClients":1,...}
```

## 已知限制

- 原生 SDL 前端需要 Termux:X11 或 VNC，普通 Termux 只有浏览器前端可用；整体编译到 WASM 的备选路线在 Termux 上同样不适用（无 emcc）。
- 后端是 POSIX socket，只覆盖 Termux（Android/Linux 内核）；非 Termux 的 Windows 需 Winsock 适配。
- 手机息屏后 Termux 进程可能被系统冻结，长时间挂机需配合 `termux-wake-lock`。

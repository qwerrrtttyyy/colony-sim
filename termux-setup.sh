#!/data/data/com.termux/files/usr/bin/bash
# ============================================================
# Termux 一键环境 + 构建 + 启动
#
#   bash termux-setup.sh              # 安装依赖、编译、启动后端
#   bash termux-setup.sh --build       # 只装依赖并编译
#   PORT=9000 AGENTS=400 FPS=15 bash termux-setup.sh
#
# 手机浏览器打开 http://localhost:8088（同设备），
# 或同一 WiFi 下用手机 IP:8088 访问。
# ============================================================
set -e

PORT=${PORT:-8088}
AGENTS=${AGENTS:-400}
FPS=${FPS:-15}
SEED=${SEED:-2026}
cd "$(dirname "$0")"

# ---------- 关键：共享存储通常 noexec ----------
# /storage/emulated/0 经 FUSE/sdcardfs 挂载，脚本可由 bash 执行，但
# 编译产物 ./build/xxx 不能执行（Permission denied），且大量小文件读写很慢。
# 因此自动把项目复制到 Termux 家目录再继续。
HOME_DIR="${HOME:-/data/data/com.termux/files/home}"
case "$(pwd -P)/" in
  "$HOME_DIR"/*) : ;;   # 已在家目录
  *)
    echo "==> 当前目录不在 Termux 家目录（共享存储 noexec，无法运行编译产物）"
    echo "    复制到 $HOME_DIR/colony-sim 后继续"
    if [ -f "$HOME_DIR/colony-sim/Makefile" ]; then
      echo "    目标已存在，直接使用它（如需覆盖请先自行删除）"
    else
      cp -a . "$HOME_DIR/colony-sim" || {
        echo "复制失败，请手动执行: cp -r $(pwd) $HOME_DIR/colony-sim"; exit 1;
      }
    fi
    cd "$HOME_DIR/colony-sim" || exit 1
    ;;
esac

echo "==> Termux 环境: TERMUX_VERSION=${TERMUX_VERSION:-?}, PREFIX=$PREFIX"
if [ -z "${TERMUX_VERSION:-}" ]; then
  echo "提示：当前不像 Termux，仍会按 POSIX 环境尝试构建"
fi

echo "==> 安装依赖（clang / make / pkg-config / nodejs）"
pkg install -y clang make pkg-config nodejs 2>/dev/null || {
  echo "pkg 安装失败，请手动执行: pkg install -y clang make pkg-config nodejs"; exit 1;
}

echo "==> 检测工具链"
command -v clang++ || { echo "缺少 clang++"; exit 1; }
clang++ --version | head -1
node -v

echo "==> 编译后端（Termux 默认目标）"
make clean >/dev/null 2>&1 || true
make -j"$( [ "$(nproc)" -gt 2 ] && echo 2 || echo "$(nproc)" )" server   # 手机内存有限，最多 2 路并发

echo "==> 回归自检"
make test wstest deltatest

if [ "$1" = "--build" ]; then
  echo "==> 仅构建完成"; exit 0;
fi

LANIP=$(ip -4 addr show 2>/dev/null | awk '/inet / && !/127\.0\.0\.1/ {print $2}' | cut -d/ -f1 | head -1)
echo "==> 启动后端: http://localhost:$PORT  (人口 $AGENTS, 推帧 ${FPS}Hz)"
if [ -n "$LANIP" ]; then echo "    同 WiFi 可用 http://$LANIP:$PORT"; fi
echo "    按 Ctrl+C 停止"
exec ./build/colony_server --port "$PORT" --seed "$SEED" --agents "$AGENTS" --fps "$FPS"

#!/usr/bin/env bash
#
# LiveMix 客户端离线测试入口（0 积分）：
#   1. 防扣费环境检查
#   2. 启动本地 mock 网关（仅监听 127.0.0.1，模拟 LLM/ASR/后台/更新/生图接口）
#   3. 独立 CMake 工程编译 Qt Test，直接编译 clients/desktop/src 纯逻辑与 API 客户端
#   4. 运行全部客户端测试套件
#   5. 防扣费 postcheck + 累计账本审计（含非回环 Host 检查）
#
# 只读写 clients/desktop/tests、临时目录与 LiveMixTests/LiveMixClientTests
# 专属的 Qt 标准路径，不修改 LiveMix 源码或构建文件。
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../../.." && pwd)"
MOCK_SRC="$HERE/mock-service-plane"
GUARD="$HERE/guard-no-billing.sh"

IS_WINDOWS=0
case "$(uname -s 2>/dev/null || true)" in
  MINGW*|MSYS*|CYGWIN*) IS_WINDOWS=1 ;;
esac
HAVE_CYGPATH=0
if [ "$IS_WINDOWS" -eq 1 ] && command -v cygpath >/dev/null 2>&1; then
  HAVE_CYGPATH=1
fi
win_path() {
  if [ "$HAVE_CYGPATH" -eq 1 ]; then
    cygpath -m "$1"
  else
    printf '%s' "$1"
  fi
}
unix_path() {
  if [ "$HAVE_CYGPATH" -eq 1 ]; then
    cygpath -u "$1"
  else
    printf '%s' "$1"
  fi
}

# 并行/隔离执行命名空间：设置后测试使用 LiveMixTests_<NS> / LiveMixClientTests_<NS>
# 专属 Qt 标准路径与独立临时目录前缀，多个 worker 可同时运行互不干扰。
TEST_NS="${LIVEMIX_TEST_NAMESPACE:-}"
if [ -n "$TEST_NS" ]; then
  TEST_ORG="LiveMixTests_${TEST_NS}"
else
  TEST_ORG="LiveMixTests"
fi

for arg in "$@"; do
  case "$arg" in
    -h|--help)
      sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "未知参数: $arg" >&2
      exit 2
      ;;
  esac
done

fail() {
  echo "run-tests: $*" >&2
  exit 1
}

for tool in cmake go python3 curl; do
  command -v "$tool" >/dev/null 2>&1 || fail "需要 ${tool}"
done

# 清理测试专属的 Qt 标准路径（与应用正式路径 LiveMix/"LiveMix Studio" 隔离）。
clean_test_paths() {
  local p
  for p in \
    "$HOME/Library/Preferences/$TEST_ORG" \
    "$HOME/Library/Caches/$TEST_ORG" \
    "$HOME/Library/Application Support/$TEST_ORG" \
    "$HOME/.config/$TEST_ORG" \
    "$HOME/.cache/$TEST_ORG" \
    "$HOME/.local/share/$TEST_ORG"; do
    if [ -e "$p" ]; then
      rm -rf "$p"
    fi
  done
  if [ "$IS_WINDOWS" -eq 1 ]; then
    local la="" ra=""
    if [ -n "${LOCALAPPDATA:-}" ]; then
      la="$(unix_path "$LOCALAPPDATA")"
    fi
    if [ -n "${APPDATA:-}" ]; then
      ra="$(unix_path "$APPDATA")"
    fi
    for p in ${la:+"$la/$TEST_ORG"} ${ra:+"$ra/$TEST_ORG"}; do
      if [ -e "$p" ]; then
        rm -rf "$p"
      fi
    done
    # 测试进程使用 QTemporaryDir 创建的目录（Logger 在进程存活期间持有日志文件句柄，
    # 进程退出后由运行脚本统一清理，避免 Windows 上残留）。
    local test_app="LiveMixClientTests${TEST_NS:+_$TEST_NS}"
    local tmp_base="${TMPDIR:-/tmp}"
    for p in "$tmp_base/$test_app-"*; do
      if [ -d "$p" ]; then
        rm -rf "$p" || true
      fi
    done
  fi
}

# 1. 先确认环境里没有真实密钥，再启动任何测试。
"$GUARD" check-env
clean_test_paths

WORKDIR="$(mktemp -d "${TMPDIR:-/tmp}/livemix-client-tests-${TEST_NS:-default}.XXXXXX")"
if [ -n "$TEST_NS" ]; then
  export LIVEMIX_TEST_NAMESPACE="$TEST_NS"
fi
MOCK_PID=""
SUCCESS=0

cleanup() {
  local status=$?
  if [ -n "$MOCK_PID" ]; then
    kill "$MOCK_PID" 2>/dev/null || true
    wait "$MOCK_PID" 2>/dev/null || true
  fi
  if [ "$status" -ne 0 ] && [ -f "$WORKDIR/mock.log" ]; then
    echo "--- mock-service-plane.log ---" >&2
    tail -n 50 "$WORKDIR/mock.log" >&2 || true
    echo "--- workdir 保留用于排查: $WORKDIR ---" >&2
  elif [ "$SUCCESS" -eq 1 ]; then
    rm -rf "$WORKDIR"
  fi
  clean_test_paths
  exit "$status"
}
trap cleanup EXIT

# 2. 启动本地 mock service plane（随机空闲端口，仅回环）。
PORT="$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)"
MOCK_URL="http://127.0.0.1:$PORT"
PROXY_PORT="$(python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
)"
MOCK_HTTPS_PROXY="127.0.0.1:$PROXY_PORT"
MOCK_CA_CERT="$HERE/fixtures/ca.crt"
TLS_CERT="$HERE/fixtures/server.crt"
TLS_KEY="$HERE/fixtures/server.key"
if [ "$IS_WINDOWS" -eq 1 ]; then
  MOCK_CA_CERT="$(win_path "$MOCK_CA_CERT")"
  TLS_CERT="$(win_path "$TLS_CERT")"
  TLS_KEY="$(win_path "$TLS_KEY")"
fi

echo "==> 构建并启动 mock-service-plane（${MOCK_URL}，TLS 代理 ${MOCK_HTTPS_PROXY}）"
MOCK_BIN="$WORKDIR/mock-service-plane"
if [ "$IS_WINDOWS" -eq 1 ]; then
  MOCK_BIN="$MOCK_BIN.exe"
fi
( cd "$MOCK_SRC" && go build -o "$(win_path "$MOCK_BIN")" . )
MOCK_PROXY_ARGS=()
if [ -f "$TLS_CERT" ] && [ -f "$TLS_KEY" ]; then
  MOCK_PROXY_ARGS=(-proxy-listen "$MOCK_HTTPS_PROXY" -tls-cert "$TLS_CERT" -tls-key "$TLS_KEY")
fi
"$MOCK_BIN" \
  -listen "127.0.0.1:$PORT" \
  -asr-polls 0 \
  "${MOCK_PROXY_ARGS[@]}" \
  >"$WORKDIR/mock.log" 2>&1 &
MOCK_PID=$!

for _ in $(seq 1 60); do
  if curl -fsS --max-time 1 "$MOCK_URL/health" >/dev/null 2>&1; then
    break
  fi
  sleep 0.1
done

"$GUARD" preflight --mock-url "$MOCK_URL"

# 3. 独立 CMake 工程编译客户端测试（不修改 LiveMix）。
# LIVEMIX_TEST_BUILD_DIR 可指定可复用的构建目录（soak 多轮时避免每轮重新编译）。
if [ -n "${LIVEMIX_TEST_BUILD_DIR:-}" ]; then
  BUILD_DIR="$LIVEMIX_TEST_BUILD_DIR"
  mkdir -p "$BUILD_DIR"
else
  BUILD_DIR="$WORKDIR/build"
fi
BUILD_DIR_CMAKE="$BUILD_DIR"
HERE_CMAKE="$HERE"
if [ "$IS_WINDOWS" -eq 1 ]; then
  BUILD_DIR_CMAKE="$(win_path "$BUILD_DIR")"
  HERE_CMAKE="$(win_path "$HERE")"
fi
CMAKE_ARGS=(-S "$HERE_CMAKE" -B "$BUILD_DIR_CMAKE" -DCMAKE_BUILD_TYPE=Debug)
QT_PREFIX="${QT_PREFIX:-}"
if [ -z "${CMAKE_PREFIX_PATH:-}" ]; then
  if command -v brew >/dev/null 2>&1; then
    QT_PREFIX="$(brew --prefix qt 2>/dev/null || true)"
    if [ -n "$QT_PREFIX" ]; then
      CMAKE_ARGS+=(-DCMAKE_PREFIX_PATH="$QT_PREFIX")
    fi
  elif [ "$IS_WINDOWS" -eq 1 ]; then
    for _qt_dir in /c/Qt/*/msvc*_64; do
      if [ -d "$_qt_dir" ]; then
        QT_PREFIX="$_qt_dir"
      fi
    done
    if [ -n "$QT_PREFIX" ]; then
      CMAKE_ARGS+=(-DCMAKE_PREFIX_PATH="$(win_path "$QT_PREFIX")")
    fi
  fi
fi
if [ "$IS_WINDOWS" -eq 1 ] && [ -n "$QT_PREFIX" ]; then
  QT_BIN="$(unix_path "$QT_PREFIX")/bin"
  if [ -d "$QT_BIN" ]; then
    export PATH="$QT_BIN:$PATH"
  fi
fi
JOBS="${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)}"

echo "==> 配置 Qt Test 工程"
cmake "${CMAKE_ARGS[@]}"
echo "==> 编译测试（-j ${JOBS}）"
if [ "$IS_WINDOWS" -eq 1 ]; then
  cmake --build "$BUILD_DIR_CMAKE" --config Debug -j "$JOBS"
else
  cmake --build "$BUILD_DIR" -j "$JOBS"
fi
SUITE_DIR="$BUILD_DIR"
SUITE_SUFFIX=""
if [ "$IS_WINDOWS" -eq 1 ]; then
  if [ -d "$BUILD_DIR/Debug" ]; then
    SUITE_DIR="$BUILD_DIR/Debug"
  fi
  SUITE_SUFFIX=".exe"
fi

# 4. 运行客户端测试。所有网络请求固定指向本地 mock 网关。
export MOCK_URL
export LIVEMIX_BACKEND_URL="$MOCK_URL"
export MOCK_HTTPS_PROXY
export MOCK_CA_CERT
run_suite() {
  local name="$1"
  shift
  echo "==> ${name}"
  if [ "$IS_WINDOWS" -eq 1 ]; then
    # Windows 上 Qt Test 的 "-o -,txt" 在重定向/管道输出时不会写到 stdout；
    # 改为写入临时结果文件后再输出到日志。
    local out="$WORKDIR/suite-output.txt"
    local status=0
    rm -f "$out"
    "$@" -o "$(win_path "$out"),txt" || status=$?
    if [ -f "$out" ]; then
      cat "$out"
    fi
    return "$status"
  fi
  "$@" -o -,txt
}

run_suite "tst_livemix_core（纯逻辑单元测试）" \
  "$SUITE_DIR/tst_livemix_core$SUITE_SUFFIX"
run_suite "tst_livemix_api（API 客户端 + 本地 mock 集成测试）" \
  "$SUITE_DIR/tst_livemix_api$SUITE_SUFFIX"
run_suite "tst_livemix_persistence（配置 / SQLite / 缓存 / 恢复）" \
  "$SUITE_DIR/tst_livemix_persistence$SUITE_SUFFIX"
run_suite "tst_livemix_clip_queue（一键成片任务队列 / 并发 / 取消）" \
  "$SUITE_DIR/tst_livemix_clip_queue$SUITE_SUFFIX"
run_suite "tst_livemix_logic（算法 / 规划 / 本地媒体工具）" \
  "$SUITE_DIR/tst_livemix_logic$SUITE_SUFFIX"
run_suite "tst_livemix_resilience（网络故障注入与容错）" \
  "$SUITE_DIR/tst_livemix_resilience$SUITE_SUFFIX"
run_suite "tst_livemix_telemetry（心跳 / 上报 / 崩溃记录 / 连通性）" \
  "$SUITE_DIR/tst_livemix_telemetry$SUITE_SUFFIX"
run_suite "tst_livemix_process（日志 / 真实崩溃信号 / 设备指纹）" \
  "$SUITE_DIR/tst_livemix_process$SUITE_SUFFIX"
run_suite "tst_livemix_update（自动升级下载与校验）" \
  "$SUITE_DIR/tst_livemix_update$SUITE_SUFFIX"
run_suite "tst_livemix_remote_services（固定域名服务 / 草稿下载 / 成片导出）" \
  "$SUITE_DIR/tst_livemix_remote_services$SUITE_SUFFIX"
run_suite "tst_livemix_ui（offscreen 弹窗与视频预览状态）" \
  "$SUITE_DIR/tst_livemix_ui$SUITE_SUFFIX"

# 5. 防扣费 postcheck：累计账本里不允许未模拟路由或非回环 Host。
"$GUARD" postcheck --mock-url "$MOCK_URL"

SUCCESS=1
echo "✅ LiveMix 客户端离线测试通过（0 积分）。"

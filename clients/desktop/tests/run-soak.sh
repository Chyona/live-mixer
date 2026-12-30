#!/usr/bin/env bash
#
# LiveMix 客户端稳定性循环验证（0 积分）。
#
# 重复执行完整离线测试套件 N 次，用于暴露偶发时序问题、端口/临时目录/标准路径
# 泄漏与未回收子进程。支持多 worker 并行（每个 worker 有独立 mock、TLS 代理、
# 临时目录、构建目录与 Qt 测试命名空间），适合高配置机器加速多轮验证。
#
# 用法：
#   clients/desktop/tests/run-soak.sh [--iterations N] [--parallel P] [--keep-logs DIR]
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ITERATIONS=3
PARALLEL=1
KEEP_LOGS=""
IS_WINDOWS=0
case "$(uname -s 2>/dev/null || true)" in
  MINGW*|MSYS*|CYGWIN*) IS_WINDOWS=1 ;;
esac

while [ "$#" -gt 0 ]; do
  case "$1" in
    -n|--iterations)
      [ "$#" -ge 2 ] || { echo "run-soak: --iterations 需要参数" >&2; exit 2; }
      ITERATIONS="$2"
      shift 2
      ;;
    -p|--parallel)
      [ "$#" -ge 2 ] || { echo "run-soak: --parallel 需要参数" >&2; exit 2; }
      PARALLEL="$2"
      shift 2
      ;;
    --keep-logs)
      [ "$#" -ge 2 ] || { echo "run-soak: --keep-logs 需要参数" >&2; exit 2; }
      KEEP_LOGS="$2"
      shift 2
      ;;
    -h|--help)
      sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "run-soak: 未知参数 $1" >&2
      exit 2
      ;;
  esac
done

for value in "$ITERATIONS" "$PARALLEL"; do
  case "$value" in
    ''|*[!0-9]*) echo "run-soak: iterations/parallel 必须是正整数" >&2; exit 2 ;;
  esac
done
[ "$ITERATIONS" -ge 1 ] || { echo "run-soak: iterations 必须 >= 1" >&2; exit 2; }
[ "$PARALLEL" -ge 1 ] || { echo "run-soak: parallel 必须 >= 1" >&2; exit 2; }

tmp_root="${TMPDIR:-/tmp}"
total_cores="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)"
WORKERS="$PARALLEL"
[ "$WORKERS" -gt "$ITERATIONS" ] && WORKERS="$ITERATIONS"

SOAK_DIR="$(mktemp -d "${tmp_root}/livemix-soak-$$.XXXXXX")"
LOG_DIR="$SOAK_DIR/logs"
mkdir -p "$LOG_DIR"

count_temp_dirs() {
  local prefix="$1" n=0 d
  for d in "$tmp_root"/livemix-client-tests-"$prefix".*; do
    [ -d "$d" ] && n=$((n + 1))
  done
  echo "$n"
}

run_worker() {
  local worker="$1"
  local rounds="$2"
  local namespace="$3"
  export LIVEMIX_TEST_NAMESPACE="$namespace"
  export LIVEMIX_TEST_BUILD_DIR="$SOAK_DIR/build-w${worker}"
  if [ -z "${JOBS:-}" ]; then
    local jobs=$(( total_cores / WORKERS ))
    [ "$jobs" -lt 2 ] && jobs=2
    export JOBS="$jobs"
  fi

  local i before after started elapsed log
  for i in $(seq 1 "$rounds"); do
    before="$(count_temp_dirs "$namespace")"
    started="$(date +%s)"
    log="$LOG_DIR/w${worker}-i${i}.log"
    if ! "$HERE/run-tests.sh" >"$log" 2>&1; then
      echo "run-soak: worker ${worker} 第 ${i} 轮失败（日志：${log}）" >&2
      tail -n 40 "$log" >&2 || true
      return 1
    fi
    elapsed=$(( $(date +%s) - started ))
    after="$(count_temp_dirs "$namespace")"
    if [ "$after" -gt "$before" ]; then
      echo "run-soak: worker ${worker} 发现未清理的测试临时目录（${before} -> ${after}）" >&2
      return 1
    fi
    echo "---------- [w${worker}] 第 ${i}/${rounds} 轮通过（${elapsed}s）----------"
  done
}

pids=()
for worker in $(seq 1 "$WORKERS"); do
  base=$(( ITERATIONS / WORKERS ))
  extra=$(( ITERATIONS % WORKERS ))
  rounds="$base"
  if [ "$worker" -le "$extra" ]; then
    rounds=$(( rounds + 1 ))
  fi
  run_worker "$worker" "$rounds" "soak-$$-w${worker}" &
  pids+=("$!")
done

failed=0
for pid in "${pids[@]}"; do
  if ! wait "$pid"; then
    failed=1
  fi
done

if [ "$failed" -ne 0 ]; then
  echo "run-soak: 存在失败的 worker，完整日志保留在 ${LOG_DIR}" >&2
  echo "run-soak: 构建缓存与临时目录保留在 ${SOAK_DIR}" >&2
  exit 1
fi

# 所有 worker 结束后做全局残留检查（并行运行时不会误伤其它 worker）。
if [ "$IS_WINDOWS" -eq 1 ]; then
  if tasklist //FI "IMAGENAME eq livemix_probe.exe" //NH 2>/dev/null \
      | grep -qi "livemix_probe.exe"; then
    echo "run-soak: 检测到残留的 livemix_probe 子进程" >&2
    exit 1
  fi
  if tasklist //FI "IMAGENAME eq mock-service-plane.exe" //NH 2>/dev/null \
      | grep -qi "mock-service-plane.exe"; then
    echo "run-soak: 检测到残留的 mock-service-plane 进程" >&2
    exit 1
  fi
else
  if pgrep -x livemix_probe >/dev/null 2>&1; then
    echo "run-soak: 检测到残留的 livemix_probe 子进程" >&2
    exit 1
  fi
  if pgrep -f 'mock-service-plane -listen' >/dev/null 2>&1; then
    echo "run-soak: 检测到残留的 mock-service-plane 进程" >&2
    exit 1
  fi
fi
leftover=0
for worker in $(seq 1 "$WORKERS"); do
  n="$(count_temp_dirs "soak-$$-w${worker}")"
  leftover=$(( leftover + n ))
done
if [ "$leftover" -gt 0 ]; then
  echo "run-soak: 检测到 ${leftover} 个未清理的测试临时目录" >&2
  exit 1
fi

if [ -n "$KEEP_LOGS" ]; then
  if ! mkdir -p "$KEEP_LOGS" || ! cp -R "$SOAK_DIR/logs/." "$KEEP_LOGS/"; then
    echo "run-soak: 保留日志到 ${KEEP_LOGS} 失败" >&2
    exit 1
  fi
  echo "run-soak: 运行日志已保留到 ${KEEP_LOGS}"
fi
rm -rf "$SOAK_DIR"
echo "✅ soak 通过：${WORKERS} worker 并行完成 ${ITERATIONS} 轮完整离线测试（0 积分）。"

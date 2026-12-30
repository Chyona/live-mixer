#!/usr/bin/env bash
#
# 防积分守卫：在离线测试前后校验不会意外调用真实付费服务。
#
# 用法：
#   clients/desktop/tests/guard-no-billing.sh check-env
#   clients/desktop/tests/guard-no-billing.sh audit-config <config.json>
#   clients/desktop/tests/guard-no-billing.sh preflight [--mock-url URL] [--config PATH]
#   clients/desktop/tests/guard-no-billing.sh postcheck [--mock-url URL] [--allow-unmatched] [--assert FILE]
#   clients/desktop/tests/guard-no-billing.sh ledger    [--mock-url URL]
#
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
MOCK_URL="${MOCK_URL:-http://127.0.0.1:18080}"

usage() {
  sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
}

fail() {
  echo "guard-no-billing: $*" >&2
  exit 1
}

is_mock_value() {
  local lower
  lower="$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')"
  case "$lower" in
    test*|mock*|dummy*|fake*|local*|sk-test*|sk-mock*) return 0 ;;
    *) return 1 ;;
  esac
}

check_env() {
  local offending=0
  local vars=(
    LIVEMIX_API_KEY
    APP_ASR_API_KEY
    APP_LLM_API_KEY
    APP_CAPCUT_MATE_API_KEY
    CAPCUT_MATE_API_KEY
    DASHSCOPE_API_KEY
    OPENAI_API_KEY
    ARK_API_KEY
    VOLC_ACCESSKEY
    VOLC_SECRET_KEY
  )
  for name in "${vars[@]}"; do
    local value="${!name:-}"
    if [ -z "$value" ]; then
      continue
    fi
    if ! is_mock_value "$value"; then
      echo "guard-no-billing: 检测到疑似真实密钥环境变量 ${name}（值已隐藏）。" >&2
      echo "  离线测试前请 unset ${name}，或改用 test-*/mock-* 占位值。" >&2
      offending=1
    fi
  done
  if [ "$offending" -ne 0 ]; then
    exit 1
  fi
  echo "guard-no-billing: 环境变量检查通过（无真实密钥）。"
}

require_loopback() {
  local url="$1"
  python3 - "$url" <<'PY'
import sys
import urllib.parse

url = sys.argv[1]
parsed = urllib.parse.urlparse(url)
if parsed.scheme not in ("http", "https") or parsed.hostname not in ("127.0.0.1", "localhost", "::1"):
    print(f"guard-no-billing: mock 地址必须是回环地址，当前为 {url!r}", file=sys.stderr)
    sys.exit(1)
PY
}

audit_config() {
  local path="$1"
  [ -f "$path" ] || fail "配置文件不存在：$path"
  python3 - "$path" <<'PY'
import json
import sys
import urllib.parse

path = sys.argv[1]
try:
    with open(path, encoding="utf-8") as f:
        cfg = json.load(f)
except Exception as exc:  # noqa: BLE001
    print(f"guard-no-billing: 读取配置失败：{exc}", file=sys.stderr)
    sys.exit(1)

service = cfg.get("service") if isinstance(cfg, dict) else None
if not isinstance(service, dict):
    print(f"guard-no-billing: 配置缺少 service 对象：{path}", file=sys.stderr)
    sys.exit(1)

errors = []
url = str(service.get("apiUrl") or "").strip()
if url:
    parsed = urllib.parse.urlparse(url)
    if parsed.hostname not in ("127.0.0.1", "localhost", "::1"):
        errors.append(f"service.apiUrl 指向非回环地址：{url}")
else:
    errors.append("service.apiUrl 未配置为本地 mock 网关")

key = str(service.get("apiKey") or "").strip()
allowed_prefixes = ("test", "mock", "dummy", "fake", "local", "sk-test", "sk-mock")
if key and not key.lower().startswith(allowed_prefixes):
    errors.append("service.apiKey 不是 mock 占位值（疑似真实密钥）")

if errors:
    for err in errors:
        print(f"guard-no-billing: {err}", file=sys.stderr)
    sys.exit(1)
print(f"guard-no-billing: 客户端配置检查通过（mock 网关：{url or '<empty>'}）。")
PY
}

wait_health() {
  local url="$1"
  local i
  for i in $(seq 1 60); do
    if curl -fsS --max-time 2 "$url/health" >/dev/null 2>&1; then
      return 0
    fi
    sleep 0.1
  done
  return 1
}

cmd_preflight() {
  local config=""
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --mock-url) MOCK_URL="$2"; shift 2 ;;
      --config) config="$2"; shift 2 ;;
      -h|--help) usage; exit 0 ;;
      *) fail "preflight 未知参数：$1" ;;
    esac
  done
  check_env
  require_loopback "$MOCK_URL"
  if ! wait_health "$MOCK_URL"; then
    fail "mock service plane 不可用：$MOCK_URL/health"
  fi
  if [ -n "$config" ]; then
    audit_config "$config"
  fi
  echo "guard-no-billing: preflight 通过（${MOCK_URL}）。"
}

cmd_postcheck() {
  local allow_unmatched=0
  local assert_file=""
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --mock-url) MOCK_URL="$2"; shift 2 ;;
      --allow-unmatched) allow_unmatched=1; shift ;;
      --assert) assert_file="$2"; shift 2 ;;
      -h|--help) usage; exit 0 ;;
      *) fail "postcheck 未知参数：$1" ;;
    esac
  done
  check_env
  require_loopback "$MOCK_URL"
  local stats
  stats="$(curl -fsS --max-time 5 "$MOCK_URL/__admin/stats")" || fail "无法读取 mock 账本统计"
  python3 - "$stats" "$allow_unmatched" <<'PY'
import json
import sys

stats = json.loads(sys.argv[1])
allow_unmatched = sys.argv[2] == "1"
# 使用跨 /__admin/reset 的终身统计，避免某个测试 reset 后掩盖之前的未匹配请求。
total = stats.get("lifetime_requests", stats.get("total_requests", 0))
unmatched = stats.get("lifetime_unmatched", stats.get("unmatched_requests", 0))
faulted = stats.get("lifetime_faulted", stats.get("faulted_requests", 0))
aborted = stats.get("lifetime_aborted", stats.get("aborted_requests", 0))
hosts = stats.get("lifetime_hosts") or stats.get("hosts") or []
print("guard-no-billing: mock 账本统计（累计）")
print(f"  total_requests={total} unmatched={unmatched} faulted={faulted} aborted={aborted}")
counts = stats.get("lifetime_counts") or stats.get("counts") or []
for item in counts[:30]:
    print(f"  {item.get('method', '?')} {item.get('path', '?')} x {item.get('count', 0)}")
if len(counts) > 30:
    print(f"  ... 另有 {len(counts) - 30} 条路由计数")

def loopback_host(host_value):
    value = str(host_value).strip()
    if "://" in value:
        value = value.split("://", 1)[1]
    if value.startswith("["):
        return value.startswith("[::1]")
    hostname = value.rsplit(":", 1)[0] if ":" in value else value
    return hostname in ("127.0.0.1", "localhost", "::1")

bad_hosts = [h for h in hosts if not loopback_host(h)]
if bad_hosts:
    print(f"guard-no-billing: mock 收到非回环 Host 的请求：{bad_hosts}", file=sys.stderr)
    sys.exit(1)
if unmatched > 0 and not allow_unmatched:
    print("guard-no-billing: 存在未匹配路由请求（可能调用了未模拟接口或拼错路径）", file=sys.stderr)
    sys.exit(1)
PY
  if [ -n "$assert_file" ]; then
    [ -f "$assert_file" ] || fail "断言文件不存在：$assert_file"
    local code
    code="$(curl -sS --max-time 5 -o /tmp/guard-no-billing-assert.$$ -w '%{http_code}' \
      -X POST -H 'Content-Type: application/json' --data-binary @"$assert_file" \
      "$MOCK_URL/__admin/assert" || true)"
    cat /tmp/guard-no-billing-assert.$$
    echo
    rm -f /tmp/guard-no-billing-assert.$$
    if [ "$code" != "200" ]; then
      fail "账本断言失败（HTTP ${code}）"
    fi
  fi
  echo "guard-no-billing: postcheck 通过。"
}

cmd_ledger() {
  while [ "$#" -gt 0 ]; do
    case "$1" in
      --mock-url) MOCK_URL="$2"; shift 2 ;;
      -h|--help) usage; exit 0 ;;
      *) fail "ledger 未知参数：$1" ;;
    esac
  done
  require_loopback "$MOCK_URL"
  curl -fsS --max-time 5 "$MOCK_URL/__admin/requests"
  echo
}

cmd="${1:-preflight}"
if [ "$#" -gt 0 ]; then
  shift
fi

case "$cmd" in
  check-env) check_env ;;
  audit-config)
    [ "$#" -ge 1 ] || fail "audit-config 需要配置文件路径"
    audit_config "$1"
    ;;
  preflight) cmd_preflight "$@" ;;
  postcheck) cmd_postcheck "$@" ;;
  ledger) cmd_ledger "$@" ;;
  -h|--help|help) usage ;;
  *) fail "未知命令：$cmd" ;;
esac

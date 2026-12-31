#!/usr/bin/env bash
# 编译 iOS 最新代码，安装到 iPhone 模拟器并启动 App。
#
# 用法：
#   ./scripts/run-simulator.sh                      # 编译 + 安装 + 启动
#   ./scripts/run-simulator.sh --test               # 先跑单元测试再安装启动
#   ./scripts/run-simulator.sh --device "iPhone 18 Pro"
#   ./scripts/run-simulator.sh --test --device "iPhone 17"
#
# 也可通过环境变量 DEVICE_NAME 指定模拟器名称。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUNDLE_ID="com.yihuijian.mobile"
DERIVED_DATA="${ROOT}/build/DerivedData"
APP_PATH="${DERIVED_DATA}/Build/Products/Debug-iphonesimulator/LiveMix.app"
RESULT_BUNDLE="${ROOT}/build/TestResults.xcresult"

RUN_TESTS=false
DEVICE_NAME="${DEVICE_NAME:-}"
PROJECT_NAME="LiveMix.xcodeproj"
SCHEME_NAME="LiveMix"

usage() {
  sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --test)
      RUN_TESTS=true
      shift
      ;;
    --device)
      if [[ $# -lt 2 ]]; then
        echo "--device 需要提供模拟器名称" >&2
        exit 1
      fi
      DEVICE_NAME="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "未知参数：$1" >&2
      usage >&2
      exit 1
      ;;
  esac
done

# 本机 xcode-select 可能指向 CommandLineTools，此时回退到 Xcode.app。
if ! xcodebuild -version >/dev/null 2>&1 || ! xcrun simctl list devices >/dev/null 2>&1; then
  if [[ -d /Applications/Xcode.app/Contents/Developer ]]; then
    export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
  else
    echo "未找到可用的 Xcode，请安装 Xcode 或设置 DEVELOPER_DIR。" >&2
    exit 1
  fi
fi
if ! xcodebuild -version >/dev/null 2>&1; then
  echo "xcodebuild 不可用，请设置 DEVELOPER_DIR 指向 Xcode.app/Contents/Developer。" >&2
  exit 1
fi

DEV_DIR="${DEVELOPER_DIR:-$(xcode-select -p)}"
XCODE_ROOT="$(cd "${DEV_DIR}/../.." 2>/dev/null && pwd || true)"
SIM_APP=""
for candidate in \
  "${DEV_DIR}/Applications/Simulator.app" \
  "${XCODE_ROOT}/Contents/Applications/DeviceHub.app"; do
  if [[ -d "${candidate}" ]]; then
    SIM_APP="${candidate}"
    break
  fi
done

DEVICE_ID="$(xcrun simctl list devices available -j | python3 -c '
import json, sys

name = sys.argv[1].strip()
devices = json.load(sys.stdin).get("devices", {})
candidates = []
for runtime in sorted(devices, reverse=True):
    for device in devices[runtime]:
        if not device.get("isAvailable"):
            continue
        if "iPhone" not in device.get("name", ""):
            continue
        candidates.append(device)
if not candidates:
    raise SystemExit("No available iPhone simulator found")
if name:
    for device in candidates:
        if device.get("name") == name:
            print(device["udid"])
            raise SystemExit
    for device in candidates:
        if name in device.get("name", ""):
            print(device["udid"])
            raise SystemExit
    available = ", ".join(sorted({device.get("name", "") for device in candidates}))
    raise SystemExit(f"No iPhone simulator matching \"{name}\"; available: {available}")
print(candidates[0]["udid"])
' "${DEVICE_NAME}")"
DEVICE_LABEL="$(xcrun simctl list devices | grep "${DEVICE_ID}" | head -1 | sed 's/^ *//')"
echo "使用模拟器：${DEVICE_LABEL:-${DEVICE_ID}}"

cd "${ROOT}"

if [[ "${RUN_TESTS}" == "true" ]]; then
  echo "运行 iOS 单元测试…"
  rm -rf "${RESULT_BUNDLE}"
  xcodebuild test \
    -project "${PROJECT_NAME}" \
    -scheme "${SCHEME_NAME}" \
    -sdk iphonesimulator \
    -destination "platform=iOS Simulator,id=${DEVICE_ID}" \
    -derivedDataPath "${DERIVED_DATA}" \
    -resultBundlePath "${RESULT_BUNDLE}" \
    -quiet
  echo "测试通过，结果：${RESULT_BUNDLE}"
fi

echo "编译最新代码…"
xcodebuild build \
  -project "${PROJECT_NAME}" \
  -scheme "${SCHEME_NAME}" \
  -sdk iphonesimulator \
  -destination "platform=iOS Simulator,id=${DEVICE_ID}" \
  -derivedDataPath "${DERIVED_DATA}" \
  -quiet

if [[ ! -d "${APP_PATH}" ]]; then
  echo "未找到编译产物：${APP_PATH}" >&2
  exit 1
fi

echo "启动模拟器…"
xcrun simctl boot "${DEVICE_ID}" >/dev/null 2>&1 || true
if [[ -n "${SIM_APP}" ]]; then
  open "${SIM_APP}" >/dev/null 2>&1 || true
fi
xcrun simctl bootstatus "${DEVICE_ID}" -b >/dev/null

echo "安装并启动 ${BUNDLE_ID}…"
xcrun simctl terminate "${DEVICE_ID}" "${BUNDLE_ID}" >/dev/null 2>&1 || true
xcrun simctl install "${DEVICE_ID}" "${APP_PATH}"
xcrun simctl launch "${DEVICE_ID}" "${BUNDLE_ID}"

echo "完成：${APP_PATH}"

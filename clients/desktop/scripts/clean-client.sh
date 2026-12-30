#!/usr/bin/env bash
#
# LiveMix Studio — macOS 本地测试数据清理脚本。
#
# 只清理开发/测试运行客户端过程中产生的本地数据与缓存，并删除项目 build 目录中
# 编译生成的开发版 LiveMixStudio.app，让下一次启动等同于新用户首次安装；
# 不处理 /Applications 中安装的应用包或 dist 安装包。录制视频和用户成片始终保留。
#
# Examples:
#   ./scripts/clean-client.sh
#   ./scripts/clean-client.sh --clean-data
#   ./scripts/clean-client.sh --dry-run
#
set -euo pipefail

ASSUME_YES=0
KEEP_DATA=1
DRY_RUN=0

usage() {
    cat <<'EOF'
LiveMix Studio 本地测试数据清理脚本（macOS）

用法:
  ./scripts/clean-client.sh [选项]

清理内容:
  默认（与 --keep-data 效果相同）清理应用运行数据，并保留本地数据：
  1. 应用运行数据：缓存、日志、偏好设置、开机启动项、已保存窗口状态、
     更新临时文件
  2. 编译产物：项目 build 目录下编译生成的开发版 LiveMixStudio.app
     （build、build-dmg 等构建目录中的 app 包）
  3. 本地数据（数据库、配置、设备标识、历史记录）默认保留；传入
     --clean-data 时一并清理，执行前会提示确认

录制视频与用户成片（Recordings、Exports、口播成片、数字人口播、混剪成片、
剪映草稿等）始终保留。

选项:
  -y, --yes          不交互确认，执行清理
  --keep-data        保留本地数据（默认行为）
  --clean-data       同时清理本地数据（数据库、配置、设备标识、历史记录）
  --dry-run          仅列出将会清理的内容，不执行任何删除
  -h, --help         显示帮助

示例:
  ./scripts/clean-client.sh                 # 交互确认后清理缓存与日志，保留本地数据
  ./scripts/clean-client.sh --clean-data    # 连同本地数据一起清理（会提示确认）
  ./scripts/clean-client.sh --yes           # 不询问，清理缓存与日志，保留本地数据
  ./scripts/clean-client.sh --dry-run       # 预览将清理哪些内容
EOF
}

info() {
    printf '\n==> %s\n' "$1"
}

warn() {
    printf '警告: %s\n' "$1" >&2
}

fail() {
    printf '错误: %s\n' "$1" >&2
    exit 1
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -y|--yes)
            ASSUME_YES=1
            ;;
        --keep-data)
            KEEP_DATA=1
            ;;
        --clean-data)
            KEEP_DATA=0
            ;;
        --dry-run)
            DRY_RUN=1
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            printf '错误: 未知参数 %s\n\n' "$1" >&2
            usage >&2
            exit 1
            ;;
    esac
    shift
done

[ "$(uname -s)" = "Darwin" ] || fail "本脚本仅支持 macOS。"

HOME_DIR="${HOME:?HOME 未设置}"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

APP_SUPPORT_PARENT="$HOME_DIR/Library/Application Support/LiveMix"
APP_SUPPORT_DIR="$APP_SUPPORT_PARENT/LiveMix Studio"
CONFIG_PARENT="$HOME_DIR/Library/Preferences/LiveMix"
CONFIG_DIR="$CONFIG_PARENT/LiveMix Studio"
PREFS_PLIST="$HOME_DIR/Library/Preferences/com.livemix.studio.plist"
CACHE_PARENT="$HOME_DIR/Library/Caches/LiveMix"
LOG_DIR="$HOME_DIR/Library/Logs/LiveMix Studio"
LEGACY_DEV_DIR="$HOME_DIR/.livemix"
LAUNCH_AGENT="$HOME_DIR/Library/LaunchAgents/com.livemix.studio.plist"
SAVED_STATE="$HOME_DIR/Library/Saved Application State/com.livemix.studio.savedState"
BUNDLE_ID="com.livemix.studio"

path_exists() {
    [ -e "$1" ] || [ -L "$1" ]
}

format_size() {
    du -sh "$1" 2>/dev/null | awk '{print $1}'
}

confirm() {
    local prompt="$1" default="${2:-n}" answer=""
    if [ "$ASSUME_YES" -eq 1 ]; then
        return 0
    fi
    printf '%s' "$prompt"
    IFS= read -r answer || true
    answer="${answer:-$default}"
    case "$answer" in
        y|Y|yes|YES) return 0 ;;
        *) return 1 ;;
    esac
}

# 仅匹配正在运行的 LiveMix Studio 应用进程，避免误伤同名进程。
find_app_pids() {
    local pid cmd
    for pid in $(pgrep -x LiveMixStudio 2>/dev/null || true); do
        cmd="$(ps -p "$pid" -o command= 2>/dev/null || true)"
        case "$cmd" in
            *LiveMixStudio.app/Contents/MacOS/LiveMixStudio*)
                printf '%s\n' "$pid"
                ;;
        esac
    done
}

# ---------------------------------------------------------------------------
# 收集清理目标
# ---------------------------------------------------------------------------

# 缓存、日志、偏好设置、开机启动项等运行数据（始终清理）
STATE_TARGETS=()
for path in \
    "$CACHE_PARENT" \
    "$LOG_DIR" \
    "$PREFS_PLIST" \
    "$LAUNCH_AGENT" \
    "$SAVED_STATE" \
    "$HOME_DIR/Library/Application Support/$BUNDLE_ID" \
    "$HOME_DIR/Library/Caches/$BUNDLE_ID" \
    "$HOME_DIR/Library/HTTPStorages/$BUNDLE_ID" \
    "$HOME_DIR/Library/WebKit/$BUNDLE_ID" \
    "$HOME_DIR/Library/Cookies/$BUNDLE_ID.binarycookies" \
    "$HOME_DIR/Library/Application Scripts/$BUNDLE_ID" \
    "$HOME_DIR/Library/Preferences/$BUNDLE_ID" \
    "$HOME_DIR/Library/Containers/$BUNDLE_ID"; do
    if path_exists "$path"; then
        STATE_TARGETS+=("$path")
    fi
done

# 应用自动更新/安装时可能遗留的临时目录
TEMP_TARGETS=()
while IFS= read -r path; do
    [ -n "$path" ] && TEMP_TARGETS+=("$path")
done < <(
    find /tmp "${TMPDIR:-/tmp}" -maxdepth 1 \
        \( -name 'livemix-update-*' -o -name 'livemix-mount-*' \) \
        2>/dev/null
)

# 编译产物：项目 build*/ 目录下编译生成的开发版应用包（始终清理）
APP_BUNDLE_TARGETS=()
for build_dir in "$PROJECT_ROOT"/build "$PROJECT_ROOT"/build-*; do
    [ -d "$build_dir" ] || continue
    for app in \
        "$build_dir/LiveMixStudio.app" \
        "$build_dir/Debug/LiveMixStudio.app" \
        "$build_dir/Release/LiveMixStudio.app"; do
        if path_exists "$app"; then
            APP_BUNDLE_TARGETS+=("$app")
        fi
    done
done

# 本地数据：全新安装测试必须删除，否则会带上旧用户的数据库/配置/设备标识
DATA_TARGETS=()
if [ "$KEEP_DATA" -eq 0 ]; then
    for path in \
        "$APP_SUPPORT_DIR" \
        "$CONFIG_DIR" \
        "$LEGACY_DEV_DIR"; do
        if path_exists "$path"; then
            DATA_TARGETS+=("$path")
        fi
    done
fi

# 始终保留的路径（仅用于展示）
PRESERVED_PATHS=(
    "$HOME_DIR/Movies/LiveMix/Recordings"
    "$HOME_DIR/Movies/LiveMix/Exports"
    "$HOME_DIR/Movies/LiveMix/口播成片"
    "$HOME_DIR/Movies/LiveMix/数字人口播"
    "$HOME_DIR/Movies/LiveMix/混剪成片"
    "$HOME_DIR/Movies/LiveMix/CapDraft"
    "$HOME_DIR/Movies/JianyingPro"
)

print_paths() {
    local path
    if [ "$#" -eq 0 ]; then
        printf '  （无）\n'
        return 0
    fi
    for path in "$@"; do
        if path_exists "$path"; then
            printf '  - %s (%s)\n' "$path" "$(format_size "$path")"
        fi
    done
}

printf 'LiveMix Studio 本地测试数据清理\n'
printf '数据根目录: %s\n' "$HOME_DIR"

# ---------------------------------------------------------------------------
# 退出正在运行的应用，避免清理数据库时损坏数据
# ---------------------------------------------------------------------------

RUNNING_PIDS="$(find_app_pids)"
if [ -n "$RUNNING_PIDS" ]; then
    if [ "$DRY_RUN" -eq 1 ]; then
        printf '\n提示: 检测到 LiveMix Studio 正在运行（PID: %s），实际执行时会先退出应用。\n' \
            "$(printf '%s' "$RUNNING_PIDS" | tr '\n' ' ')"
    else
        info "检测到 LiveMix Studio 正在运行"
        printf '  PID: %s\n' "$(printf '%s' "$RUNNING_PIDS" | tr '\n' ' ')"
        if ! confirm '需要先退出应用才能清理本地数据，是否现在退出？[Y/n] ' y; then
            fail "已取消。请先手动退出 LiveMix Studio 后重试。"
        fi
        /usr/bin/osascript -e 'tell application id "com.livemix.studio" to quit' \
            >/dev/null 2>&1 || true
        for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
            [ -z "$(find_app_pids)" ] && break
            sleep 0.25
        done
        if [ -n "$(find_app_pids)" ]; then
            fail "应用未能自动退出，请手动退出 LiveMix Studio 后重试。"
        fi
        printf '  应用已退出\n'
    fi
fi

# ---------------------------------------------------------------------------
# 展示清理计划
# ---------------------------------------------------------------------------

info "将清理以下内容"
printf ' [运行缓存 / 日志 / 偏好设置 / 临时文件]\n'
if [ "${#STATE_TARGETS[@]}" -gt 0 ]; then
    print_paths "${STATE_TARGETS[@]}"
fi
if [ "${#TEMP_TARGETS[@]}" -gt 0 ]; then
    print_paths "${TEMP_TARGETS[@]}"
fi
if [ "${#STATE_TARGETS[@]}" -eq 0 ] && [ "${#TEMP_TARGETS[@]}" -eq 0 ]; then
    printf '  （无）\n'
fi

printf ' [编译产物]\n'
if [ "${#APP_BUNDLE_TARGETS[@]}" -gt 0 ]; then
    print_paths "${APP_BUNDLE_TARGETS[@]}"
else
    printf '  （无）\n'
fi

printf ' [本地数据]\n'
if [ "$KEEP_DATA" -eq 1 ]; then
    printf '  默认保留（数据库、配置、设备标识、历史记录）；使用 --clean-data 可一并清理\n'
elif [ "${#DATA_TARGETS[@]}" -gt 0 ]; then
    printf '  以下为本地数据（数据库、配置、设备标识、历史记录），\n'
    printf '  必须删除才能模拟全新用户首次安装：\n'
    print_paths "${DATA_TARGETS[@]}"
else
    printf '  （无）\n'
fi

printf ' [始终保留]\n'
for path in "${PRESERVED_PATHS[@]}"; do
    if path_exists "$path"; then
        printf '  - %s (%s)\n' "$path" "$(format_size "$path")"
    fi
done

if [ "$DRY_RUN" -eq 1 ]; then
    printf '\n==> dry-run：未删除任何文件。\n'
    exit 0
fi

# ---------------------------------------------------------------------------
# 确认后执行清理
# ---------------------------------------------------------------------------

if [ "${#DATA_TARGETS[@]}" -gt 0 ]; then
    if ! confirm '确认删除以上内容（包含本地数据，将重置为全新用户）？[y/N] ' n; then
        printf '\n已取消，未删除任何文件。\n'
        exit 0
    fi
else
    if ! confirm '确认清理以上内容？[y/N] ' n; then
        printf '\n已取消，未删除任何文件。\n'
        exit 0
    fi
fi

remove_path() {
    local path="$1" size=""
    if ! path_exists "$path"; then
        return 0
    fi
    size="$(format_size "$path" || true)"
    if ! rm -rf -- "$path" 2>/dev/null; then
        warn "无法删除 $path"
        return 1
    fi
    printf '  已删除 %s (%s)\n' "$path" "${size:-?}"
}

remove_empty_parent() {
    local dir="$1"
    if [ -d "$dir" ] && rmdir "$dir" 2>/dev/null; then
        printf '  已删除空目录 %s\n' "$dir"
    fi
}

info "清理缓存、日志与临时文件"
if [ "${#STATE_TARGETS[@]}" -gt 0 ]; then
    for path in "${STATE_TARGETS[@]}"; do
        case "$path" in
            "$LAUNCH_AGENT")
                /bin/launchctl bootout "gui/$(id -u)/$BUNDLE_ID" >/dev/null 2>&1 || true
                ;;
            "$PREFS_PLIST")
                /usr/bin/defaults delete "$BUNDLE_ID" >/dev/null 2>&1 || true
                ;;
        esac
        remove_path "$path" || true
    done
fi
if [ "${#TEMP_TARGETS[@]}" -gt 0 ]; then
    for path in "${TEMP_TARGETS[@]}"; do
        remove_path "$path" || true
    done
fi
if [ "${#STATE_TARGETS[@]}" -eq 0 ] && [ "${#TEMP_TARGETS[@]}" -eq 0 ]; then
    printf '  无需清理\n'
fi

info "清理编译产物"
if [ "${#APP_BUNDLE_TARGETS[@]}" -gt 0 ]; then
    for path in "${APP_BUNDLE_TARGETS[@]}"; do
        remove_path "$path" || true
    done
else
    printf '  无需清理\n'
fi

info "清理本地数据"
if [ "$KEEP_DATA" -eq 1 ]; then
    printf '  默认保留（使用 --clean-data 可一并清理）\n'
elif [ "${#DATA_TARGETS[@]}" -gt 0 ]; then
    for path in "${DATA_TARGETS[@]}"; do
        remove_path "$path" || true
    done
    remove_empty_parent "$APP_SUPPORT_PARENT"
    remove_empty_parent "$CONFIG_PARENT"
else
    printf '  无需清理\n'
fi

info "清理完成"
printf '录制视频与用户成片已保留，未做任何改动。\n'

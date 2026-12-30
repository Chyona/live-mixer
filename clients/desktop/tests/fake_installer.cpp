// LiveMix 客户端 Windows 自动升级测试专用：模拟 NSIS 安装器的静默启动与握手行为。
//
// 仅测试使用，不修改 LiveMix 源码。tst_livemix_update 会把本程序复制为待安装的
// 更新包（SHELEXECUTEExW "runas" + "/S" 启动），并由与可执行文件同目录的
// fake-installer.ini 控制行为：
//   mode=ready   准备完成后 SetEvent("LiveMixStudioUpdateSwapReady")，等待旧进程退出
//   mode=failed  失败时 SetEvent("LiveMixStudioUpdateSwapFailed")
//   mode=exit    直接退出（模拟老版本安装器或异常退出，不发送任何握手事件）
//   mode=sleep   仅休眠（模拟占用安装目录的旧实例 / 正在运行的 LiveMixStudio.exe）
// 其余键：delay_ms（动作前延迟）、hold_ms（动作后保持存活时间）、exit_code、
// marker（每次运行追加一行 run=<pid> 及运行信息，供测试断言）。
//
// 事件名必须与 clients/desktop/src/services/UpdateService.cpp 及 scripts/LiveMixStudio.nsi
// 中的约定保持一致。

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <string>

namespace {

constexpr wchar_t kSwapReadyEvent[] = L"LiveMixStudioUpdateSwapReady";
constexpr wchar_t kSwapFailedEvent[] = L"LiveMixStudioUpdateSwapFailed";

std::wstring widen(const std::string &text)
{
    if (text.empty()) {
        return std::wstring();
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return std::wstring();
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length);
    return result;
}

std::string narrow(const std::wstring &text)
{
    if (text.empty()) {
        return std::string();
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    if (length <= 0) {
        return std::string();
    }
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring executablePath()
{
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    buffer.resize(length);
    return buffer;
}

std::wstring executableDirectory()
{
    std::wstring path = executablePath();
    const size_t separator = path.find_last_of(L"\\/");
    if (separator != std::wstring::npos) {
        path.resize(separator + 1);
    }
    return path;
}

// 读取与可执行文件同目录的 fake-installer.ini（UTF-8，key=value 每行一条）。
std::string readConfigValue(const std::string &key, const std::string &fallback)
{
    const std::wstring iniPath = executableDirectory() + L"fake-installer.ini";
    HANDLE file = CreateFileW(iniPath.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return fallback;
    }
    std::string content;
    char chunk[4096];
    DWORD read = 0;
    while (ReadFile(file, chunk, sizeof(chunk), &read, nullptr) && read > 0) {
        content.append(chunk, read);
        if (content.size() > 64 * 1024) {
            break;
        }
    }
    CloseHandle(file);
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF
        && static_cast<unsigned char>(content[1]) == 0xBB
        && static_cast<unsigned char>(content[2]) == 0xBF) {
        content.erase(0, 3);
    }
    const std::string wanted = key + "=";
    size_t pos = 0;
    while (pos <= content.size()) {
        size_t end = content.find('\n', pos);
        if (end == std::string::npos) {
            end = content.size();
        }
        std::string line = content.substr(pos, end - pos);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.pop_back();
        }
        if (line.compare(0, wanted.size(), wanted) == 0) {
            return line.substr(wanted.size());
        }
        pos = end + 1;
    }
    return fallback;
}

int intConfigValue(const std::string &key, int fallback)
{
    const std::string text = readConfigValue(key, std::string());
    if (text.empty()) {
        return fallback;
    }
    return std::atoi(text.c_str());
}

bool signalEvent(const wchar_t *name)
{
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    if (!event) {
        return false;
    }
    const BOOL ok = SetEvent(event);
    CloseHandle(event);
    return ok != FALSE;
}

void appendMarker(const std::string &markerPath, const std::string &content)
{
    if (markerPath.empty()) {
        return;
    }
    const std::wstring widePath = widen(markerPath);
    HANDLE file = CreateFileW(widePath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD written = 0;
    WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    CloseHandle(file);
}

std::string joinArguments(int argc, wchar_t **argv)
{
    std::string joined;
    for (int i = 1; i < argc; ++i) {
        if (!joined.empty()) {
            joined += ' ';
        }
        joined += narrow(argv[i]);
    }
    return joined;
}

} // namespace

int wmain(int argc, wchar_t **argv)
{
    const std::string mode = readConfigValue("mode", "exit");
    const int delayMs = intConfigValue("delay_ms", 0);
    const int holdMs = intConfigValue("hold_ms", 0);
    const int defaultExit = mode == "failed" ? 1 : (mode == "exit" ? 3 : 0);
    const int exitCode = intConfigValue("exit_code", defaultExit);
    const std::string markerPath = readConfigValue("marker", std::string());

    if (delayMs > 0) {
        Sleep(static_cast<DWORD>(delayMs));
    }

    std::string eventResult = "none";
    bool signaled = false;
    if (mode == "ready") {
        signaled = signalEvent(kSwapReadyEvent);
        eventResult = signaled ? "ready" : "ready-failed";
    } else if (mode == "failed") {
        signaled = signalEvent(kSwapFailedEvent);
        eventResult = signaled ? "failed" : "failed-failed";
    }

    std::string marker;
    marker += "run=" + std::to_string(GetCurrentProcessId()) + "\n";
    marker += "mode=" + mode + "\n";
    marker += "event=" + eventResult + "\n";
    marker += "exe=" + narrow(executablePath()) + "\n";
    marker += "args=" + joinArguments(argc, argv) + "\n";
    appendMarker(markerPath, marker);

    if (holdMs > 0) {
        Sleep(static_cast<DWORD>(holdMs));
    }
    return exitCode;
}

#else

int main()
{
    return 0;
}

#endif

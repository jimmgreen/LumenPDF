#pragma once
// setup_engine.h —— 安装 / 卸载的实际工作（无界面）。与原 Inno Setup 脚本（installer/LumenPDF.iss）行为一致：
//   · 按当前用户安装、无需管理员；默认 %LOCALAPPDATA%\Programs\LumenPDF，可换到任何当前用户可写的位置
//   · 卸载登记沿用原 AppId 的键名（{6F1C…}_is1）：从 Inno 版升级时“应用和功能”里仍只有一项，旧 unins000.* 清掉
//   · 文件关联 / 右键合并由 LumenPDF.exe --register-shell 写入（与程序内“更多 → 系统”同一份代码）
//   · 卸载只删安装清单里的文件与空目录；%LOCALAPPDATA%\LumenPDF 的设置与最近记录默认保留
#include "setup_payload.h"

#include <cstdint>
#include <functional>
#include <string>

namespace lpdf::setup {

inline constexpr wchar_t kUninstallKeyName[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{6F1C2A7E-5B8D-4E1A-9C3F-4C756D656E50}_is1";

// 沙盒（LPDF_SETUP_SANDBOX=1，自测用）：卸载登记换成 “…_is1-sandbox”、快捷方式叫 “LumenPDF Setup Test”，
// 不写文件关联——在已经装了 LumenPDF 的机器上试装不会顶掉正式安装的登记。
void SetSandbox(bool on);
bool Sandbox();
inline constexpr wchar_t kFileList[] = L"setup-files.txt";
inline constexpr wchar_t kUninstaller[] = L"uninstall.exe";

// 已有安装（读卸载登记；兼容 Inno 写的 “Inno Setup: App Path”）。
struct Existing {
    bool found = false;
    fs::path dir;
    std::wstring version;
    bool legacy = false;      // Inno 版（目录里有 unins000.exe）
    bool desktop = false;     // 桌面快捷方式在
    bool assoc = false;       // 已登记 PDF 打开方式
    bool merge = false;       // 右键“使用 LumenPDF 合并”在
};
Existing FindExisting();
fs::path DefaultInstallDir();
// 用户在文件夹对话框里选的位置：不叫 LumenPDF 时在下面建 LumenPDF 子目录（防止装进 / 卸载掉别人的文件夹）。
fs::path NormalizePickedDir(const fs::path& picked);
// 位置能否安装（不创建任何东西）：空串 = 可以；否则是给用户看的原因。
std::wstring CheckInstallDir(const fs::path& dir, uint64_t need_bytes);

struct Options {
    fs::path dir;
    bool desktop = true;
    bool assoc = true;
    bool merge = true;
};

enum class Status { Ok, Busy, Failed };
struct Outcome {
    Status status = Status::Ok;
    std::wstring message;
};
using Progress = std::function<void(float fraction, const std::wstring& text)>;

// 关闭目录里正在运行的 LumenPDF（逐窗口发 WM_CLOSE，未保存的文档由程序自己询问；绝不强杀）。
// 返回 true = 已经没有在运行的实例。
bool CloseRunning(const fs::path& dir, unsigned wait_ms);

Outcome Install(Payload& payload, const Options& options, const Progress& progress);
Outcome Uninstall(const fs::path& dir, bool remove_user_data, const Progress& progress);

bool LaunchApp(const fs::path& dir);
// 卸载程序在安装目录里运行时：复制到 %TEMP% 再从那里运行（自己才能被删掉）。成功返回 true（调用方退出）。
bool RelaunchFromTemp(const fs::path& self, const fs::path& dir, const std::wstring& extra_args);
// 临时副本卸载完后：退出后由 cmd 删掉自己。
void ScheduleSelfDelete(const fs::path& self);

void Log(std::wstring_view line);
fs::path LogPath();
std::wstring FormatBytes(uint64_t bytes);

}  // namespace lpdf::setup

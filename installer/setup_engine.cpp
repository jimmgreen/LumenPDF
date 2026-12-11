// setup_engine.cpp —— 安装 / 卸载步骤：关闭运行中的实例、逐文件暂存后替换（失败整体回滚）、快捷方式、
// 卸载登记、外壳注册；卸载按清单删除。全部只写当前用户（HKCU / 用户目录），不需要管理员。
#include "setup_engine.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>

namespace lpdf::setup {
namespace {

bool g_sandbox = false;
const wchar_t* UninstallKey() {
    static const std::wstring sandbox = std::wstring(kUninstallKeyName) + L"-sandbox";
    return g_sandbox ? sandbox.c_str() : kUninstallKeyName;
}
const wchar_t* ShortcutName() { return g_sandbox ? L"LumenPDF Setup Test.lnk" : L"LumenPDF.lnk"; }

std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

fs::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    fs::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) result = path;
    CoTaskMemFree(path);
    return result;
}

std::wstring RegString(HKEY root, const wchar_t* key, const wchar_t* name) {
    wchar_t buffer[2048]{};
    DWORD size = sizeof buffer;
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) return {};
    return buffer;
}

bool RegKeyExists(HKEY root, const std::wstring& key) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(root, key.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return false;
    RegCloseKey(h);
    return true;
}

bool SetString(HKEY key, const wchar_t* name, const std::wstring& value) {
    return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool SetDword(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof value) == ERROR_SUCCESS;
}

struct CoInit {
    HRESULT hr;
    CoInit() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)) {}
    ~CoInit() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

template <class T>
struct Com {
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() const { return p; }
};

fs::path ShortcutTarget(const fs::path& lnk) {
    Com<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return {};
    Com<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&file))) || FAILED(file->Load(lnk.c_str(), STGM_READ))) return {};
    wchar_t target[MAX_PATH]{};
    if (FAILED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) return {};
    return target;
}

bool CreateShortcut(const fs::path& lnk, const fs::path& exe) {
    Com<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    link->SetPath(exe.c_str());
    link->SetWorkingDirectory(exe.parent_path().c_str());
    link->SetIconLocation(exe.c_str(), 0);
    link->SetDescription(L"本地 PDF 阅读、批注与页面整理");
    Com<IPersistFile> file;
    if (FAILED(link->QueryInterface(IID_PPV_ARGS(&file)))) return false;
    std::error_code ec;
    fs::create_directories(lnk.parent_path(), ec);
    return SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

fs::path StartMenuShortcut() { return KnownFolder(FOLDERID_Programs) / ShortcutName(); }
fs::path DesktopShortcut() { return KnownFolder(FOLDERID_Desktop) / ShortcutName(); }

bool SamePath(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::equivalent(a, b, ec)) return true;
    return Lower(fs::absolute(a, ec).lexically_normal().wstring()) == Lower(fs::absolute(b, ec).lexically_normal().wstring());
}

// 快捷方式指向本安装目录的 LumenPDF.exe 时才算“我们的”。
bool OurShortcut(const fs::path& lnk, const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(lnk, ec)) return false;
    const fs::path target = ShortcutTarget(lnk);
    return !target.empty() && SamePath(target.parent_path(), dir);
}

bool RunHidden(const fs::path& exe, const std::wstring& args, DWORD wait_ms, DWORD* code) {
    std::wstring command = L"\"" + exe.wstring() + L"\" " + args;
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    const std::wstring cwd = exe.parent_path().wstring();
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    const DWORD waited = WaitForSingleObject(pi.hProcess, wait_ms);
    DWORD exit_code = STILL_ACTIVE;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    if (code) *code = exit_code;
    return waited == WAIT_OBJECT_0;
}

// 目录里正在运行的 LumenPDF 进程。
std::vector<DWORD> RunningIn(const fs::path& dir) {
    std::vector<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W entry{sizeof entry};
    const std::wstring root = Lower(fs::absolute(dir).lexically_normal().wstring());
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry)) {
        if (_wcsicmp(entry.szExeFile, L"LumenPDF.exe") != 0 || entry.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t image[MAX_PATH * 2]{};
        DWORD size = static_cast<DWORD>(std::size(image));
        if (QueryFullProcessImageNameW(process, 0, image, &size)) {
            const std::wstring parent = Lower(fs::path(image).parent_path().lexically_normal().wstring());
            if (parent == root) pids.push_back(entry.th32ProcessID);
        }
        CloseHandle(process);
    }
    CloseHandle(snap);
    return pids;
}

struct CloseContext {
    const std::vector<DWORD>* pids;
};

BOOL CALLBACK CloseWindowProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<CloseContext*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (std::find(ctx->pids->begin(), ctx->pids->end(), pid) != ctx->pids->end() && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER))
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}

// 安装清单（上一版装了哪些文件）。
std::vector<std::wstring> ReadFileList(const fs::path& dir) {
    std::vector<std::wstring> list;
    std::ifstream in(dir / kFileList, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const std::wstring path = FromUtf8(line);
        if (SafeRelativePath(path)) list.push_back(path);
    }
    return list;
}

bool WriteFileList(const fs::path& dir, const Manifest& manifest) {
    std::ofstream out(dir / kFileList, std::ios::binary | std::ios::trunc);
    out << "# LumenPDF " << manifest.version << " 安装的文件（卸载时按此删除；请勿修改）\n";
    for (const auto& f : manifest.files) out << ToUtf8(f.path) << "\n";
    return static_cast<bool>(out);
}

bool WriteAll(const fs::path& path, const uint8_t* data, uint64_t size) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    while (ok && size) {
        const DWORD chunk = static_cast<DWORD>(std::min<uint64_t>(size, 1u << 22));
        DWORD wrote = 0;
        ok = WriteFile(h, data, chunk, &wrote, nullptr) && wrote == chunk;
        data += chunk;
        size -= chunk;
    }
    ok = CloseHandle(h) && ok;
    return ok;
}

// 删空目录（自底向上），不碰仍有文件的目录。
void RemoveEmptyDirs(const fs::path& dir) {
    std::error_code ec;
    std::vector<fs::path> dirs;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_directory(ec)) dirs.push_back(it->path());
    std::sort(dirs.begin(), dirs.end(), [](const fs::path& a, const fs::path& b) { return a.wstring().size() > b.wstring().size(); });
    for (const auto& d : dirs) RemoveDirectoryW(d.c_str());
    RemoveDirectoryW(dir.c_str());
}

std::wstring Today() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    wchar_t buffer[16]{};
    std::wcsftime(buffer, 16, L"%Y%m%d", &local);
    return buffer;
}

uint64_t NearestFree(const fs::path& dir) {
    std::error_code ec;
    fs::path probe = dir;
    while (!probe.empty() && !fs::exists(probe, ec)) {
        if (probe == probe.parent_path()) break;
        probe = probe.parent_path();
    }
    ULARGE_INTEGER free{};
    if (!GetDiskFreeSpaceExW(probe.c_str(), &free, nullptr, nullptr)) return UINT64_MAX;
    return free.QuadPart;
}

}  // namespace

void SetSandbox(bool on) { g_sandbox = on; }
bool Sandbox() { return g_sandbox; }

// ---------------------------------------------------------------- 日志

fs::path LogPath() {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    return fs::path(temp) / L"LumenPDF-setup.log";
}

void Log(std::wstring_view line) {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t stamp[32]{};
    swprintf_s(stamp, L"%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::ofstream out(LogPath(), std::ios::binary | std::ios::app);
    out << ToUtf8(stamp) << ToUtf8(line) << "\n";
}

std::wstring FormatBytes(uint64_t bytes) {
    wchar_t buffer[32]{};
    if (bytes >= (1ull << 30)) swprintf_s(buffer, L"%.1f GB", bytes / 1073741824.0);
    else swprintf_s(buffer, L"%.0f MB", std::max(1.0, bytes / 1048576.0));
    return buffer;
}

// ---------------------------------------------------------------- 位置

fs::path DefaultInstallDir() {
    // 沙盒（自测 / 截图）装到临时目录，绝不碰真实安装位置。
    if (g_sandbox) {
        wchar_t temp[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH + 1, temp);
        return fs::path(temp) / L"LumenPDF-setup-sandbox" / L"LumenPDF";
    }
    return KnownFolder(FOLDERID_LocalAppData) / L"Programs" / L"LumenPDF";
}

Existing FindExisting() {
    Existing e;
    std::wstring dir = RegString(HKEY_CURRENT_USER, UninstallKey(), L"InstallLocation");
    if (dir.empty()) dir = RegString(HKEY_CURRENT_USER, UninstallKey(), L"Inno Setup: App Path");
    std::error_code ec;
    if (dir.empty() || !fs::exists(fs::path(dir) / L"LumenPDF.exe", ec)) {
        // 没有登记但默认位置里有（比如登记被清理过）：照样当升级处理。
        if (g_sandbox) return e;
        const fs::path fallback = DefaultInstallDir();
        if (!fs::exists(fallback / L"LumenPDF.exe", ec)) return e;
        dir = fallback.wstring();
    }
    e.found = true;
    e.dir = fs::path(dir).lexically_normal();
    while (!e.dir.empty() && e.dir.wstring().back() == L'\\' && e.dir != e.dir.root_path()) e.dir = e.dir.wstring().substr(0, e.dir.wstring().size() - 1);
    e.version = RegString(HKEY_CURRENT_USER, UninstallKey(), L"DisplayVersion");
    e.legacy = fs::exists(e.dir / L"unins000.exe", ec);
    {
        CoInit com;
        e.desktop = OurShortcut(DesktopShortcut(), e.dir);
    }
    e.assoc = RegKeyExists(HKEY_CURRENT_USER, L"Software\\Classes\\LumenPDF.Document");
    e.merge = RegKeyExists(HKEY_CURRENT_USER, L"Software\\Classes\\SystemFileAssociations\\.pdf\\shell\\LumenPDF.Merge");
    return e;
}

fs::path NormalizePickedDir(const fs::path& picked) {
    fs::path p = picked.lexically_normal();
    if (_wcsicmp(p.filename().c_str(), L"LumenPDF") == 0) return p;
    return p / L"LumenPDF";
}

std::wstring CheckInstallDir(const fs::path& raw, uint64_t need_bytes) {
    const fs::path dir = fs::path(raw).make_preferred().lexically_normal();
    const std::wstring s = dir.wstring();
    const wchar_t drive = s.empty() ? 0 : static_cast<wchar_t>(s[0] | 0x20);
    if (s.size() < 4 || drive < L'a' || drive > L'z' || s[1] != L':' || s[2] != L'\\') return L"请选择本机磁盘上的文件夹。";
    if (s.find_first_of(L"<>\"|?*", 3) != std::wstring::npos || s.find(L':', 2) != std::wstring::npos) return L"路径里有 Windows 不允许的字符。";
    if (s.size() > 180) return L"路径太长，请选一个短一点的位置。";
    const UINT type = GetDriveTypeW(s.substr(0, 3).c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) return L"请选择本机磁盘（不支持网络位置或光驱）。";
    // 只读探测：从最近的已存在上级目录试建临时文件（关闭即删），不在用户取消时留下空目录。
    std::error_code ec;
    fs::path probe = dir;
    while (!fs::exists(probe, ec) && probe.has_parent_path() && probe != probe.parent_path()) probe = probe.parent_path();
    if (fs::exists(probe, ec) && !fs::is_directory(probe, ec)) return L"这个位置是一个文件，不是文件夹。";
    const fs::path test = probe / (L".lpdf-setup-" + std::to_wstring(GetCurrentProcessId()));
    HANDLE h = CreateFileW(test.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED) return L"这个位置需要管理员权限。请换一个你自己的文件夹（例如用户目录下）。";
        return L"无法写入这个位置（错误 " + std::to_wstring(error) + L"）。";
    }
    CloseHandle(h);
    if (NearestFree(dir) < need_bytes + (16ull << 20)) return L"磁盘空间不足：需要约 " + FormatBytes(need_bytes) + L"。";
    return {};
}

// ---------------------------------------------------------------- 运行中的实例

bool CloseRunning(const fs::path& dir, unsigned wait_ms) {
    std::vector<DWORD> pids = RunningIn(dir);
    if (pids.empty()) return true;
    Log(L"正在关闭运行中的 LumenPDF：" + std::to_wstring(pids.size()) + L" 个进程");
    CloseContext ctx{&pids};
    EnumWindows(CloseWindowProc, reinterpret_cast<LPARAM>(&ctx));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        Sleep(200);
        if (RunningIn(dir).empty()) return true;
    }
    return RunningIn(dir).empty();
}

// ---------------------------------------------------------------- 安装

Outcome Install(Payload& payload, const Options& options, const Progress& progress) {
    CoInit com;
    const fs::path dir = fs::path(options.dir).make_preferred().lexically_normal();
    const Manifest& m = payload.Info();
    auto fail = [](std::wstring message) {
        Log(L"失败：" + message);
        return Outcome{Status::Failed, std::move(message)};
    };
    Log(L"开始安装 LumenPDF " + FromUtf8(m.version) + L" 到 " + dir.wstring());
    progress(0.02f, L"正在检查安装位置…");
    if (auto why = CheckInstallDir(dir, m.total); !why.empty()) return fail(why);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return fail(L"无法创建安装目录：" + dir.wstring());

    progress(0.05f, L"正在关闭 LumenPDF…");
    if (!CloseRunning(dir, 15000)) {
        Log(L"LumenPDF 仍在运行");
        return {Status::Busy, L"LumenPDF 还开着（可能有文档等你保存）。请保存并关闭它，再点“重试”。"};
    }

    progress(0.08f, L"正在校验安装数据…");
    std::wstring error;
    if (!payload.Load(error)) return fail(error);

    // 1) 逐个写到 “<文件>.lpdf-new”（不动现有文件）
    const uint64_t total = std::max<uint64_t>(1, m.total);
    uint64_t done = 0;
    std::vector<fs::path> staged;
    auto discard = [&] {
        for (const auto& p : staged) fs::remove(p, ec);
    };
    for (const auto& f : m.files) {
        const fs::path target = dir / f.path;
        const fs::path temp = target.wstring() + L".lpdf-new";
        fs::create_directories(target.parent_path(), ec);
        progress(0.12f + 0.68f * static_cast<float>(done) / static_cast<float>(total), L"正在写入 " + f.path);
        if (!WriteAll(temp, payload.Data(f), f.size)) {
            const DWORD code = GetLastError();
            discard();
            return fail(L"写入失败：" + f.path + L"（错误 " + std::to_wstring(code) + L"）");
        }
        staged.push_back(temp);
        done += f.size;
    }
    {
        const fs::path temp = (dir / kUninstaller).wstring() + L".lpdf-new";
        if (!payload.WriteStub(temp, error)) { discard(); return fail(error); }
        staged.push_back(temp);
    }
    payload.Release();

    // 2) 替换：旧文件先改名为 “.lpdf-old”，新文件就位；任何一步失败就全部换回去
    progress(0.82f, L"正在替换程序文件…");
    std::vector<std::pair<fs::path, fs::path>> replaced;   // 目标, 备份（备份为空 = 原来没有）
    auto rollback = [&] {
        for (auto it = replaced.rbegin(); it != replaced.rend(); ++it) {
            DeleteFileW(it->first.c_str());
            if (!it->second.empty()) MoveFileExW(it->second.c_str(), it->first.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
        discard();
    };
    for (const auto& temp : staged) {
        const std::wstring t = temp.wstring();
        const fs::path target = t.substr(0, t.size() - 9);   // 去掉 ".lpdf-new"
        fs::path backup;
        if (fs::exists(target, ec)) {
            backup = target.wstring() + L".lpdf-old";
            DeleteFileW(backup.c_str());
            if (!MoveFileExW(target.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                const DWORD code = GetLastError();
                rollback();
                if (code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED)
                    return {Status::Busy, L"文件正被占用：" + target.filename().wstring() + L"。请关闭 LumenPDF 后点“重试”。"};
                return fail(L"无法替换 " + target.filename().wstring() + L"（错误 " + std::to_wstring(code) + L"）");
            }
        }
        if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            const DWORD code = GetLastError();
            if (!backup.empty()) MoveFileExW(backup.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
            rollback();
            return fail(L"无法放置 " + target.filename().wstring() + L"（错误 " + std::to_wstring(code) + L"）");
        }
        replaced.emplace_back(target, backup);
    }
    for (const auto& [target, backup] : replaced)
        if (!backup.empty()) DeleteFileW(backup.c_str());

    // 3) 上一版有、这一版没有的文件；Inno 版留下的卸载程序
    std::set<std::wstring> now;
    for (const auto& f : m.files) now.insert(Lower(f.path));
    for (const auto& old : ReadFileList(dir))
        if (!now.count(Lower(old))) DeleteFileW((dir / old).c_str());
    for (const wchar_t* legacy : {L"unins000.exe", L"unins000.dat", L"unins000.msg"}) DeleteFileW((dir / legacy).c_str());
    WriteFileList(dir, m);

    // 4) 快捷方式
    progress(0.88f, L"正在创建快捷方式…");
    const fs::path exe = dir / L"LumenPDF.exe";
    if (!CreateShortcut(StartMenuShortcut(), exe)) Log(L"警告：开始菜单快捷方式创建失败");
    if (options.desktop && !CreateShortcut(DesktopShortcut(), exe)) Log(L"警告：桌面快捷方式创建失败");

    // 5) 卸载登记（“设置 → 应用”里显示的那一项）
    progress(0.92f, L"正在登记到系统…");
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, UninstallKey(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) == ERROR_SUCCESS) {
        const std::wstring uninstaller = L"\"" + (dir / kUninstaller).wstring() + L"\"";
        uint64_t bytes = 0;
        for (const auto& f : m.files) bytes += f.size;
        SetString(key, L"DisplayName", L"LumenPDF");
        SetString(key, L"DisplayVersion", FromUtf8(m.version));
        SetString(key, L"Publisher", L"LumenPDF");
        SetString(key, L"DisplayIcon", exe.wstring());
        SetString(key, L"InstallLocation", dir.wstring());
        SetString(key, L"UninstallString", uninstaller + L" /UNINSTALL");
        SetString(key, L"QuietUninstallString", uninstaller + L" /UNINSTALL /SILENT");
        SetString(key, L"URLInfoAbout", L"https://github.com/jimmgreen/LumenPDF");
        SetString(key, L"HelpLink", L"https://github.com/jimmgreen/LumenPDF/issues");
        SetString(key, L"URLUpdateInfo", L"https://github.com/jimmgreen/LumenPDF/releases");
        SetString(key, L"InstallDate", Today());
        SetDword(key, L"EstimatedSize", static_cast<DWORD>(bytes / 1024));
        SetDword(key, L"NoModify", 1);
        SetDword(key, L"NoRepair", 1);
        // Inno 版写的键值不再有意义（卸载程序已换）。
        for (const wchar_t* stale : {L"Inno Setup: App Path", L"Inno Setup: Setup Version", L"Inno Setup: Icon Group", L"Inno Setup: User",
                                     L"Inno Setup: Selected Tasks", L"Inno Setup: Deselected Tasks", L"Inno Setup: Language"})
            RegDeleteValueW(key, stale);
        RegCloseKey(key);
    } else {
        Log(L"警告：卸载登记写入失败");
    }

    // 6) 文件关联 / 右键合并：由程序自己写（与“更多 → 系统”同一份注册代码）
    progress(0.96f, L"正在登记 PDF 打开方式…");
    DWORD code = 0;
    if (g_sandbox) {
        Log(L"沙盒：跳过文件关联与右键菜单");
    } else if (options.assoc) {
        const bool ok = RunHidden(exe, options.merge ? L"--register-shell" : L"--register-shell --no-merge-menu", 30000, &code);
        if (!ok || code) Log(L"警告：--register-shell 返回 " + std::to_wstring(code));
    } else if (options.merge) {
        const bool ok = RunHidden(exe, L"--register-merge-menu", 30000, &code);
        if (!ok || code) Log(L"警告：--register-merge-menu 返回 " + std::to_wstring(code));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    progress(1.0f, L"安装完成");
    Log(L"安装完成");
    return {};
}

// ---------------------------------------------------------------- 卸载

Outcome Uninstall(const fs::path& raw, bool remove_user_data, const Progress& progress) {
    const fs::path dir = fs::path(raw).make_preferred().lexically_normal();
    CoInit com;
    std::error_code ec;
    Log(L"开始卸载：" + dir.wstring());
    if (!fs::exists(dir / L"LumenPDF.exe", ec) && !fs::exists(dir / kFileList, ec)) {
        // 目录已经没了：只清登记与快捷方式。
        Log(L"安装目录里没有 LumenPDF，只清理登记");
    }
    progress(0.05f, L"正在关闭 LumenPDF…");
    if (!CloseRunning(dir, 15000)) return {Status::Busy, L"LumenPDF 还开着（可能有文档等你保存）。请保存并关闭它，再点“重试”。"};

    progress(0.15f, L"正在移除 PDF 打开方式与右键菜单…");
    const fs::path exe = dir / L"LumenPDF.exe";
    DWORD code = 0;
    if (g_sandbox) {
        Log(L"沙盒：跳过外壳注销");
    } else if (!fs::exists(exe, ec) || !RunHidden(exe, L"--unregister-shell", 30000, &code)) {
        // 程序已经不在：按程序写入的键名直接清理。
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\LumenPDF.Document");
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\Classes\\.pdf\\OpenWithProgids", L"LumenPDF.Document");
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Applications\\LumenPDF.exe");
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\LumenPDF\\Capabilities");
        RegDeleteKeyValueW(HKEY_CURRENT_USER, L"Software\\RegisteredApplications", L"LumenPDF");
    }

    progress(0.3f, L"正在删除快捷方式…");
    for (const auto& lnk : {StartMenuShortcut(), DesktopShortcut()})
        if (OurShortcut(lnk, dir)) DeleteFileW(lnk.c_str());

    progress(0.4f, L"正在删除程序文件…");
    std::vector<std::wstring> list = ReadFileList(dir);
    for (size_t i = 0; i < list.size(); ++i) {
        DeleteFileW((dir / list[i]).c_str());
        if (i % 8 == 0) progress(0.4f + 0.45f * static_cast<float>(i) / static_cast<float>(list.size()), L"正在删除 " + list[i]);
    }
    // 运行过程中程序自己可能留下的东西（崩溃转储、旧的暂存文件）只在程序目录里清理。
    for (const wchar_t* name : {kUninstaller, kFileList, L"unins000.exe", L"unins000.dat"}) DeleteFileW((dir / name).c_str());
    std::vector<fs::path> leftovers;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const auto ext = Lower(it->path().extension().wstring());
        if (ext == L".lpdf-new" || ext == L".lpdf-old") leftovers.push_back(it->path());
    }
    for (const auto& p : leftovers) fs::remove(p, ec);
    RemoveEmptyDirs(dir);
    if (fs::exists(dir, ec)) Log(L"安装目录里还有不属于安装的文件，保留目录：" + dir.wstring());

    progress(0.9f, L"正在移除系统登记…");
    RegDeleteTreeW(HKEY_CURRENT_USER, UninstallKey());
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\LumenPDF");   // 只在为空时成功
    if (remove_user_data && g_sandbox) {
        Log(L"沙盒：不删除用户数据");
    } else if (remove_user_data) {
        const fs::path data = KnownFolder(FOLDERID_LocalAppData) / L"LumenPDF";
        if (!data.empty() && _wcsicmp(data.filename().c_str(), L"LumenPDF") == 0) fs::remove_all(data, ec);
        Log(L"已删除用户数据：" + data.wstring());
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    progress(1.0f, L"卸载完成");
    Log(L"卸载完成");
    return {};
}

// ---------------------------------------------------------------- 进程

bool LaunchApp(const fs::path& dir) {
    const fs::path exe = dir / L"LumenPDF.exe";
    std::wstring command = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, dir.c_str(), &si, &pi)) return false;
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool RelaunchFromTemp(const fs::path& self, const fs::path& dir, const std::wstring& extra_args) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const fs::path copy = fs::path(temp) / (L"LumenPDF-uninstall-" + std::to_wstring(GetTickCount64()) + L".exe");
    if (!CopyFileW(self.c_str(), copy.c_str(), FALSE)) return false;
    std::wstring command = L"\"" + copy.wstring() + L"\" /UNINSTALL /TEMPCOPY \"/DIR=" + dir.wstring() + L"\" " + extra_args;
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(copy.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, temp, &si, &pi)) {
        DeleteFileW(copy.c_str());
        return false;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void ScheduleSelfDelete(const fs::path& self) {
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    const fs::path cmd = fs::path(system) / L"cmd.exe";
    std::wstring command = L"\"" + cmd.wstring() + L"\" /d /c ping 127.0.0.1 -n 3 >nul & del /f /q \"" + self.wstring() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    if (CreateProcessW(cmd.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, temp, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

}  // namespace lpdf::setup

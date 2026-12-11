// setup_main.cpp —— LumenPDF 安装 / 卸载程序（自写，参考 Pulse 的 setup）。界面全部是 LiquidGlassUI 的液态玻璃：
//   安装   欢迎（品牌、版本、一键安装、安装位置可改）→ 进度 → 完成（打开 LumenPDF）
//   卸载   确认（可选同时删除个人数据）→ 进度 → 完成
//   出错   原因 + 重试 / 查看日志 / 关闭；LumenPDF 还开着时提示保存并关闭后重试（绝不强杀）
// 命令行与原 Inno 安装程序兼容（程序内在线升级就是这样调用的）：
//   /SILENT        只显示进度，不提问；完成后自动关闭      /VERYSILENT  完全不显示窗口
//   /LPDFRELAUNCH=1 静默安装完成后重新打开 LumenPDF        /DIR=路径     安装位置
//   /TASKS=desktopicon,assoc,mergemenu（可用 ! 取反）       /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS 接受并忽略
//   /UNINSTALL     卸载（安装目录里的 uninstall.exe 就是去掉载荷的同一个程序）
// 截图 / 自测：LPDF_SETUP_THEME=light|dark，LPDF_SETUP_PAGE=progress|done|error|confirm|udone，LPDF_SETUP_SANDBOX=1。
#include "glass_ui.h"
#include "setup_engine.h"
#include "setup_payload.h"

#include <lg/WindowFrame.h>
#include <lg/Window.h>
#include <lg/FileDialog.h>
#include <lg/Kit.h>
#include <lg/Main.h>

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <memory>
#include <optional>
#include <thread>

namespace lpdf::setup {
namespace {
using namespace lg;
namespace ui = lpdf::ui;

// 应用图标（RCDATA 2 的 ICO，含 256 px 帧）：按边长等比画，居中；不响应鼠标。
class LogoView final : public lg::ControlOf<LogoView> {
public:
    explicit LogoView(float side) : side_(side) {}

protected:
    lg::Size Measure(lg::Size, const lg::Theme&) override { return {side_, side_}; }
    void Draw(lg::Painter& p, const lg::Theme&) override {
        static const lg::IconImage image = lg::IconImage::FromIcoResource(2);
        const float s = std::min(absolute_.w, absolute_.h);
        image.Draw(p, {absolute_.x + (absolute_.w - s) * 0.5f, absolute_.y + (absolute_.h - s) * 0.5f, s, s});
    }
    bool HitTransparent() const noexcept override { return true; }

private:
    float side_;
};

// ---------------------------------------------------------------- 命令行

struct Args {
    bool silent = false;
    bool very_silent = false;
    bool uninstall = false;
    bool temp_copy = false;
    bool relaunch = false;
    std::optional<fs::path> dir;
    std::optional<std::wstring> tasks;
};

bool StartsWithI(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && _wcsnicmp(s.data(), prefix.data(), prefix.size()) == 0;
}

Args ParseArgs(std::span<const std::wstring_view> argv) {
    Args a;
    for (size_t i = 1; i < argv.size(); ++i) {
        std::wstring_view s = argv[i];
        auto value = [&](std::wstring_view prefix) {
            std::wstring v(s.substr(prefix.size()));
            if (v.size() >= 2 && v.front() == L'"' && v.back() == L'"') v = v.substr(1, v.size() - 2);
            return v;
        };
        if (_wcsicmp(s.data(), L"/SILENT") == 0) a.silent = true;
        else if (_wcsicmp(s.data(), L"/VERYSILENT") == 0) a.silent = a.very_silent = true;
        else if (_wcsicmp(s.data(), L"/UNINSTALL") == 0) a.uninstall = true;
        else if (_wcsicmp(s.data(), L"/TEMPCOPY") == 0) a.temp_copy = true;
        else if (StartsWithI(s, L"/LPDFRELAUNCH=")) a.relaunch = value(L"/LPDFRELAUNCH=") == L"1";
        else if (StartsWithI(s, L"/DIR=")) a.dir = fs::path(value(L"/DIR=")).make_preferred().lexically_normal();
        else if (StartsWithI(s, L"/TASKS=")) a.tasks = value(L"/TASKS=");
        // /SUPPRESSMSGBOXES /NORESTART /CLOSEAPPLICATIONS /LOG …：兼容旧调用，忽略
    }
    return a;
}

// /TASKS=desktopicon,assoc,!mergemenu —— 与 Inno 同名的任务。
void ApplyTasks(const std::wstring& tasks, Options& o) {
    o.desktop = o.assoc = o.merge = false;
    size_t start = 0;
    while (start <= tasks.size()) {
        size_t end = tasks.find(L',', start);
        if (end == std::wstring::npos) end = tasks.size();
        std::wstring t = tasks.substr(start, end - start);
        start = end + 1;
        bool on = true;
        if (!t.empty() && t[0] == L'!') { on = false; t.erase(0, 1); }
        if (_wcsicmp(t.c_str(), L"desktopicon") == 0) o.desktop = on;
        else if (_wcsicmp(t.c_str(), L"assoc") == 0) o.assoc = on;
        else if (_wcsicmp(t.c_str(), L"mergemenu") == 0) o.merge = on;
    }
}

std::wstring Env(const wchar_t* name) {
    wchar_t buffer[64]{};
    return GetEnvironmentVariableW(name, buffer, 64) ? buffer : L"";
}

bool SystemDark() {
    const std::wstring forced = Env(L"LPDF_SETUP_THEME");
    if (!forced.empty()) return _wcsicmp(forced.c_str(), L"dark") == 0;
    DWORD value = 1, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return false;
    return value == 0;
}

fs::path SelfPath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n < buffer.size()) { buffer.resize(n); break; }
        buffer.resize(buffer.size() * 2);
    }
    return buffer;
}

std::span<const std::byte> Resource(int id) {
    HMODULE module = GetModuleHandleW(nullptr);
    if (HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA))
        if (HGLOBAL mem = LoadResource(module, res))
            if (const void* bytes = LockResource(mem)) return {static_cast<const std::byte*>(bytes), static_cast<size_t>(SizeofResource(module, res))};
    return {};
}

// ---------------------------------------------------------------- 玻璃件

// 结果徽记：一颗实色玻璃珠（成功绿 / 出错红），上沿一抹高光，中间白色图标；出现时从 0.6 弹到 1。
class ResultMark final : public ControlOf<ResultMark> {
public:
    ResultMark& Success(bool ok) {
        ok_ = ok;
        Invalidate();
        return *this;
    }
    void Pop() {
        scale_.Snap(0.6f);
        Animate();
    }

protected:
    Size Measure(Size, const Theme&) override { return {kSide + 24.0f, kSide + 24.0f}; }
    void Draw(Painter& p, const Theme&) override {
        const float s = kSide * scale_.x;
        const Rect r{absolute_.x + (absolute_.w - s) / 2, absolute_.y + (absolute_.h - s) / 2, s, s};
        const float rad = s / 2;
        const Color top = ok_ ? ui::Rgb(0x4fd18b) : ui::Rgb(0xff6b6b);
        const Color bottom = ok_ ? ui::Rgb(0x1f9d61) : ui::Rgb(0xd93a3f);
        p.DrawGlow(r, rad, ok_ ? Color(0.05f, 0.45f, 0.25f, 0.35f) : Color(0.6f, 0.08f, 0.1f, 0.35f), 1.2f);
        p.FillRoundedRectLinear(r, rad, top, bottom);
        p.FillRoundedRectLinear({r.x + s * 0.12f, r.y + s * 0.06f, s * 0.76f, s * 0.46f}, rad, Color(1, 1, 1, 0.42f), Color(1, 1, 1, 0.0f));
        p.StrokeRoundedRect(r.Inset(0.5f, 0.5f), rad, Color(1, 1, 1, 0.55f), 1.0f);
        const float icon = s * 0.46f;
        lg::DrawIcon(p, ok_ ? lg::Icon::KitCheck : lg::Icon::Alert02, {r.x + (s - icon) / 2, r.y + (s - icon) / 2, icon, icon}, Color(1, 1, 1, 1),
                     ok_ ? 2.6f : 1.9f);
    }
    bool OnAnimate(float dt) override {
        const bool moving = scale_.Step(1.0f, kPop, dt);   // 刚度 300、阻尼 15 的弹簧：ω = √300，ζ = 15 / (2√300)
        Invalidate();
        return moving;
    }
    bool HitTransparent() const noexcept override { return true; }

private:
    static constexpr float kSide = 68.0f;
    bool ok_ = true;
    static constexpr lg::kit::SpringParam kPop{17.3205f, 0.4330f};
    lg::kit::Spring scale_{1.0f, 0.0f};
};

// 小玻璃胶囊（版本号）。
ui::GlassRow& Chip(Panel& parent, std::wstring_view text) {
    auto& chip = parent.Add<ui::GlassRow>();
    chip.Radius(11.0f);
    chip.Padding(10.0f, 3.0f);
    chip.AlignCross(CrossAlign::Center);
    chip.Add<ui::TextLabel>(text, TextRole::Caption).Secondary(true);
    return chip;
}

void Gap(Panel& parent, float h) { parent.Add<Column>().MinSize({1.0f, h}); }

ui::TextLabel& Heading(Panel& parent, std::wstring_view text, float size = lg::type::kTitle) {
    auto& label = parent.Add<ui::TextLabel>();
    label.Text(text);
    label.FontSize(size);
    label.Weight(lg::type::kSemibold);
    label.Alignment(Align::Center);
    return label;
}

ui::TextLabel& Body(Panel& parent, std::wstring_view text, TextRole role = TextRole::Body) {
    auto& label = parent.Add<ui::TextLabel>(text, role);
    label.Secondary(true);
    label.Alignment(Align::Center);
    return label;
}

ui::PdfButton& Action(Panel& parent, std::wstring_view text, ButtonKind kind, float min_w = 132.0f) {
    auto& b = parent.Add<ui::PdfButton>(text, kind);
    b.SizeClass(lg::GlassSize::Large);
    b.MinSize({min_w, 0.0f});
    return b;
}

// ---------------------------------------------------------------- 窗口

enum class Mode { Install, Uninstall };
enum class PageId { Welcome, Progress, Done, Error, Confirm };

class Wizard {
public:
    Wizard(Mode mode, Payload& payload, Options options, Existing existing, const Args& args)
        : mode_(mode), payload_(payload), options_(std::move(options)), existing_(std::move(existing)), args_(args),
          window_(WindowSpec{.title = mode == Mode::Install ? L"LumenPDF 安装" : L"卸载 LumenPDF", .size = {660, 452}, .backdrop = Backdrop::None}),
          alive_(std::make_shared<std::atomic<bool>>(true)) {
        dark_ = SystemDark();
        window_.GlowIntensity(0.18f);
        window_.MinSize({660, 452});
        window_.Icon(1);
        Build();
        window_.OnClosing([this] { return !busy_; });
        window_.OnShown([this] {
            if (HWND hwnd = static_cast<HWND>(window_.NativeHandle()))
                SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_MAXIMIZEBOX));
            const std::wstring page = Env(L"LPDF_SETUP_PAGE");
            if (!page.empty()) { Preview(page); return; }
            if (args_.silent) {
                if (mode_ == Mode::Install) StartInstall();
                else StartUninstall();
            }
        });
    }
    ~Wizard() {
        alive_->store(false);
        if (worker_.joinable()) worker_.join();
    }
    void Show() { window_.Show(); }
    int ExitCode() const noexcept { return exit_code_; }

private:
    void Build() {
        auto& shell = window_.Root();
        shell.Padding(0, 0);
        shell.Spacing(0);
        shell.Background(ui::BaseColor(dark_));
        auto& host = shell.Add<lg::GlassHost>();
        host.Grow();
        host.Scheme(dark_ ? lg::Scheme::Dark : lg::Scheme::Light);
        host.BackdropShader(ui::Backdrop(dark_));
        host.BackdropPointer(true);
        host.Material(lg::MaterialKind::Regular);
        host.Padding(0, 0);
        host.Spacing(0);
        auto& chrome = host.Add<Column>();
        chrome.Grow();
        chrome.Spacing(0);
        auto& frame = chrome.Add<lg::WindowFrame>(window_);
        frame.Title(mode_ == Mode::Install ? L"LumenPDF 安装" : L"卸载 LumenPDF").Icon(lg::Icon::Pdf02).ShowMaximize(false);
        if (auto img = lg::IconImage::FromIcoResource(2); !img.Empty()) frame.Icon(std::move(img));   // 彩色应用图标
        frame.OnClose([this] { return !busy_; });
        chrome.Add<lg::Tooltip>().Track(window_);
        auto& pages = chrome.Add<ZStack>();
        pages.Grow();
        pages.AlignH(CrossAlign::Stretch);
        pages.AlignV(CrossAlign::Stretch);
        auto page = [&](PageId id) -> Column& {
            auto& c = pages.Add<Column>();
            c.AlignCross(CrossAlign::Center);
            c.Padding(40.0f, 0.0f);
            c.Spacing(0);
            c.Visible(false);
            pages_[static_cast<int>(id)] = &c;
            return c;
        };
        BuildWelcome(page(PageId::Welcome));
        BuildProgress(page(PageId::Progress));
        BuildDone(page(PageId::Done));
        BuildError(page(PageId::Error));
        BuildConfirm(page(PageId::Confirm));
        Go(mode_ == Mode::Install ? (args_.silent ? PageId::Progress : PageId::Welcome) : (args_.silent ? PageId::Progress : PageId::Confirm));
    }

    LogoView& Logo(Panel& parent, float side) { return parent.Add<LogoView>(side); }

    std::wstring Version() const { return FromUtf8(payload_.Info().version); }

    void BuildWelcome(Column& p) {
        const bool upgrade = existing_.found;
        p.Add<Column>().Grow();
        Logo(p, 88.0f);
        Gap(p, 12.0f);
        auto& name = p.Add<Row>();
        name.Spacing(10.0f);
        name.AlignCross(CrossAlign::Center);
        Heading(name, L"LumenPDF", lg::type::kDisplay);
        Chip(name, Version());
        Gap(p, 4.0f);
        Body(p, L"本地 PDF 阅读、批注与页面整理");
        Gap(p, 26.0f);
        std::wstring label = L"安装";
        if (upgrade) label = existing_.version == Version() ? L"重新安装" : L"更新到 " + Version();
        install_ = &Action(p, label, ButtonKind::Primary, 220.0f);
        install_->OnClick([this] { StartInstall(); });
        Gap(p, 14.0f);
        auto& where = p.Add<Row>();
        where.Spacing(6.0f);
        where.AlignCross(CrossAlign::Center);
        where.Add<ui::TextLabel>(upgrade ? L"当前位置" : L"安装到", TextRole::Caption).Tone(lg::LabelTone::Tertiary);
        path_ = &where.Add<ui::TextLabel>(L"", TextRole::Caption);
        path_->Secondary(true);
        path_->MaxSize({330.0f, 40.0f});
        size_ = &where.Add<ui::TextLabel>(L"", TextRole::Caption);
        size_->Tone(lg::LabelTone::Tertiary);
        if (!upgrade) {
            auto& change = where.Add<ui::PdfButton>(L"更改…");
            change.ToolTip(L"选择其他安装位置（需要当前用户可写）");
            change.OnClick([this] { ChangeDir(); });
        }
        Gap(p, 6.0f);
        warn_ = &Body(p, L"", TextRole::Caption);
        warn_->Tone(lg::LabelTone::Warning);
        warn_->Wrap(true);
        warn_->MaxSize({480.0f, 60.0f});
        p.Add<Column>().Grow();
        Body(p,
             upgrade ? L"更新会保留你的设置、最近记录，以及现有的快捷方式与 PDF 关联。"
                     : L"将添加开始菜单与桌面快捷方式，登记为 PDF 打开方式，并在右键菜单加入“使用 LumenPDF 合并”。",
             TextRole::Caption)
            .Tone(lg::LabelTone::Tertiary);
        Gap(p, 18.0f);
        RefreshDir();
    }

    void BuildProgress(Column& p) {
        p.Add<Column>().Grow();
        Logo(p, 64.0f);
        Gap(p, 16.0f);
        progress_title_ = &Heading(p, mode_ == Mode::Install ? L"正在安装 LumenPDF" : L"正在卸载 LumenPDF");
        Gap(p, 24.0f);
        bar_ = &p.Add<ui::Bar>();
        bar_->Width(420.0f);
        bar_->ShowValue(true);
        bar_->AccentColor(ui::Rgb(ui::AccentRgb));
        Gap(p, 10.0f);
        status_ = &Body(p, L"准备中…", TextRole::Caption);
        status_->MaxSize({440.0f, 40.0f});
        p.Add<Column>().Grow();
        Gap(p, 40.0f);
    }

    void BuildDone(Column& p) {
        p.Add<Column>().Grow();
        done_mark_ = &p.Add<ResultMark>();
        Gap(p, 10.0f);
        done_title_ = &Heading(p, L"");
        Gap(p, 6.0f);
        done_body_ = &Body(p, L"");
        done_body_->Wrap(true);
        done_body_->MaxSize({480.0f, 60.0f});
        Gap(p, 28.0f);
        auto& row = p.Add<Row>();
        row.Spacing(12.0f);
        row.AlignCross(CrossAlign::Center);
        launch_ = &Action(row, L"打开 LumenPDF", ButtonKind::Primary, 168.0f);
        launch_->OnClick([this] {
            LaunchApp(options_.dir);
            window_.Close();
        });
        finish_ = &Action(row, L"完成", ButtonKind::Standard, 112.0f);
        finish_->OnClick([this] { window_.Close(); });
        p.Add<Column>().Grow();
        Gap(p, 40.0f);
    }

    void BuildError(Column& p) {
        p.Add<Column>().Grow();
        error_mark_ = &p.Add<ResultMark>();
        error_mark_->Success(false);
        Gap(p, 10.0f);
        error_title_ = &Heading(p, L"");
        Gap(p, 6.0f);
        error_body_ = &Body(p, L"");
        error_body_->Wrap(true);
        error_body_->MaxSize({500.0f, 80.0f});
        Gap(p, 28.0f);
        auto& row = p.Add<Row>();
        row.Spacing(12.0f);
        row.AlignCross(CrossAlign::Center);
        Action(row, L"重试", ButtonKind::Primary, 120.0f).OnClick([this] {
            if (mode_ == Mode::Install) StartInstall();
            else StartUninstall();
        });
        Action(row, L"查看日志", ButtonKind::Standard, 112.0f).OnClick([] {
            ShellExecuteW(nullptr, L"open", LogPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        });
        Action(row, L"关闭", ButtonKind::Standard, 96.0f).OnClick([this] { window_.Close(); });
        p.Add<Column>().Grow();
        Gap(p, 40.0f);
    }

    void BuildConfirm(Column& p) {
        p.Add<Column>().Grow();
        Logo(p, 76.0f);
        Gap(p, 12.0f);
        auto& name = p.Add<Row>();
        name.Spacing(10.0f);
        name.AlignCross(CrossAlign::Center);
        Heading(name, L"卸载 LumenPDF");
        if (!existing_.version.empty()) Chip(name, existing_.version);
        Gap(p, 6.0f);
        auto& body = Body(p, L"将删除程序文件、快捷方式，以及 PDF 打开方式与右键菜单的登记。\n位置：" + options_.dir.wstring());
        body.Wrap(true);
        body.MaxSize({500.0f, 80.0f});
        Gap(p, 18.0f);
        purge_ = &p.Add<ui::Check>(L"同时删除我的设置、最近记录和阅读位置", false);
        Gap(p, 26.0f);
        auto& row = p.Add<Row>();
        row.Spacing(12.0f);
        row.AlignCross(CrossAlign::Center);
        Action(row, L"卸载", ButtonKind::Danger, 132.0f).OnClick([this] { StartUninstall(); });
        Action(row, L"取消", ButtonKind::Standard, 112.0f).OnClick([this] {
            exit_code_ = 1;
            window_.Close();
        });
        p.Add<Column>().Grow();
        Gap(p, 40.0f);
    }

    void Go(PageId id) {
        for (int i = 0; i < 5; ++i)
            if (pages_[i]) pages_[i]->Visible(i == static_cast<int>(id));
        if (id == PageId::Done) done_mark_->Pop();
        if (id == PageId::Error) error_mark_->Pop();
        window_.Invalidate();
    }

    void RefreshDir() {
        path_->Text(options_.dir.wstring());
        path_->ToolTip(options_.dir.wstring());
        size_->Text(L"· 约 " + FormatBytes(payload_.Info().total));
        const std::wstring why = CheckInstallDir(options_.dir, payload_.Info().total);
        warn_->Text(why);
        warn_->Visible(!why.empty());
        install_->Enabled(why.empty());
    }

    void ChangeDir() {
        if (auto picked = lg::file_dialog::PickFolder(window_.NativeHandle(), options_.dir.wstring(), L"选择安装位置")) {
            options_.dir = NormalizePickedDir(fs::path(*picked));
            RefreshDir();
        }
    }

    // 工作线程 → 界面线程（窗口已关就丢掉）。
    void Post(std::function<void()> fn) {
        window_.Dispatcher().Post([alive = alive_, fn = std::move(fn)] {
            if (alive->load()) fn();
        });
    }

    void Report(float fraction, const std::wstring& text) {
        Post([this, fraction, text] {
            bar_->Value(fraction);
            status_->Text(text);
        });
    }

    void StartInstall() {
        if (busy_) return;
        if (worker_.joinable()) worker_.join();
        busy_ = true;
        progress_title_->Text(existing_.found ? L"正在更新 LumenPDF" : L"正在安装 LumenPDF");
        bar_->Value(0.0f);
        status_->Text(L"准备中…");
        Go(PageId::Progress);
        worker_ = std::thread([this] {
            const Outcome outcome = Install(payload_, options_, [this](float f, const std::wstring& t) { Report(f, t); });
            Post([this, outcome] { Finished(outcome); });
        });
    }

    void StartUninstall() {
        if (busy_) return;
        if (worker_.joinable()) worker_.join();
        busy_ = true;
        const bool purge = purge_ && purge_->Checked();
        purged_ = purge;
        bar_->Value(0.0f);
        status_->Text(L"准备中…");
        Go(PageId::Progress);
        worker_ = std::thread([this, purge] {
            const Outcome outcome = Uninstall(options_.dir, purge, [this](float f, const std::wstring& t) { Report(f, t); });
            Post([this, outcome] { Finished(outcome); });
        });
    }

    void Finished(const Outcome& outcome) {
        busy_ = false;
        if (outcome.status == Status::Ok) {
            exit_code_ = 0;
            if (mode_ == Mode::Install) {
                done_title_->Text(existing_.found ? L"LumenPDF 已更新到 " + Version() : L"LumenPDF 已安装好");
                done_body_->Text(options_.desktop ? L"可以从开始菜单或桌面打开它。双击 PDF 时也能选用 LumenPDF。" : L"可以从开始菜单打开它。");
                launch_->Visible(true);
            } else {
                done_title_->Text(L"LumenPDF 已卸载");
                done_body_->Text(purged_ ? L"程序与个人数据都已删除。感谢使用。" : L"你的设置与最近记录仍保留在本机，重新安装后可继续使用。");
                launch_->Visible(false);
                finish_->Text(L"关闭");
            }
            if (args_.silent) {
                if (mode_ == Mode::Install && args_.relaunch) LaunchApp(options_.dir);
                window_.Close();
                return;
            }
            Go(PageId::Done);
            return;
        }
        exit_code_ = 2;
        const bool busy = outcome.status == Status::Busy;
        error_title_->Text(busy ? L"需要先关闭 LumenPDF" : (mode_ == Mode::Install ? L"安装没有完成" : L"卸载没有完成"));
        error_body_->Text(outcome.message + (busy ? L"" : L"\n已经写入的文件都已还原，原来的版本不受影响。"));
        if (mode_ == Mode::Uninstall && !busy) error_body_->Text(outcome.message);
        Go(PageId::Error);
    }

    // 截图用：直接摆出某一页（不做任何安装动作）。
    void Preview(const std::wstring& page) {
        if (page == L"progress") {
            Go(PageId::Progress);
            bar_->Value(0.62f);
            status_->Text(L"正在写入 LumenPDF.exe");
        } else if (page == L"done") {
            Finished({});
        } else if (page == L"error") {
            Finished({Status::Busy, L"LumenPDF 还开着（可能有文档等你保存）。请保存并关闭它，再点“重试”。"});
        } else if (page == L"udone") {
            mode_ = Mode::Uninstall;
            Finished({});
        } else if (page == L"confirm") {
            Go(PageId::Confirm);
        }
    }

    Mode mode_;
    Payload& payload_;
    Options options_;
    Existing existing_;
    Args args_;
    Window window_;
    std::shared_ptr<std::atomic<bool>> alive_;
    bool dark_ = false;
    bool busy_ = false;
    bool purged_ = false;
    int exit_code_ = 1;
    std::thread worker_;
    Column* pages_[5]{};
    ui::PdfButton* install_ = nullptr;
    ui::TextLabel* path_ = nullptr;
    ui::TextLabel* size_ = nullptr;
    ui::TextLabel* warn_ = nullptr;
    ui::TextLabel* progress_title_ = nullptr;
    ui::Bar* bar_ = nullptr;
    ui::TextLabel* status_ = nullptr;
    ResultMark* done_mark_ = nullptr;
    ui::TextLabel* done_title_ = nullptr;
    ui::TextLabel* done_body_ = nullptr;
    ui::PdfButton* launch_ = nullptr;
    ui::PdfButton* finish_ = nullptr;
    ResultMark* error_mark_ = nullptr;
    ui::TextLabel* error_title_ = nullptr;
    ui::TextLabel* error_body_ = nullptr;
    ui::Check* purge_ = nullptr;
};

void Alert(const Args& args, const std::wstring& message) {
    Log(L"错误：" + message);
    if (!args.very_silent) MessageBoxW(nullptr, message.c_str(), L"LumenPDF 安装", MB_ICONWARNING | MB_OK | MB_SETFOREGROUND);
}

int Run(std::span<const std::wstring_view> argv) {
    const Args args = ParseArgs(argv);
    SetSandbox(!Env(L"LPDF_SETUP_SANDBOX").empty());
    const fs::path self = SelfPath();
    Payload payload;
    std::wstring error;
    if (!payload.Open(self, error)) {
        Alert(args, error);
        return 2;
    }
    const bool uninstall = args.uninstall || !payload.Present();
    Options options;
    Existing existing = FindExisting();
    if (uninstall) {
        options.dir = args.dir ? *args.dir : self.parent_path();
        // 从安装目录里运行：先把自己复制到 %TEMP% 再从那里卸载（不然删不掉自己）。
        if (!args.temp_copy && _wcsicmp(fs::absolute(self.parent_path()).lexically_normal().c_str(), fs::absolute(options.dir).lexically_normal().c_str()) == 0) {
            if (RelaunchFromTemp(self, options.dir, args.very_silent ? L"/VERYSILENT" : (args.silent ? L"/SILENT" : L""))) return 0;
            Log(L"无法复制到临时目录，就地卸载（uninstall.exe 会留在目录里）");
        }
        if (existing.found && _wcsicmp(existing.dir.c_str(), options.dir.c_str()) != 0) existing = {};
        existing.found = true;
    } else {
        options.dir = args.dir ? *args.dir : (existing.found ? existing.dir : DefaultInstallDir());
        if (existing.found && args.dir && _wcsicmp(existing.dir.c_str(), args.dir->c_str()) != 0) existing = {};
        if (existing.found) {
            // 升级：沿用用户现有的选择（桌面快捷方式在不在、关联与右键菜单开没开）。
            options.desktop = existing.desktop;
            options.assoc = existing.assoc;
            options.merge = existing.merge;
        }
        if (args.tasks) ApplyTasks(*args.tasks, options);
    }

    HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\LumenPDF.Setup");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        Alert(args, L"LumenPDF 安装 / 卸载程序已经在运行。");
        CloseHandle(mutex);
        return 1;
    }
    int code = 0;
    if (args.very_silent) {
        const Outcome outcome = uninstall ? Uninstall(options.dir, false, [](float, const std::wstring&) {})
                                          : Install(payload, options, [](float, const std::wstring&) {});
        code = outcome.status == Status::Ok ? 0 : 2;
        if (!code && !uninstall && args.relaunch) LaunchApp(options.dir);
    } else {
        App app;
        Wizard wizard(uninstall ? Mode::Uninstall : Mode::Install, payload, options, existing, args);
        wizard.Show();
        app.Run();
        code = wizard.ExitCode();
    }
    if (mutex) CloseHandle(mutex);
    if (uninstall && args.temp_copy) ScheduleSelfDelete(self);
    return code;
}

}  // namespace
}  // namespace lpdf::setup

int lg_main(std::span<const std::wstring_view> args) { return lpdf::setup::Run(args); }

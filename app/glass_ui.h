#pragma once
// glass_ui.h —— LumenPDF 的液态玻璃界面套件（LiquidGlassUI）。
//   界面里的每个控件都是库里的液态玻璃控件，这里只做两件事：
//   1) 适配层：保留应用代码原来的调用方式（Glyph / Kind / ItemText / SelectedIndex …），底下换成
//      lg::Button / lg::Label / lg::Input / lg::Select / lg::Checkbox / lg::List / lg::Tree /
//      lg::Tabs / lg::DocTabs / lg::Progress / lg::Spinner——外观、弹簧、透镜、融合全部来自库；
//   2) PDF 专用的玻璃件：模式栏条目（RailButton）、色块（ColorSwatch / ColorDot）、悬浮玻璃面板。
//   主题：浅色 / 深色两套背景（缓慢流动的彩色网格渐变），玻璃按宿主 Scheme 取明暗；不再有黑白单色外壳。
//   图标：LumenPDF 不画图标，字形一律映射到库里的 lg::Icon（Hugeicons 描边 1.5，与 gallery 同一画法）。
#include <lg/lg.h>
#include "glyphs.h"
#include <lg/Control.h>
#include <lg/Shader.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <windows.h>   // SeamGrip：GetCursorPos / GetDpiForWindow

namespace lpdf {
// 按钮外观（PdfButton 映射成玻璃样式）：标准 = 透光玻璃药丸，主操作 = 强调色实色玻璃，安静 = 无底，危险 = 红色。
enum class ButtonKind { Standard, Primary, Subtle, Transparent, Danger };
}  // namespace lpdf

namespace lpdf::ui {

// ---- 配色：强调色蓝；四个模式各一色（阅读蓝、批注橙、页面绿、合并紫），与效果稿一致 ----
inline constexpr uint32_t AccentRgb = 0x4d7cff;
inline constexpr uint32_t ModeRgb[4] = {0x6c9bff, 0xfb923c, 0x34d399, 0xa78bfa};
inline lg::Color Rgb(uint32_t rgb, float a = 1.0f) { return lg::Color::Hex(rgb, a); }

// 窗口背景：树苗（lg::kShaderSaplings）——一张失焦的“风里的几棵小树苗”照片。
//   浅色：白天。左半奶油色的失焦花云，中部几道天蓝竖带，斜枝上互生的小叶与几朵奶油白小花，右侧深鼠尾草绿。
//   深色：同一处夜里。青墨的底、暗绿的叶、月光蓝的竖带、暗暖的小花。
// 宿主开了 BackdropPointer：指针移动才起风（枝摆叶颤）、一团柔光跟着指针；指针停下即静止，零开销。
inline lg::ShaderParams Backdrop(bool dark = true) { return lg::SaplingsBackdrop(dark); }
// 窗口底色（背景层出来之前 / 演示时）。
inline lg::Color BaseColor(bool dark) { return dark ? Rgb(0x111f20) : Rgb(0xdfe8d4); }


// 适配类的链式调用：基类（lg::GlassOf<X>）的通用设置器返回 X&，链到适配类自己的方法（Glyph / AddItems …）
// 时会断。这里把常用的几个重新声明成返回适配类本身（同签名隐藏基类版本，using 留住同名的读取器）。
#define LPDF_CHAIN(D, B)                                                                   \
    using B::AccessibleName;                                                               \
    using B::ToolTip;                                                                      \
    using B::Enabled;                                                                      \
    using B::Visible;                                                                      \
    D& AccessibleName(std::wstring_view v) { B::AccessibleName(v); return *this; }         \
    D& ToolTip(std::wstring_view v) { B::ToolTip(v); return *this; }                       \
    D& Grow(float w = 1.0f) { B::Grow(w); return *this; }                                  \
    D& Enabled(bool v) { B::Enabled(v); return *this; }                                    \
    D& Visible(bool v) { B::Visible(v); return *this; }                                    \
    D& MinSize(lg::Size s) { B::MinSize(s); return *this; }                             \
    D& MaxSize(lg::Size s) { B::MaxSize(s); return *this; }                             \
    D& Margin(float h, float v) { B::Margin(h, v); return *this; }                         \
    D& FillCross(bool v = true) { B::FillCross(v); return *this; }

// ---- 字形 → 库图标 ----
// LumenPDF 私有字形（ui.h 的 U+F101..U+F118、阅读布局 U+F8B1..U+F8B3）与 LUMEN 内置字形。
// 品牌彩色图标（exe 内 RCDATA 2 / 4 的 ICO 字节）：应用图标用于标题栏，PDF 文档图标用于标签、文件列表。
// 首次使用时在 UI 线程解码一次，之后共享。
inline const lg::IconImage& AppIconImage() {
    static const lg::IconImage image = lg::IconImage::FromIcoResource(2);
    return image;
}
inline const lg::IconImage& PdfIconImage() {
    static const lg::IconImage image = lg::IconImage::FromIcoResource(4);
    return image;
}

inline lg::Icon LgIcon(std::wstring_view glyph) noexcept {
    if (glyph.empty()) return lg::Icon::None;
    using lg::Icon;
    namespace k = lpdf::glyph;
    struct Pair {
        wchar_t glyph;
        Icon icon;
    };
    static const Pair table[] = {
        // 私有字形（ui.h 的工具 / 文件字形，application.cpp 的阅读布局字形）
        {L'\uF101', Icon::Cursor01}, {L'\uF102', Icon::Text}, {L'\uF103', Icon::Highlighter}, {L'\uF104', Icon::Square},
        {L'\uF105', Icon::ArrowUpRight01}, {L'\uF106', Icon::Pencil}, {L'\uF107', Icon::FitToScreen},
        {L'\uF108', Icon::Combine}, {L'\uF109', Icon::Pdf02}, {L'\uF10A', Icon::Doc02}, {L'\uF10B', Icon::Txt02},
        {L'\uF10C', Icon::Underline}, {L'\uF10D', Icon::Strikethrough}, {L'\uF10E', Icon::Circle}, {L'\uF10F', Icon::Line},
        {L'\uF110', Icon::Stamp01}, {L'\uF111', Icon::FileZip}, {L'\uF112', Icon::Scissor01}, {L'\uF113', Icon::Droplet},
        {L'\uF114', Icon::Hand}, {L'\uF115', Icon::Signature}, {L'\uF116', Icon::Xls02}, {L'\uF117', Icon::Ppt02},
        {L'\uF118', Icon::ZoomInArea}, {L'\uF8B1', Icon::File01}, {L'\uF8B2', Icon::BookOpen02},
        {L'\uF8B3', Icon::LayoutGrid},
        // LUMEN 内置字形
        {k::kAdd[0], Icon::Plus}, {k::kRemove[0], Icon::Minus}, {k::kChevronDown[0], Icon::ChevronDown},
        {k::kChevronUp[0], Icon::ChevronUp}, {k::kChevronRight[0], Icon::ChevronRight},
        {k::kChevronLeft[0], Icon::ChevronLeft}, {k::kClose[0], Icon::Cancel01}, {k::kMinimize[0], Icon::Minus},
        {k::kMaximize[0], Icon::ArrowHorizontal},   // LumenPDF 只把它用作“适合宽度”
        {k::kRestore[0], Icon::Square01}, {k::kSearch[0], Icon::Search01}, {k::kHome[0], Icon::Home01},
        {k::kSettings[0], Icon::Settings02}, {k::kDelete[0], Icon::Delete02}, {k::kCheckMark[0], Icon::Check},
        {k::kCheckSquare[0], Icon::CheckmarkSquare02}, {k::kFolder[0], Icon::Folder01},
        {k::kFolderOpen[0], Icon::Folder01}, {k::kSave[0], Icon::FloppyDisk}, {k::kOpenFile[0], Icon::FileImport},
        {k::kRefresh[0], Icon::RotateClockwise},   // LumenPDF 用作“旋转 90°”
        {k::kCopy[0], Icon::Copy}, {k::kPaste[0], Icon::ClipboardPaste}, {k::kCut[0], Icon::Scissor01},
        {k::kMail[0], Icon::Mail01}, {k::kZap[0], Icon::Zap}, {k::kWarning[0], Icon::Alert02},
        {k::kInfo[0], Icon::InformationCircle}, {k::kShield[0], Icon::SecurityCheck},
        {k::kBell[0], Icon::Notification01}, {k::kLayers[0], Icon::Layers01}, {k::kSparkle[0], Icon::KitSparkle},
        {k::kCalendar[0], Icon::Calendar03}, {k::kClock[0], Icon::Clock01}, {k::kPin[0], Icon::Pin},
        {k::kPlay[0], Icon::Play}, {k::kPause[0], Icon::Pause}, {k::kView[0], Icon::Eye}, {k::kHide[0], Icon::ViewOff},
        {k::kEdit[0], Icon::PenTool02}, {k::kDownload[0], Icon::Download01}, {k::kUpload[0], Icon::CloudUpload},
        {k::kShare[0], Icon::Share08}, {k::kLink[0], Icon::Link02}, {k::kImage[0], Icon::Image01},
        {k::kFile[0], Icon::File01}, {k::kArrowLeft[0], Icon::ArrowLeft02}, {k::kArrowRight[0], Icon::ArrowRight02},
        {k::kArrowUp[0], Icon::ArrowUp02}, {k::kArrowDown[0], Icon::ArrowDown02}, {k::kMore[0], Icon::Ellipsis},
        {k::kFilter[0], Icon::FilterHorizontal}, {k::kMenu[0], Icon::Menu01}, {k::kList[0], Icon::List},
        {k::kRows[0], Icon::Rows3}, {k::kLock[0], Icon::SquareLock02}, {k::kUnlock[0], Icon::SquareUnlock02},
        {k::kCloud[0], Icon::Cloud}, {k::kPrint[0], Icon::Printer}, {k::kUndo[0], Icon::Undo02},
        {k::kRedo[0], Icon::Redo02}, {k::kChat[0], Icon::StickyNote02}, {k::kHelp[0], Icon::HelpCircle},
        {k::kTag[0], Icon::Tag01}, {k::kBookmark[0], Icon::Bookmark02}, {k::kFlag[0], Icon::Flag02},
        {k::kPeople[0], Icon::Users}, {k::kVolume[0], Icon::VolumeHigh}, {k::kSun[0], Icon::Sun03},
        {k::kMoon[0], Icon::Moon}, {k::kHeart[0], Icon::Heart}, {k::kSort[0], Icon::Sorting01},
        {k::kGrid[0], Icon::LayoutGrid}, {k::kSliders[0], Icon::SlidersHorizontal}, {k::kKeyboard[0], Icon::Keyboard},
        {k::kSignOut[0], Icon::Logout01}, {k::kExternalLink[0], Icon::WindowsNew},
    };
    const wchar_t c = glyph[0];
    for (const Pair& p : table)
        if (p.glyph == c) return p.icon;
    return lg::Icon::None;
}

// 画一个字形：一律用库图标（没有映射的字形不画）。
inline void DrawGlyph(lg::Painter& p, std::wstring_view glyph, const lg::Rect& box, float size, lg::Color color) {
    const lg::Icon icon = LgIcon(glyph);
    const lg::Rect r{box.x + (box.w - size) * 0.5f, box.y + (box.h - size) * 0.5f, size, size};
    if (icon != lg::Icon::None) lg::DrawIcon(p, icon, r, color);
}

// ---- 玻璃面（网站 GlassCard 的画法：磨砂着色 + 边缘径向弯折 + 投影）----
// coverage：着色盖住背景的比例；悬浮工具条用得比卡片薄，让背景的颜色透出来。
inline void PaintPanelGlass(lg::Painter& p, const lg::Control& owner, const lg::Rect& r, float radius,
                            const lg::Theme& theme, float coverage = -1.0f, bool cap = true) {
    const lg::PageColors page = lg::PageOf(owner, theme);
    lg::Material m = lg::HostMaterial(owner);
    lg::GlassPaint g;
    g.shape = {r, radius};
    g.dark = page.dark;
    g.surface = page.stage;
    if (m.optics == lg::GlassOptics::Kit && !m.tinted) {
        // 深色下磨砂超过 0.62 会发灰发白（像一块奶玻璃），封顶；浅色照用调用方的覆盖率。
        m.tint = coverage >= 0.0f ? (page.dark && cap ? std::min(coverage, 0.62f) : coverage) : (page.dark ? 0.62f : 0.85f);
        if (page.dark && m.line.a <= 0.0f) m.line = {1.0f, 1.0f, 1.0f, 0.45f};
        if (page.dark && m.outline <= 0.0f) m.outline = 0.17f;
        g.mode = lg::KitMode::Radial;
        g.radial = 0.065f * std::max(0.0f, m.refraction);
        lg::kit::LayerLook look;
        look.tint = m.tint;
        look.refraction = m.refraction;
        look.dispersion = 0.0f;
        look.magnify = 0.0f;
        look.light = 0.0f;
        look.shadow = 0.0f;
        look.swell = false;
        g.has_lens = true;
        g.lens = lg::kit::LayerLens(r.h, 0.0f, look);
        g.lens.frost = m.tint;
        lg::DrawBoxShadow(p, r, radius, 10.0f, 28.0f, lg::Color{0.0f, 0.0f, 0.0f, page.dark ? 0.22f : 0.08f});
    }
    g.material = m;
    lg::PaintGlass(p, owner, g);
}

// 悬浮面板：任何 LUMEN 面板（Column / Row / 自定义列）套一层玻璃底，子控件照常布局与绘制。
template <class Base>
class Glass : public Base {
public:
    using Base::Base;
    Glass& Radius(float value) {
        radius_ = value;
        this->Invalidate();
        return *this;
    }
    Glass& Coverage(float value) {
        coverage_ = value;
        this->Invalidate();
        return *this;
    }

protected:
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const lg::Rect& r = this->AbsoluteBounds();
        PaintPanelGlass(p, *this, r, std::min(radius_, std::min(r.w, r.h) * 0.5f), theme,
                        coverage_);
        Base::Draw(p, theme);
    }

private:
    float radius_ = 22.0f;
    float coverage_ = -1.0f;
};
using GlassColumn = Glass<lg::Column>;
using GlassRow = Glass<lg::Row>;

// ================================================================ 适配层：按钮

// lg::Button，接口保留应用原来的 Kind / Glyph / Height / Role。
//   只有图标      安静钮（Quiet）：静止时只有图标，指针靠近一滴清透玻璃凝出；Kind(Primary) = 选中，
//                 常驻一滴实色玻璃（选中色，默认强调蓝；批注工具橙），换选时旧滴缩回、新滴凝出
//   Subtle 文字   同样是安静钮（卡片、工具条里的次要操作）
//   Standard      常驻清透玻璃药丸
//   Primary 文字  强调蓝实色玻璃；Danger 红色实色玻璃
class PdfButton : public lg::Button {
public:
    PdfButton() { Restyle(); }
    explicit PdfButton(std::wstring_view text, lpdf::ButtonKind kind = lpdf::ButtonKind::Subtle)
        : lg::Button(text, lg::GlassSize::Small), kind_(kind) {
        Restyle();
    }
    PdfButton& Text(std::wstring_view text) {
        lg::Button::Text(text);
        Restyle();
        return *this;
    }
    const std::wstring& Text() const noexcept { return lg::Button::Text(); }
    PdfButton& Glyph(std::wstring_view glyph) {
        glyph_ = std::wstring(glyph);
        Icon(LgIcon(glyph), false);
        return *this;
    }
    const std::wstring& Glyph() const noexcept { return glyph_; }
    PdfButton& Kind(lpdf::ButtonKind kind) {
        if (kind_ == kind) return *this;
        kind_ = kind;
        Restyle();
        return *this;
    }
    lpdf::ButtonKind Kind() const noexcept { return kind_; }
    // 选中色（只有图标的按钮 Kind(Primary) 时那滴实色玻璃的颜色）。
    PdfButton& SelectTint(uint32_t rgb) {
        select_rgb_ = rgb;
        Restyle();
        return *this;
    }
    // 高度 → 库的尺寸档（32 / 40 / 48）。
    PdfButton& Height(float h) {
        lg::Button::SizeClass(h <= 36.0f ? lg::GlassSize::Small : (h <= 44.0f ? lg::GlassSize::Medium : lg::GlassSize::Large));
        return *this;
    }
    PdfButton& SizeClass(lg::GlassSize size) {
        lg::Button::SizeClass(size);
        return *this;
    }
    PdfButton& Role(lg::TextRole) { return *this; }
    LPDF_CHAIN(PdfButton, lg::Button)
    PdfButton& OnClick(std::function<void()> fn) { lg::Button::OnClick(std::move(fn)); return *this; }
    // 保存成功等：玻璃里闪一下光（库的 GLOW brief）。
    void Flash() { lg::Button::Flash({0.0f, 0.0f}, AbsoluteBounds(), true); }

private:
    void Restyle() {
        const bool icon_only = lg::Button::Text().empty();
        using K = lpdf::ButtonKind;
        if (kind_ == K::Primary && !icon_only) {
            Quiet(false);
            Selected(false);
            Tint(Rgb(AccentRgb));
        } else if (kind_ == K::Danger) {
            Quiet(false);
            Selected(false);
            Tint(Rgb(0xe5484d));
        } else if (kind_ == K::Standard) {
            Quiet(false);
            Selected(false);
            // 次要动作：低覆盖率的透光玻璃（Regular 的 0.82 在深色下几乎成了一块黑炭）。
            lg::Material m;
            m.tint = 0.38f;
            Material(m);
        } else {
            Material(lg::MaterialKind::Regular);
            Quiet(true);
            Selected(kind_ == K::Primary, Rgb(select_rgb_));
        }
    }
    lpdf::ButtonKind kind_ = lpdf::ButtonKind::Subtle;
    uint32_t select_rgb_ = AccentRgb;
    std::wstring glyph_;
};

// ================================================================ 适配层：文字与输入

// lg::Label：Secondary / Foreground 对应库的 Tone / Ink。
class TextLabel : public lg::Label {
public:
    TextLabel() = default;
    explicit TextLabel(std::wstring_view text, lg::TextRole role = lg::TextRole::Body) : lg::Label(text, role) {}
    TextLabel& Secondary(bool on) {
        Tone(on ? lg::LabelTone::Secondary : lg::LabelTone::Primary);
        return *this;
    }
    TextLabel& Foreground(lg::Color c) {
        Ink(c);
        return *this;
    }
    TextLabel& Alignment(lg::Align a) {
        TextAlign(a);
        return *this;
    }
    // 链式调用保持 Text&（基类的同名设置器返回 lg::Label&）。
    TextLabel& Text(std::wstring_view t) { lg::Label::Text(t); return *this; }
    const std::wstring& Text() const noexcept { return lg::Label::Text(); }
    TextLabel& Role(lg::TextRole r) { lg::Label::Role(r); return *this; }
    TextLabel& Wrap(bool on) { lg::Label::Wrap(on); return *this; }
    TextLabel& Tone(lg::LabelTone t) { lg::Label::Tone(t); return *this; }
    LPDF_CHAIN(TextLabel, lg::Label)
};

// 小号玻璃输入框（h32）；Grow 时 w 是最小宽度。
inline lg::Input& Field(lg::Panel& parent, std::wstring_view placeholder = {}, float w = 60.0f) {
    auto& f = parent.Add<lg::Input>(placeholder, lg::InputSize::Small);
    f.Width(w);
    return f;
}

// lg::Select（与触发器同一块玻璃流出的列表），接口保留 ComboBox 的序号用法。
class Choice : public lg::Select {
public:
    Choice() {
        look_.width = 0.0f;
        look_.height = 32.0f;
        look_.font = 13.0f;
        look_.pad_l = 14.0f;
        look_.pad_r = 10.0f;
        look_.min_width = 120.0f;
    }
    Choice& AddItems(std::initializer_list<std::wstring_view> items) {
        for (auto item : items) AddItem(item);
        return *this;
    }
    Choice& AddItem(std::wstring_view item) {
        Option(std::to_wstring(count_++), item);
        return *this;
    }
    size_t ItemCount() const noexcept { return count_; }
    Choice& SelectedIndex(ptrdiff_t index) {
        Value(index < 0 ? std::wstring() : std::to_wstring(index));
        last_ = index;
        return *this;
    }
    ptrdiff_t SelectedIndex() const noexcept { return Value().empty() ? -1 : std::wcstol(Value().c_str(), nullptr, 10); }
    Choice& OnSelectionChanged(std::function<void(ptrdiff_t, ptrdiff_t)> fn) {
        changed_ = std::move(fn);
        OnValueChange([this](const std::wstring& v) {
            const ptrdiff_t now = v.empty() ? -1 : std::wcstol(v.c_str(), nullptr, 10);
            const ptrdiff_t was = last_;
            last_ = now;
            if (changed_) changed_(was, now);
        });
        return *this;
    }
    LPDF_CHAIN(Choice, lg::Select)

private:
    size_t count_ = 0;
    ptrdiff_t last_ = -1;
    std::function<void(ptrdiff_t, ptrdiff_t)> changed_;
};

// lg::Checkbox，接口保留 CheckBox 的 OnToggled / Text。
class Check : public lg::Checkbox {
public:
    Check() = default;
    explicit Check(std::wstring_view label, bool checked = false) : lg::Checkbox(label, checked), text_(label) {
        SizeClass(lg::CheckboxSize::Small);
    }
    Check& OnToggled(std::function<void(bool)> fn) {
        OnChange(std::move(fn));
        return *this;
    }
    Check& Text(std::wstring_view t) {
        text_ = std::wstring(t);
        Label(t);
        return *this;
    }
    const std::wstring& Text() const noexcept { return text_; }
    using lg::Checkbox::Checked;
    Check& Checked(bool v) { lg::Checkbox::Checked(v); return *this; }
    LPDF_CHAIN(Check, lg::Checkbox)

private:
    std::wstring text_;
};

// ================================================================ 适配层：列表 / 树 / 分段 / 进度

// lg::List（虚拟化玻璃列表），接口保留 ListView 的“数量 + 回调取文字”。
// 重排：Alt+↑ / Alt+↓ 把选中行上下移（另有上移 / 下移按钮）。
class VList : public lg::List {
public:
    using TextFn = std::function<void(size_t, std::wstring&)>;
    VList& ItemText(TextFn fn) { title_ = std::move(fn); return *this; }
    VList& ItemSecondaryText(TextFn fn) { detail_ = std::move(fn); return *this; }
    VList& ItemGlyph(TextFn fn) { glyph_ = std::move(fn); return *this; }
    VList& ItemIconOf(std::function<lg::Icon(size_t)> fn) { icon_ = std::move(fn); return *this; }
    // 彩色图标（非空时代替 ItemIconOf 的线条图标）。
    VList& ItemImageOf(std::function<lg::IconImage(size_t)> fn) { image_ = std::move(fn); return *this; }
    VList& ItemTextRole(lg::TextRole) { return *this; }
    VList& EmptyTitle(std::wstring_view t) { empty_title_ = std::wstring(t); ApplyEmpty(); return *this; }
    VList& EmptyHint(std::wstring_view t) { empty_hint_ = std::wstring(t); ApplyEmpty(); return *this; }
    VList& EmptyGlyph(std::wstring_view g) { empty_icon_ = LgIcon(g); ApplyEmpty(); return *this; }
    VList& CanReorder(bool on) { reorder_ = on; return *this; }
    VList& OnReordered(std::function<void(size_t, size_t)> fn) { reordered_ = std::move(fn); return *this; }
    VList& OnActivate(std::function<void(size_t)> fn) {
        activate_ = std::move(fn);
        lg::List::OnActivate([this](int i) { if (activate_ && i >= 0) activate_(static_cast<size_t>(i)); });
        return *this;
    }
    VList& OnSelectionChanged(std::function<void(ptrdiff_t, ptrdiff_t)> fn) {
        select_ = std::move(fn);
        lg::List::OnSelect([this](int i) {
            const ptrdiff_t was = last_;
            last_ = i;
            if (select_ && !rebuilding_) select_(was, i);
        });
        return *this;
    }
    size_t ItemCount() const noexcept { return count_; }
    VList& ItemCount(size_t n, bool = false) {
        count_ = n;
        Rebuild();
        return *this;
    }
    void RefreshItems() { Rebuild(); }
    ptrdiff_t SelectedIndex() const noexcept { return Selected(); }
    VList& SelectedIndex(ptrdiff_t index) {
        Select(index < 0 || static_cast<size_t>(index) >= count_ ? -1 : static_cast<int>(index));
        last_ = Selected();
        return *this;
    }

protected:
    bool OnKey(uint32_t vk) override {
        if (reorder_ && reordered_ && (vk == 0x26 || vk == 0x28) && (GetKeyState(0x12) & 0x8000)) {
            const int at = Selected();
            const int to = at + (vk == 0x26 ? -1 : 1);
            if (at >= 0 && to >= 0 && static_cast<size_t>(to) < count_) reordered_(static_cast<size_t>(at), static_cast<size_t>(to));
            return true;
        }
        return lg::List::OnKey(vk);
    }

private:
    void ApplyEmpty() { Empty(empty_icon_, empty_title_, empty_hint_); }
    void Rebuild() {
        const int keep = Selected();
        std::vector<lg::ListItem> items;
        items.reserve(count_);
        std::wstring s;
        for (size_t i = 0; i < count_; ++i) {
            lg::ListItem it;
            if (title_) { s.clear(); title_(i, s); it.title = s; }
            if (detail_) { s.clear(); detail_(i, s); it.detail = s; }
            if (icon_) it.icon = icon_(i);
            else if (glyph_) { s.clear(); glyph_(i, s); it.icon = LgIcon(s); }
            if (image_) it.image = image_(i);
            items.push_back(std::move(it));
        }
        rebuilding_ = true;
        Items(std::move(items));
        if (keep >= 0 && static_cast<size_t>(keep) < count_) Select(keep);
        rebuilding_ = false;
        last_ = Selected();
    }
    TextFn title_, detail_, glyph_;
    std::function<lg::Icon(size_t)> icon_;
    std::function<lg::IconImage(size_t)> image_;
    std::function<void(size_t)> activate_;
    std::function<void(ptrdiff_t, ptrdiff_t)> select_;
    std::function<void(size_t, size_t)> reordered_;
    std::wstring empty_title_, empty_hint_;
    lg::Icon empty_icon_ = lg::Icon::Files01;
    size_t count_ = 0;
    ptrdiff_t last_ = -1;
    bool reorder_ = false, rebuilding_ = false;
};

// lg::Tree（子行流出、导槽、行进透镜），接口保留 TreeView 的扁平数据（parents[i] = 父项序号）。
class VTree : public lg::Tree {
public:
    static constexpr size_t kNone = ~size_t{0};
    using TextFn = std::function<void(size_t, std::wstring&)>;
    VTree& ItemText(TextFn fn) { title_ = std::move(fn); return *this; }
    VTree& Role(lg::TextRole) { return *this; }
    // 父项必须排在子项之前（文档大纲的扁平顺序即如此），于是树的 id 与序号一致。
    VTree& SetFlatData(const std::vector<size_t>& parents) {
        Clear();
        std::wstring s;
        for (size_t i = 0; i < parents.size(); ++i) {
            s.clear();
            if (title_) title_(i, s);
            const size_t p = parents[i];
            Add(p == kNone || p >= i ? kRoot : static_cast<int>(p), s);
        }
        return *this;
    }
    VTree& ExpandAll() { lg::Tree::ExpandAll(true); return *this; }
    VTree& Expand(size_t id) { lg::Tree::Expand(static_cast<int>(id), true); return *this; }
    size_t SelectedId() const noexcept { const int s = Selected(); return s < 0 ? kNone : static_cast<size_t>(s); }
    VTree& SelectedId(size_t id) { Select(id == kNone ? -1 : static_cast<int>(id)); return *this; }
    VTree& RevealId(size_t) { return *this; }   // Select 自带展开祖先 + 滚入视野
    VTree& OnSelectionChanged(std::function<void(size_t)> fn) {
        OnSelect([fn = std::move(fn)](int id) { if (id >= 0 && fn) fn(static_cast<size_t>(id)); });
        return *this;
    }
    VTree& OnActivate(std::function<void(size_t)> fn) {
        lg::Tree::OnActivate([fn = std::move(fn)](int id) { if (id >= 0 && fn) fn(static_cast<size_t>(id)); });
        return *this;
    }

private:
    TextFn title_;
};

// lg::Tabs（选中高亮是一枚会流动的透镜），接口保留 Segmented 的 AddItem / SelectedIndex。
class SideTabs : public lg::Tabs {
public:
    SideTabs() { SizeClass(lg::GlassSize::Small); }
    SideTabs& AddItem(std::wstring_view text) { Item(text); return *this; }
    SideTabs& Role(lg::TextRole) { return *this; }
    // 程序选中：不触发回调（与原 Segmented 用法一致——调用方随后自己切面板）。
    SideTabs& SelectedIndex(ptrdiff_t index) {
        quiet_ = true;
        Select(static_cast<int>(index));
        quiet_ = false;
        return *this;
    }
    ptrdiff_t SelectedIndex() const noexcept { return Selected(); }
    SideTabs& OnSelectionChanged(std::function<void(ptrdiff_t, ptrdiff_t)> fn) {
        changed_ = std::move(fn);
        OnSelect([this](int now) {
            const ptrdiff_t was = last_;
            last_ = now;
            if (changed_ && !quiet_) changed_(was, now);
        });
        return *this;
    }

private:
    std::function<void(ptrdiff_t, ptrdiff_t)> changed_;
    ptrdiff_t last_ = 0;
    bool quiet_ = false;
};

// lg::DocTabs（选中标签托在一滴清透玻璃上，关闭时留下一滴被吸走），标签用字符串 id 管理。
//   标题前的“● ”换成库的未保存圆点。
class PdfTabs : public lg::DocTabs {
public:
    struct Item {
        std::wstring id;
        std::wstring title;
    };
    PdfTabs() {
        ShowAdd(true);
        OnSelect([this](int i) {
            if (changed_ && !moving_) changed_(-1, i);
        });
        OnClose([this](int i) {
            if (i < 0 || static_cast<size_t>(i) >= ids_.size()) return false;
            if (removing_) return true;
            return closing_ ? closing_(ids_[static_cast<size_t>(i)].id) : true;
        });
    }
    PdfTabs& Role(lg::TextRole) { return *this; }
    PdfTabs& SelectedRole(lg::TextRole) { return *this; }
    PdfTabs& OnSelectionChanged(std::function<void(ptrdiff_t, ptrdiff_t)> fn) { changed_ = std::move(fn); return *this; }
    PdfTabs& OnTabClosing(std::function<bool(std::wstring_view)> fn) { closing_ = std::move(fn); return *this; }
    void AddTab(const Item& item) {
        ids_.push_back({item.id, item.title});
        if (!PdfIconImage().Empty()) Add(Strip(item.title), PdfIconImage(), false);
        else Add(Strip(item.title), lg::Icon::Pdf02, false);
    }
    size_t TabCount() const noexcept { return ids_.size(); }
    const Item& Tab(size_t i) const { return ids_[i]; }
    ptrdiff_t SelectedIndex() const noexcept { return Selected(); }
    std::wstring SelectedId() const {
        const int s = Selected();
        return s >= 0 && static_cast<size_t>(s) < ids_.size() ? ids_[static_cast<size_t>(s)].id : std::wstring();
    }
    void SelectedId(std::wstring_view id) {
        const int i = IndexOf(id);
        if (i >= 0) Select(i);
    }
    void CloseTab(std::wstring_view id) {
        const int i = IndexOf(id);
        if (i < 0) return;
        removing_ = true;
        ids_.erase(ids_.begin() + i);
        Close(i);
        removing_ = false;
    }
    void Title(std::wstring_view id, std::wstring title) {
        const int i = IndexOf(id);
        if (i < 0 || ids_[static_cast<size_t>(i)].title == title) return;
        ids_[static_cast<size_t>(i)].title = title;
        const bool dirty = title.rfind(L"● ", 0) == 0;
        lg::DocTabs::Title(i, Strip(title));
        Modified(i, dirty);
    }
    void MoveTab(size_t from, size_t to) {
        if (from >= ids_.size() || to >= ids_.size() || from == to) return;
        std::swap(ids_[from], ids_[to]);
        for (size_t k : {from, to}) {
            lg::DocTabs::Title(static_cast<int>(k), Strip(ids_[k].title));
            Modified(static_cast<int>(k), ids_[k].title.rfind(L"● ", 0) == 0);
        }
        // 选中跟着标签走：同一个文档仍是当前文档，所以不发选择变化。
        const int s = Selected();
        const int f = static_cast<int>(from), t = static_cast<int>(to);
        if (s == f || s == t) {
            moving_ = true;
            Select(s == f ? t : f);
            moving_ = false;
        }
    }

private:
    static std::wstring Strip(std::wstring_view t) {
        if (t.rfind(L"● ", 0) == 0) t.remove_prefix(2);
        return std::wstring(t);
    }
    int IndexOf(std::wstring_view id) const {
        for (size_t i = 0; i < ids_.size(); ++i)
            if (ids_[i].id == id) return static_cast<int>(i);
        return -1;
    }
    std::vector<Item> ids_;
    bool moving_ = false;
    std::function<void(ptrdiff_t, ptrdiff_t)> changed_;
    std::function<bool(std::wstring_view)> closing_;
    bool removing_ = false;
};

// lg::Progress（液体从左边涨上来，前沿一颗玻璃珠）。
class Bar : public lg::Progress {
public:
    Bar() { Width(200.0f); }
    Bar& Value(double v) { lg::Progress::Value(static_cast<float>(v)); return *this; }
    Bar& Indeterminate(bool on) { lg::Progress::Indeterminate(on); return *this; }
};

// lg::Spinner（一圈玻璃水珠）。Indeterminate(false) 时隐藏（不转就不画）。
class Spin : public lg::Spinner {
public:
    Spin() { SizeClass(lg::SpinnerSize::Large); }
    Spin& Box(float) { return *this; }
    Spin& Indeterminate(bool on) { Visible(on); return *this; }
};

// ================================================================ PDF 专用玻璃件

// 左侧模式栏条目：图标在上、文字在下。选中项常驻一滴模式色的实色玻璃（阅读蓝 / 批注橙 / 页面绿 / 合并紫），
// 换模式时旧的那滴缩回、新的那滴从中心凝出（弹簧带回弹）；悬停时一滴清透玻璃凝出；按下按库的 GLOW / LIGHT 进光。
class RailButton final : public lg::GlassOf<RailButton> {
public:
    explicit RailButton(std::wstring_view label) : label_(label) {}
    void Active(bool value) {
        if (active_ == value) return;
        active_ = value;
        if (!WindowOf() || MotionScale() <= 0.0f) { chosen_.Snap(active_ ? 1.0f : 0.0f); Invalidate(); }
        else Animate();
    }
    bool Active() const noexcept { return active_; }
    RailButton& Look(lg::Icon icon, uint32_t accent) { icon_ = icon; accent_ = accent; Invalidate(); return *this; }
    RailButton& Glyph(std::wstring_view) { return *this; }
    RailButton& OnClick(std::function<void()> fn) { click_ = std::move(fn); return *this; }

protected:
    lg::Size Measure(lg::Size, const lg::Theme&) override { return {64, 60}; }
    bool TickMotion(float dt) override {
        bool moving = GlassOf::TickMotion(dt);
        const float t = active_ ? 1.0f : 0.0f;
        if (MotionScale() <= 0.0f) { chosen_.Snap(t); return moving; }
        return chosen_.Step(t, {15.0f, 0.62f}, dt) || moving;
    }
    lg::Rect Pill() const { return {absolute_.x + (absolute_.w - 48) / 2, absolute_.y + 3, 48, 34}; }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const lg::PageColors page = Page(theme);
        const bool enabled = Enabled();
        const float hover = enabled ? std::clamp(hover_x_.x, 0.0f, 1.2f) : 0.0f;
        const float chosen = std::clamp(chosen_.x, 0.0f, 1.15f);
        const float shown = std::max({chosen, hover, std::clamp(press_.x, 0.0f, 1.0f)});
        const lg::Rect pill = Pill();
        if (shown > 0.01f) {
            const float k = kitLerp(0.72f, 1.0f, std::min(shown, 1.1f)) + 0.05f * std::clamp(press_.x, 0.0f, 1.0f);
            const lg::Rect r = lg::ScaleRect(pill, k, k);
            lg::GlassPaint g;
            g.shape = {r, r.h * 0.5f};
            g.dark = page.dark;
            g.surface = page.stage;
            g.rest_height = pill.h;
            g.press = press_.x;
            g.alpha = std::min(1.0f, shown) * (enabled ? 1.0f : 0.4f);
            g.smooth_k = lg::kit::CohesionSoftness(pill.h);
            g.material = chosen > 0.5f ? lg::Material::Tinted(Rgb(accent_)) : lg::Material::Regular();
            FillLight(g, r, page.dark);
            lg::PaintGlass(p, *this, g);
        }
        lg::Color ink = page.foreground;
        lg::Color icon_ink = chosen > 0.5f ? lg::Color{1, 1, 1, 1} : ink;
        if (chosen <= 0.5f) icon_ink.a *= hover > 0.5f ? 0.92f : 0.7f;
        if (!enabled) icon_ink.a *= 0.4f;
        const lg::Rect ib{pill.x + (pill.w - 20) / 2, pill.y + (pill.h - 20) / 2, 20, 20};
        if (icon_ != lg::Icon::None) lg::DrawIcon(p, icon_, ib, icon_ink);
        lg::Color text = ink;
        text.a *= !enabled ? 0.35f : (active_ ? 1.0f : (hover > 0.5f ? 0.85f : 0.62f));
        p.DrawText(label_, {absolute_.x, absolute_.y + 40, absolute_.w, 18},
                   active_ ? lg::TextRole::CaptionStrong : lg::TextRole::Caption, text, lg::Align::Center);
        if (FocusVisible()) lg::DrawFocusRing(p, pill, 17, 1.0f);
    }
    void OnMouseDown(lg::Point local, uint32_t) override {
        if (!Enabled()) return;
        pointer_ = local;
        BeginPress(local, Pill(), true);
    }
    void OnMouseUp(lg::Point local, uint32_t) override {
        if (!pressed_) return;
        EndPress();
        if (LocalInside(absolute_, local) && click_) click_();
    }
    bool OnKey(uint32_t vk) override {
        if ((vk == 0x0D || vk == 0x20) && Enabled() && click_) { click_(); return true; }
        return false;
    }
    bool Focusable() const noexcept override { return true; }
    lg::CursorShape CursorAt(lg::Point) const override { return lg::CursorShape::Hand; }
    lg::AutomationControlType AutomationType() const noexcept override { return lg::AutomationControlType::Button; }
    uint32_t AutomationPatterns() const noexcept override { return lg::kPatternInvoke; }
    std::wstring AutomationName() const override { return accessible_name_.empty() ? label_ : accessible_name_; }
    bool AutomationInvoke() override { if (click_ && Enabled()) click_(); return true; }

private:
    static float kitLerp(float a, float b, float t) { return a + (b - a) * t; }
    std::wstring label_;
    bool active_ = false;
    lg::Icon icon_ = lg::Icon::None;
    uint32_t accent_ = AccentRgb;
    lg::kit::Spring chosen_{};
    std::function<void()> click_;
};

// 色块：每一块颜色本身就是一滴实色玻璃（不是平涂圆点）。悬停鼓起，选中时变大并套一圈清透玻璃环，
// 按下按库的光进光。ColorDot 是工具坞上的“当前颜色”，展开色板时外圈常亮。
class ColorDrop : public lg::GlassOf<ColorDrop> {
public:
    explicit ColorDrop(uint32_t rgb, float box = 30.0f) : rgb_(rgb), box_(box) {}
    void Active(bool value) { if (active_ == value) return; active_ = value; Animate(); Invalidate(); }
    void Rgb(uint32_t rgb) { if (rgb_ == rgb) return; rgb_ = rgb; Invalidate(); }
    uint32_t Rgb() const noexcept { return rgb_; }
    void Open(bool value) { Active(value); }
    ColorDrop& OnClick(std::function<void()> fn) { click_ = std::move(fn); return *this; }

protected:
    lg::Size Measure(lg::Size, const lg::Theme&) override { return {box_, box_}; }
    bool TickMotion(float dt) override {
        bool moving = GlassOf::TickMotion(dt);
        const float t = active_ ? 1.0f : 0.0f;
        if (MotionScale() <= 0.0f) { ring_.Snap(t); return moving; }
        return ring_.Step(t, {15.0f, 0.62f}, dt) || moving;
    }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const lg::PageColors page = Page(theme);
        const bool on = Enabled();
        const float hover = on ? std::clamp(hover_x_.x, -0.2f, 1.2f) : 0.0f;
        const float ring = std::clamp(ring_.x, 0.0f, 1.15f);
        const float cx = absolute_.x + absolute_.w * 0.5f, cy = absolute_.y + absolute_.h * 0.5f;
        if (ring > 0.01f) {
            // 选中：外圈一枚清透玻璃（与 Checkbox 帽同一种光学），色滴在它下面被弯折。
            const float rr = box_ * 0.5f * (0.8f + 0.2f * ring);
            lg::GlassPaint g;
            g.shape = {lg::CenterRect(cx, cy, rr, rr), rr};
            g.dark = page.dark;
            g.surface = page.stage;
            g.rest_height = box_;
            g.alpha = std::min(1.0f, ring);
            g.material = lg::Material::Regular();
            lg::PaintGlass(p, *this, g);
        }
        const float d = box_ * (0.56f + 0.08f * hover + 0.06f * ring) + 2.0f * std::clamp(press_.x, 0.0f, 1.0f);
        lg::GlassPaint c;
        c.shape = {lg::CenterRect(cx, cy, d * 0.5f, d * 0.5f), d * 0.5f};
        c.dark = page.dark;
        c.surface = page.stage;
        c.rest_height = d;
        c.press = press_.x;
        c.alpha = on ? 1.0f : 0.35f;
        c.material = lg::Material::Tinted(ui::Rgb(rgb_));
        FillLight(c, c.shape.rect, page.dark);
        lg::PaintGlass(p, *this, c);
        if (FocusVisible()) lg::DrawFocusRing(p, absolute_, box_ * 0.5f, 1.0f);
    }
    void OnMouseDown(lg::Point local, uint32_t) override {
        if (!Enabled()) return;
        pointer_ = local;
        BeginPress(local, absolute_, true);
    }
    void OnMouseUp(lg::Point local, uint32_t) override {
        if (!pressed_) return;
        EndPress();
        if (LocalInside(absolute_, local) && click_) click_();
    }
    bool OnKey(uint32_t vk) override {
        if ((vk == 0x0D || vk == 0x20) && Enabled() && click_) { click_(); return true; }
        return false;
    }
    bool Focusable() const noexcept override { return true; }
    lg::CursorShape CursorAt(lg::Point) const override { return lg::CursorShape::Hand; }
    lg::AutomationControlType AutomationType() const noexcept override { return lg::AutomationControlType::Button; }
    uint32_t AutomationPatterns() const noexcept override { return lg::kPatternInvoke; }
    bool AutomationInvoke() override { if (click_ && Enabled()) click_(); return true; }

private:
    uint32_t rgb_;
    float box_;
    bool active_ = false;
    lg::kit::Spring ring_{};
    std::function<void()> click_;
};
class ColorSwatch final : public ColorDrop {
public:
    explicit ColorSwatch(uint32_t rgb) : ColorDrop(rgb, 30.0f) {}
};
class ColorDot final : public ColorDrop {
public:
    ColorDot() : ColorDrop(0xd33445, 36.0f) {}
};

// 侧栏分隔握柄（替代 LUMEN Splitter 的竖条）：静止时不画，只留 8 DIP 的拖动带；
// 指针靠近时从缝里涨出一粒竖向玻璃胶囊（4×36，欠阻尼弹簧，像水滴鼓起），按下时再变粗、拉长一点；
// 拖动按屏幕光标算位移：握柄随侧栏一起移动，捕获期间送来的局部坐标仍以按下时的位置为基准，
// 用“新位置 + 旧局部坐标”会正反馈越拖越快。松手报告一次 OnDragEnded。
class SeamGrip final : public lg::ControlOf<SeamGrip> {
public:
    SeamGrip& Thickness(float dip) { thick_ = dip; RelayoutParent(); return *this; }
    SeamGrip& OnDrag(std::function<void(float)> fn) { drag_ = std::move(fn); return *this; }
    SeamGrip& OnDragEnded(std::function<void()> fn) { ended_ = std::move(fn); return *this; }

protected:
    lg::Size Measure(lg::Size available, const lg::Theme&) override {
        return {thick_, std::isfinite(available.h) ? available.h : 0.0f};
    }
    lg::CursorShape CursorAt(lg::Point) const override { return lg::CursorShape::SizeWE; }
    void OnMouseEnter() override { lg::ControlOf<SeamGrip>::OnMouseEnter(); hover_ = true; Kick(); }
    void OnMouseLeave() override { lg::ControlOf<SeamGrip>::OnMouseLeave(); hover_ = false; Kick(); }
    void OnMouseDown(lg::Point, uint32_t) override {
        dragging_ = true;
        last_x_ = CursorX();
        Kick();
    }
    void OnMouseMove(lg::Point, uint32_t) override {
        if (!dragging_) return;
        const float x = CursorX();
        const float dx = x - last_x_;
        if (std::fabs(dx) < 0.01f) return;
        last_x_ = x;
        if (drag_) drag_(dx);
    }
    void OnMouseUp(lg::Point, uint32_t) override {
        if (!dragging_) return;
        dragging_ = false;
        Kick();
        if (ended_) ended_();
    }
    bool OnAnimate(float dt) override {
        const bool base = lg::ControlOf<SeamGrip>::OnAnimate(dt);
        dt = std::min(dt, 0.05f);
        const float sw = (hover_ || dragging_) ? 1.0f : 0.0f, pr = dragging_ ? 1.0f : 0.0f;
        bool m = false;
        if (MotionScale() <= 0.0f) { swell_.Snap(sw); press_.Snap(pr); }
        else {
            m = swell_.Step(sw, lg::kit::kHoverX, dt) || m;
            m = press_.Step(pr, lg::kit::kPress, dt) || m;
        }
        Invalidate();
        return base || m;
    }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const float k = std::clamp(swell_.x, 0.0f, 1.3f);
        if (k <= 0.01f) return;   // 静止零开销
        const float pr = std::clamp(press_.x, 0.0f, 1.2f);
        const float w = (2.0f + 2.0f * k) * (1.0f + 0.35f * pr);
        const float h = (14.0f + 22.0f * k) * (1.0f + 0.18f * pr);
        const lg::Rect r{absolute_.x + (absolute_.w - w) * 0.5f, absolute_.y + (absolute_.h - h) * 0.5f, w, h};
        const lg::PageColors page = lg::PageOf(*this, theme);
        const float a = std::min(1.0f, k);
        lg::DrawBoxShadow(p, r, w * 0.5f, 1.0f, 6.0f, lg::Color{0.0f, 0.0f, 0.0f, (page.dark ? 0.32f : 0.14f) * a});
        p.FillRoundedRect(r, w * 0.5f, page.dark ? lg::Color{1.0f, 1.0f, 1.0f, 0.30f * a} : lg::Color{1.0f, 1.0f, 1.0f, 0.78f * a});
        // 顶部高光 + 细描边：一粒厚玻璃的边
        const lg::Rect hi{r.x + w * 0.22f, r.y + 2.0f, w * 0.56f, h * 0.38f};
        p.FillRoundedRect(hi, hi.w * 0.5f, lg::Color{1.0f, 1.0f, 1.0f, (page.dark ? 0.35f : 0.55f) * a});
        p.StrokeRoundedRect(r, w * 0.5f, page.dark ? lg::Color{1.0f, 1.0f, 1.0f, 0.38f * a} : lg::Color{0.0f, 0.0f, 0.0f, 0.10f * a}, 1.0f);
    }

private:
    void Kick() { Animate(); Invalidate(); }
    // 屏幕光标 x（DIP）。
    float CursorX() const {
        POINT pt{};
        GetCursorPos(&pt);
        UINT dpi = 96;
        if (auto* w = WindowOf()) if (auto h = static_cast<HWND>(w->NativeHandle())) dpi = GetDpiForWindow(h);
        return static_cast<float>(pt.x) * 96.0f / static_cast<float>(dpi ? dpi : 96);
    }
    float thick_ = 8.0f;
    float last_x_ = 0.0f;
    bool hover_ = false, dragging_ = false;
    lg::kit::Spring swell_{}, press_{};
    std::function<void(float)> drag_;
    std::function<void()> ended_;
};

// 图标块（替代 lumen::IconView）：库图标，接口与 IconView 用到的部分一致（Box / IconSize / Foreground）。
class IconBox : public lg::ControlOf<IconBox> {
public:
    explicit IconBox(std::wstring_view glyph) : glyph_(glyph) {}
    IconBox& Box(float value) { box_ = value; RelayoutParent(); return *this; }
    IconBox& IconSize(float value) { size_ = value; Invalidate(); return *this; }
    IconBox& Foreground(lg::Color value) { color_ = value; Invalidate(); return *this; }
    IconBox& Background(lg::Color value) { back_ = value; Invalidate(); return *this; }
    IconBox& CornerRadius(float value) { radius_ = value; Invalidate(); return *this; }

protected:
    lg::Size Measure(lg::Size, const lg::Theme&) override { return {box_, box_}; }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        lg::Color c = color_;
        if (c.a <= 0.0f) { c = lg::PageOf(*this, theme).foreground; c.a *= 0.72f; }
        if (back_.a > 0.0f) p.FillRoundedRect(absolute_, radius_, back_);
        DrawGlyph(p, glyph_, absolute_, size_ + 2.0f, c);
    }
    bool HitTransparent() const noexcept override { return true; }

private:
    std::wstring glyph_;
    float box_ = 20.0f, size_ = 14.0f;
    lg::Color color_{0.0f, 0.0f, 0.0f, 0.0f};
    lg::Color back_{0.0f, 0.0f, 0.0f, 0.0f};
    float radius_ = 0.0f;
};

}  // namespace lpdf::ui


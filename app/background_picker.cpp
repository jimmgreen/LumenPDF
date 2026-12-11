// 界面背景选择器：玻璃对话框里一组缩略图（动态树苗 + 3 张内置图 + 本机图片），点一下立即预览——
// 对话框四周的玻璃当场折射新背景；“使用”保存，取消 / Esc 还原。也可以把图片直接拖到缩略图上。
#include "application.h"
#include "ui.h"
#include "backgrounds.h"
#include <lg/Draw.h>
#include <lg/GlassHost.h>
#include <lg/Shader.h>
#include <wrl/client.h>
#include <d2d1_1.h>
#include <algorithm>
#include <cmath>

namespace lpdf {
using namespace lg;
namespace {
namespace bg = backgrounds;
// lpdf::Rect / Point 是页面坐标类型；控件这里一律用界面库的。
using Rect = lg::Rect;
using Point = lg::Point;
using Size = lg::Size;

constexpr int kColumns = 3;
constexpr float kGap = 14.0f, kRowGap = 10.0f, kLabelH = 24.0f, kRadius = 12.0f, kAspect = 0.60f;
constexpr int kThumbW = 384, kThumbH = 230;   // 缩略图像素（约 2× 显示尺寸）

struct Tile {
    std::string key;          // 设置字符串；占位格为空
    std::wstring name;
    Bitmap pixels;            // 预乘 BGRA；动态树苗 / 占位格为空
    bool live{};              // 动态树苗：用 LG 着色器现画
    bool placeholder{};       // “本机图片…”：点了打开文件对话框
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    void* device{};
    float hover{};            // 悬停动画 0..1
};

class BackgroundGrid final : public Control {
public:
    std::function<void(const std::string&)> chosen;
    std::function<void()> browse;
    std::function<void(std::filesystem::path)> dropped;

    explicit BackgroundGrid(bool dark) : dark_(dark) {}
    void Dark(bool dark) { dark_ = dark; Invalidate(); }
    void Selected(const std::string& key) { selected_ = key; Invalidate(); }
    void Tiles(std::vector<Tile> tiles) {
        tiles_ = std::move(tiles);
        hover_ = pressed_ = -1;
        focus_ = std::clamp(focus_, 0, std::max(0, static_cast<int>(tiles_.size()) - 1));
        Invalidate();
    }

protected:
    Size Measure(Size available, const Theme&) override {
        const float w = std::isfinite(available.w) && available.w > 0 ? available.w : 548.0f;
        const float tw = (w - kGap * (kColumns - 1)) / kColumns;
        const int rows = (static_cast<int>(tiles_.size()) + kColumns - 1) / kColumns;
        return {w, 6.0f + rows * (tw * kAspect + kLabelH) + std::max(0, rows - 1) * kRowGap};
    }
    void Prepare(Painter& p) override {
        // 圆角裁剪的几何必须在 Prepare 里备好（与 Draw 同一矩形），否则 PushRoundedClip 不生效、缩略图露出直角。
        for (size_t i = 0; i < tiles_.size(); ++i) p.PrepareRoundedClip(LiftedRect(static_cast<int>(i)), kRadius);
        for (size_t i = 0; i < tiles_.size(); ++i)
            p.PrepareText(tiles_[i].name, LabelRect(static_cast<int>(i)), TextRole::Caption, LabelColor(static_cast<int>(i)), Align::Center);
    }
    void Draw(Painter& p, const Theme&) override {
        const Color accent = ui::Rgb(dark_ ? 0x7da2ff : ui::AccentRgb);
        for (size_t n = 0; n < tiles_.size(); ++n) {
            const int i = static_cast<int>(n);
            auto& t = tiles_[n];
            const bool sel = !t.placeholder && t.key == selected_;
            const Rect r = LiftedRect(i);
            // 投影：浮起越高越散
            p.DrawGlow(r, kRadius, Color(0, 0, 0, (dark_ ? 0.42f : 0.16f) + 0.10f * t.hover), 0.9f + 0.5f * t.hover);
            p.PushRoundedClip(r, kRadius);
            if (t.live) {
                if (!lg::PaintShader(p, r, lg::SaplingsBackdrop(dark_)))
                    p.FillRoundedRectLinear(r, kRadius, ui::Rgb(dark_ ? 0x24506e : 0xcfe3f2), ui::Rgb(dark_ ? 0x22381f : 0xb8cfa6));
            } else if (t.placeholder) {
                p.FillRoundedRect(r, kRadius, dark_ ? Color(1, 1, 1, 0.07f + 0.05f * t.hover) : Color(1, 1, 1, 0.38f + 0.12f * t.hover));
            } else if (!t.pixels.bgra.empty()) {
                if (!t.bitmap || t.device != p.DeviceIdentity()) {
                    t.bitmap.Attach(p.CreateBitmapBgra(t.pixels.width, t.pixels.height, t.pixels.bgra.data(), t.pixels.stride));
                    t.device = p.DeviceIdentity();
                }
                if (t.bitmap) p.DrawBitmap(t.bitmap.Get(), r, true);
            }
            // 玻璃高光：上沿一抹亮，悬停更亮
            p.FillRoundedRectLinear({r.x, r.y, r.w, r.h * 0.5f}, kRadius, Color(1, 1, 1, 0.16f + 0.10f * t.hover), Color(1, 1, 1, 0.0f));
            p.PopRoundedClip();
            p.StrokeRoundedRect(r.Inset(0.5f, 0.5f), kRadius,
                                dark_ ? Color(1, 1, 1, 0.22f + 0.18f * t.hover) : Color(1, 1, 1, 0.70f + 0.2f * t.hover), 1.0f);
            if (t.placeholder) {
                const Color ink = dark_ ? Color(1, 1, 1, 0.78f) : ui::Rgb(0x34404a, 0.78f);
                p.StrokeRoundedRect(r.Inset(5.5f, 5.5f), kRadius - 5, dark_ ? Color(1, 1, 1, 0.20f) : ui::Rgb(0x34404a, 0.18f), 1.0f);
                const float s = 26.0f;
                lg::DrawIcon(p, lg::Icon::Image01, {r.x + (r.w - s) / 2, r.y + r.h / 2 - s / 2 - 2, s, s}, ink);
                const float b = 15.0f;
                const Rect plus{r.x + r.w / 2 + 6, r.y + r.h / 2 + 2, b, b};
                p.FillRoundedRect(plus.Inset(-1.5f, -1.5f), b, accent);
                lg::DrawIcon(p, lg::Icon::KitPlus, plus.Inset(2.5f, 2.5f), Color(1, 1, 1, 1));
            }
            if (sel) {
                p.StrokeRoundedRect(r.Inset(-3.5f, -3.5f), kRadius + 3.5f, accent, 2.5f);
                const float d = 22.0f;
                const Rect badge{r.Right() - d - 7, r.y + 7, d, d};
                p.DrawGlow(badge, d / 2, Color(0, 0, 0, 0.30f), 0.8f);
                p.FillRoundedRect(badge, d / 2, accent);
                p.StrokeRoundedRect(badge.Inset(0.5f, 0.5f), d / 2, Color(1, 1, 1, 0.55f), 1.0f);
                lg::DrawIcon(p, lg::Icon::KitCheck, badge.Inset(5, 5), Color(1, 1, 1, 1), 2.4f);
            }
            if (i == focus_ && FocusVisible())
                p.StrokeRoundedRect(r.Inset(-6.5f, -6.5f), kRadius + 6.5f, dark_ ? Color(1, 1, 1, 0.85f) : ui::Rgb(0x1d2733, 0.8f), 1.5f);
            p.DrawText(t.name, LabelRect(i), TextRole::Caption, LabelColor(i), Align::Center);
        }
    }
    void OnMouseMove(Point local, uint32_t) override { Hover(HitTile(local)); }
    void OnMouseLeave() override { Control::OnMouseLeave(); Hover(-1); pressed_ = -1; }
    void OnMouseDown(Point local, uint32_t buttons) override {
        if (!(buttons & 1)) return;
        pressed_ = HitTile(local);
        if (pressed_ >= 0) { focus_ = pressed_; Focus(); }
    }
    void OnMouseUp(Point local, uint32_t) override {
        const int hit = HitTile(local);
        if (hit >= 0 && hit == pressed_) Activate(hit);
        pressed_ = -1;
    }
    CursorShape CursorAt(Point local) const override { return HitTile(local) >= 0 ? CursorShape::Hand : CursorShape::Arrow; }
    bool Focusable() const noexcept override { return true; }
    bool OnKey(uint32_t vk) override {
        const int n = static_cast<int>(tiles_.size());
        if (n == 0) return false;
        int next = focus_;
        if (vk == VK_LEFT) next = std::max(0, focus_ - 1);
        else if (vk == VK_RIGHT) next = std::min(n - 1, focus_ + 1);
        else if (vk == VK_UP) next = focus_ - kColumns >= 0 ? focus_ - kColumns : focus_;
        else if (vk == VK_DOWN) next = focus_ + kColumns < n ? focus_ + kColumns : focus_;
        else if (vk == VK_HOME) next = 0;
        else if (vk == VK_END) next = n - 1;
        else if (vk == VK_SPACE) { Activate(focus_); return true; }
        else return false;
        if (next != focus_) {
            focus_ = next;
            // 方向键直接预览（占位格只移动焦点，按空格才打开文件对话框）
            if (!tiles_[focus_].placeholder) Activate(focus_);
            Invalidate();
        }
        return true;
    }
    void OnFileDrop(std::vector<std::wstring> paths) override {
        if (!paths.empty() && dropped) dropped(std::filesystem::path(paths.front()));
    }
    bool OnAnimate(float dt) override {
        const bool base = Control::OnAnimate(dt);
        bool moving = false;
        const float k = 1.0f - std::exp(-dt * 16.0f);
        for (size_t i = 0; i < tiles_.size(); ++i) {
            const float target = static_cast<int>(i) == hover_ ? 1.0f : 0.0f;
            auto& h = tiles_[i].hover;
            h += (target - h) * k;
            if (std::abs(target - h) > 0.004f) moving = true;
            else h = target;
        }
        Invalidate();
        return base || moving;
    }
    std::wstring AutomationName() const override { return L"界面背景"; }
    AutomationControlType AutomationType() const noexcept override { return AutomationControlType::List; }
    std::wstring AutomationValue() const override {
        for (const auto& t : tiles_)
            if (!t.placeholder && t.key == selected_) return t.name;
        return {};
    }
    int AutomationItemCount() const noexcept override { return static_cast<int>(tiles_.size()); }
    std::wstring AutomationItemName(int index) const override {
        return index >= 0 && index < static_cast<int>(tiles_.size()) ? tiles_[static_cast<size_t>(index)].name : std::wstring{};
    }
    int AutomationSelectedIndex() const noexcept override {
        for (size_t i = 0; i < tiles_.size(); ++i)
            if (!tiles_[i].placeholder && tiles_[i].key == selected_) return static_cast<int>(i);
        return -1;
    }
    bool AutomationSelectIndex(int index) override {
        if (index < 0 || index >= static_cast<int>(tiles_.size())) return false;
        Activate(index);
        return true;
    }

private:
    bool dark_;
    std::vector<Tile> tiles_;
    std::string selected_;
    int hover_{-1}, pressed_{-1}, focus_{0};

    float TileW() const { return (absolute_.w - kGap * (kColumns - 1)) / kColumns; }
    // 悬停轻轻浮起 2px（Prepare 与 Draw 共用，圆角裁剪才对得上）。
    Rect LiftedRect(int i) const {
        Rect r = TileRect(i);
        r.y -= 2.0f * tiles_[static_cast<size_t>(i)].hover;
        return r;
    }
    Rect TileRect(int i) const {
        const float tw = TileW(), th = tw * kAspect;
        const int col = i % kColumns, row = i / kColumns;
        return {absolute_.x + col * (tw + kGap), absolute_.y + 4.0f + row * (th + kLabelH + kRowGap), tw, th};
    }
    Rect LabelRect(int i) const {
        const Rect r = TileRect(i);
        return {r.x - 4, r.Bottom() + 3, r.w + 8, kLabelH - 4};
    }
    Color LabelColor(int i) const {
        const auto& t = tiles_[static_cast<size_t>(i)];
        const bool sel = !t.placeholder && t.key == selected_;
        if (dark_) return Color(1, 1, 1, sel ? 0.96f : 0.72f);
        return ui::Rgb(0x1d2733, sel ? 0.95f : 0.66f);
    }
    int HitTile(Point local) const {
        const Point at{absolute_.x + local.x, absolute_.y + local.y};
        for (size_t i = 0; i < tiles_.size(); ++i) {
            const Rect r = TileRect(static_cast<int>(i));
            if (at.x >= r.x && at.x < r.Right() && at.y >= r.y && at.y < r.Bottom() + kLabelH) return static_cast<int>(i);
        }
        return -1;
    }
    void Hover(int i) {
        if (i == hover_) return;
        hover_ = i;
        Animate();
    }
    void Activate(int i) {
        if (i < 0 || i >= static_cast<int>(tiles_.size())) return;
        focus_ = i;
        if (tiles_[static_cast<size_t>(i)].placeholder) { if (browse) browse(); return; }
        if (chosen) chosen(tiles_[static_cast<size_t>(i)].key);
    }
};

// 内置图的缩略图只解一次（6 张 1376×768 JPG）。
const std::vector<Bitmap>& BuiltinThumbs() {
    static const std::vector<Bitmap> thumbs = [] {
        std::vector<Bitmap> out;
        for (const auto& b : bg::Builtins()) {
            const auto bytes = bg::BuiltinBytes(b);
            out.push_back(bytes ? bg::Thumbnail(std::span<const uint8_t>(*bytes), kThumbW, kThumbH) : Bitmap{});
        }
        return out;
    }();
    return thumbs;
}

std::vector<Tile> MakeTiles(const std::string& custom) {
    std::vector<Tile> tiles;
    Tile live;
    live.name = L"动态树苗";
    live.live = true;
    tiles.push_back(std::move(live));
    const auto builtins = bg::Builtins();
    const auto& thumbs = BuiltinThumbs();
    for (size_t i = 0; i < builtins.size(); ++i) {
        Tile t;
        t.key = bg::KeyOf(builtins[i]);
        t.name = builtins[i].name;
        t.pixels = thumbs[i];
        tiles.push_back(std::move(t));
    }
    Tile mine;
    if (!custom.empty()) {
        mine.key = custom;
        mine.name = bg::DisplayName(custom);
        mine.pixels = bg::Thumbnail(bg::PathOf(custom), kThumbW, kThumbH);
    }
    if (custom.empty() || mine.pixels.bgra.empty()) {
        mine = {};
        mine.name = L"本机图片…";
        mine.placeholder = true;
    }
    tiles.push_back(std::move(mine));
    return tiles;
}
}  // namespace

// 界面背景：previewBackground_（选择器预览中）优先，否则用设置。图片读不到时回退动态树苗。
void Application::ApplyBackdrop() {
    if (!glassHost_ || presenting_) return;
    const std::string& key = previewBackground_ ? *previewBackground_ : settings_.background;
    std::string applied;
    if (const auto* b = bg::FindBuiltin(key)) {
        applied = key;
        if (applied != appliedBackdrop_) {
            if (auto bytes = bg::BuiltinBytes(*b)) {
                glassHost_->BackdropColor(ui::BaseColor(dark_));
                glassHost_->BackdropImageData(std::move(bytes));
                glassHost_->BackdropPointer(false);
            } else applied.clear();
        }
    } else if (!key.empty()) {
        const auto file = bg::PathOf(key);
        std::error_code ec;
        if (fs::is_regular_file(file, ec)) {
            applied = key;
            if (applied != appliedBackdrop_) {
                glassHost_->BackdropColor(ui::BaseColor(dark_));
                glassHost_->BackdropImage(file.wstring());
                glassHost_->BackdropPointer(false);
            }
        } else if (!backdropWarned_) {
            backdropWarned_ = true;
            if (status_) status_->Text(L"找不到背景图片“" + file.filename().wstring() + L"”，已改用动态树苗");
        }
    }
    if (applied.empty()) {
        applied = dark_ ? "~saplings-dark" : "~saplings-light";
        if (applied != appliedBackdrop_) {
            glassHost_->BackdropShader(ui::Backdrop(dark_));
            glassHost_->BackdropPointer(true);
        }
    }
    appliedBackdrop_ = applied;
    // 明暗面纱：图片与界面明暗不配时（浅色界面 + 暗图 / 深色界面 + 亮图）叠一层，保证直接落在背景上的
    // 标题栏、侧轨文字有对比。目标：浅色界面背景亮度 ≥ .66，深色 ≤ .36；面纱最多 55%。
    lg::Color veil{0, 0, 0, 0};
    if (applied[0] != '~') {
        const float lum = bg::Luminance(applied);
        if (lum >= 0.0f) {
            if (dark_ && lum > 0.36f) veil = lg::Color{0.03f, 0.04f, 0.06f, std::min(0.55f, 1.0f - 0.36f / lum)};
            else if (!dark_ && lum < 0.66f) veil = lg::Color{1.0f, 1.0f, 1.0f, std::min(0.55f, (0.66f - lum) / (1.0f - lum))};
        }
    }
    glassHost_->BackdropVeil(veil);
}

void Application::ShowBackgroundPicker() {
    if (DialogActive() || presenting_) return;
    struct State {
        BackgroundGrid* grid{};
        ui::Check* match{};
        std::string original, current, custom;
        int originalTheme{};
        bool originalMatch{};
    };
    auto st = std::make_shared<State>();
    st->original = st->current = settings_.background;
    st->originalTheme = settings_.theme;
    st->originalMatch = settings_.backgroundMatch;
    if (!st->original.empty() && !bg::FindBuiltin(st->original)) st->custom = st->original;

    // 预览：换背景；勾了“明暗跟随图片”时，图片（内置或本机）按自身亮度切界面明暗，动态树苗回到原来的明暗。
    auto preview = [this, st](const std::string& key) {
        st->current = key;
        previewBackground_ = key;
        const float lum = key.empty() ? -1.0f : bg::Luminance(key);
        settings_.theme = lum >= 0.0f && st->match && st->match->Checked() ? (lum < bg::kDarkBelow ? 2 : 1) : st->originalTheme;
        ApplyTheme();
        if (st->grid) { st->grid->Selected(key); st->grid->Dark(dark_); }
        status_->Text(L"预览背景：" + bg::DisplayName(key));
    };
    auto adopt = [this, st, preview](const fs::path& file) {
        if (!bg::IsImageFile(file)) {
            status_->Text(L"无法读取这张图片：" + file.filename().wstring());
            return;
        }
        st->custom = bg::KeyOf(file);
        if (st->grid) st->grid->Tiles(MakeTiles(st->custom));
        preview(st->custom);
    };
    auto browse = [this, adopt] {
        auto files = Pick(false, bg::kImageFilter);
        if (!files.empty()) adopt(files.front());
    };

    DialogSpec dialog;
    dialog.title = L"界面背景";
    dialog.message = L"点一下立即预览：四周的玻璃会折射新的背景。也可以把图片拖到缩略图上。";
    dialog.size = DialogSize::Wide;
    dialog.default_button = DialogCommand::Primary;
    dialog.content = [this, st, preview, adopt, browse](Panel& panel) {
        auto& grid = panel.Add<BackgroundGrid>(dark_);
        st->grid = &grid;
        grid.Tiles(MakeTiles(st->custom));
        grid.Selected(st->current);
        grid.chosen = preview;
        grid.browse = browse;
        grid.dropped = adopt;
        auto& row = panel.Add<Row>();
        row.Spacing(12);
        row.AlignCross(CrossAlign::Center);
        auto& pick = row.Add<ui::PdfButton>(L"选择本机图片…", ButtonKind::Standard);
        pick.Glyph(glyph::kImage).Height(34);
        pick.OnClick(browse);
        st->match = &row.Add<ui::Check>(L"界面明暗跟随图片（暗图配深色、亮图配浅色）");
        st->match->Checked(st->originalMatch);
        st->match->OnToggled([st, preview](bool) { preview(st->current); });
    };
    dialog.primary = {L"使用", {}};
    dialog.close = {L"取消", {}};
    dialog.on_result = [this, st](DialogResult result) {
        previewBackground_.reset();
        if (result == DialogResult::Primary) {
            settings_.background = st->current;
            settings_.backgroundMatch = st->match ? st->match->Checked() : st->originalMatch;
            backdropWarned_ = false;
            ApplyTheme();
            SaveSettings();
            status_->Text(L"界面背景：" + bg::DisplayName(st->current));
        } else {
            settings_.theme = st->originalTheme;
            ApplyTheme();
            status_->Text(L"已取消更换背景");
        }
    };
    ShowDialog(std::move(dialog));
}

}  // namespace lpdf

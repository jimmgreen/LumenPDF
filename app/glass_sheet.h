// glass_sheet.h —— LumenPDF 的玻璃对话框（取代 LUMEN 的 window_.ShowDialog 卡片）。
//
// 为什么不用 LUMEN Dialog：它画在窗口覆盖层里、不在 lg::GlassHost 子树内，玻璃取不到背景，只能退回
// 一块深色平板（浅色主题下也是黑卡）。这里的 Sheet 是 GlassHost 里最上面一层：
//   · 遮罩：整页压暗（深色 42%、浅色 22%），淡入 0.2 s；点遮罩只关“无按钮”的对话框（与 LUMEN DefaultClose 一致）
//   · 卡片：一块升起的厚玻璃（圆角 28，磨砂比侧栏厚，压得住下面的界面），折射的是它下面真实的界面；
//           从 94% 弹起（ω16 ζ0.62，略冲过再落定），关上时缩到 97% 淡出，比来时快
//   · 布局：标题 17 semibold、正文次要色；内容区放调用方的控件（超出窗口高度时在卡片里滚动）；
//           页脚按钮靠右：关闭（安静钮）→ 次要（透光玻璃药丸）→ 主操作（强调蓝实色玻璃；删除 / 放弃类为红色）
// 语义照 LUMEN DialogSpec：primary / secondary / close 的 action 先执行再关闭，on_result 在关闭后投递；
//   Enter = 默认按钮（Auto：主操作，否则关闭），Esc = 取消按钮（Auto：关闭，否则次要；无按钮时直接关）。
// 销毁安全：按钮回调里关闭 / 再开对话框时，旧卡片只隐藏，等下一轮消息循环再删。
#pragma once
#include "glass_ui.h"
#include "dialog_spec.h"
#include <lg/TextBox.h>
#include <lg/Kit.h>
#include <cmath>

namespace lpdf::ui {

// 内容区：内容放得下时按内容高度，放不下时封顶并滚动（lg::Scroll 默认铺满可用高度）。
class FitScroll final : public lg::Scroll {
public:
    float max_h = 480.0f;
protected:
    lg::Size Measure(lg::Size available, const lg::Theme& theme) override {
        lg::Size s = lg::Scroll::Measure({available.w, std::numeric_limits<float>::infinity()}, theme);
        s.h = std::min(s.h, max_h);
        if (std::isfinite(available.h)) s.h = std::min(s.h, available.h);
        return s;
    }
    // 内容放得下（不需要滚动）时不裁切：玻璃输入框 / 多行框的投影要越过视口边（向下约 20、柔边更远），
    // 裁切会把它切成一条横直边——就是多行输入框下面那块“怪阴影”。需要滚动时照常裁切。
    bool ClipChildren() const noexcept override { return MaxScrollY() > 0.5f || MaxScrollX() > 0.5f; }
};

// 卡片：定宽的厚玻璃列。
class SheetCard final : public lg::Column {
public:
    float width = 460.0f;
    FitScroll* scroll = nullptr;
    bool awaiting_result = false;  // on_result 读完这张卡片里的输入后才能销毁
protected:
    lg::Size Measure(lg::Size available, const lg::Theme& theme) override {
        const float w = std::min(width, std::max(260.0f, available.w - 48.0f));
        const float h = std::isfinite(available.h) ? std::max(160.0f, available.h - 64.0f) : available.h;
        // 标题 + 正文 + 页脚约 190 DIP，其余给内容区。
        if (scroll && std::isfinite(h)) scroll->max_h = std::max(120.0f, h - 190.0f);
        lg::Size s = lg::Column::Measure({w, h}, theme);
        s.w = w;
        if (std::isfinite(h)) s.h = std::min(s.h, h);
        return s;
    }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const lg::Rect r = absolute_;
        const bool dark = lg::PageOf(*this, theme).dark;
        lg::DrawBoxShadow(p, r, 28.0f, 22.0f, 56.0f, lg::Color{0.0f, 0.0f, 0.0f, dark ? 0.34f : 0.14f});
        PaintPanelGlass(p, *this, r, 28.0f, theme, dark ? 0.80f : 0.90f, false);
        lg::Column::Draw(p, theme);
    }
    bool HitTransparent() const noexcept override { return false; }
};

class Sheet final : public lg::ZStack {
public:
    using Result = lpdf::DialogResult;
    using Command = lpdf::DialogCommand;

    Sheet() { Visible(false); }

    std::function<void(std::function<void()>)> post;   // 投递到下一轮消息循环（应用的 Dispatcher）
    std::function<void(bool)> open_changed;              // 打开 / 关上（应用据此禁用底下的界面、交还焦点）

    bool IsOpen() const noexcept { return open_; }
    void EnablePrimary(bool enable) { if (primary_) primary_->Enabled(enable); }
    lg::Panel* Content() const noexcept { return content_; }

    // width：自定义卡片宽（DIP），0 = 按 spec.size 取档（400 / 520 / 600，与 LUMEN 的档位相当）。
    void Open(lpdf::DialogSpec spec, float width = 0.0f) {
        if (card_) Retire(card_);
        spec_ = std::move(spec);
        open_ = true;
        const bool was_visible = Visible();
        Visible(true);
        auto& card = Add<SheetCard>();
        card_ = &card;
        card.width = width > 0.0f ? width
                     : spec_.size == lpdf::DialogSize::Compact ? 400.0f
                     : spec_.size == lpdf::DialogSize::Wide  ? 600.0f
                                                              : 520.0f;
        card.Padding(24.0f, 22.0f);
        card.Spacing(12.0f);
        if (!spec_.title.empty()) card.Add<TextLabel>(spec_.title, lg::TextRole::Subtitle).Wrap(true);   // 对话框标题 = Subtitle 16（页面级才用 Title 20）
        if (!spec_.message.empty()) card.Add<TextLabel>(spec_.message, lg::TextRole::Body).Secondary(true).Wrap(true);
        content_ = nullptr;
        if (spec_.content) {
            auto& scroll = card.Add<FitScroll>();
            card.scroll = &scroll;
            auto& body = scroll.Add<lg::Column>();
            body.Spacing(10.0f);
            body.Padding(2.0f, 4.0f);
            content_ = &body;
            spec_.content(body);
        }
        primary_ = secondary_ = close_ = nullptr;
        const bool any = !spec_.primary.label.empty() || !spec_.secondary.label.empty() || !spec_.close.label.empty();
        if (any) {
            auto& footer = card.Add<lg::Row>();
            footer.Spacing(10.0f);
            footer.AlignCross(lg::CrossAlign::Center);
            footer.Margin(0.0f, 4.0f);
            footer.Add<lg::Row>().Grow();
            auto button = [&](const std::wstring& label, lpdf::ButtonKind kind, Command cmd) -> PdfButton& {
                auto& b = footer.Add<PdfButton>(label, kind);
                b.Height(40.0f);
                b.AccessibleName(label);
                b.OnClick([this, cmd] { Later([this, cmd] { Invoke(cmd); }); });
                return b;
            };
            if (!spec_.close.label.empty()) close_ = &button(spec_.close.label, lpdf::ButtonKind::Standard, Command::Close);
            if (!spec_.secondary.label.empty()) secondary_ = &button(spec_.secondary.label, lpdf::ButtonKind::Standard, Command::Secondary);
            if (!spec_.primary.label.empty()) {
                const bool danger = Destructive(spec_.primary.label);
                primary_ = &button(spec_.primary.label, danger ? lpdf::ButtonKind::Danger : lpdf::ButtonKind::Primary, Command::Primary);
            }
        }
        // 入场：卡片从 94% 弹起，遮罩淡入（重开时从当前状态接着走）。
        if (!was_visible) { alpha_ = 0.0f; scale_ = 0.94f; scale_v_ = 0.0f; }
        target_ = 1.0f;
        Animate();
        Relayout();
        Invalidate();
        if (open_changed) open_changed(true);
    }

    // 执行按钮动作后关闭（Enter / Esc / 按钮）。
    void Invoke(Command command) {
        if (!open_) return;
        switch (command) {
        case Command::Primary:
            if (primary_ && !primary_->Enabled()) return;
            if (spec_.primary.action) spec_.primary.action();
            Dismiss(Result::Primary);
            break;
        case Command::Secondary:
            if (spec_.secondary.action) spec_.secondary.action();
            Dismiss(Result::Secondary);
            break;
        case Command::Close:
            if (spec_.close.action) spec_.close.action();
            Dismiss(Result::Close);
            break;
        case Command::None:
            Dismiss(Result::None);
            break;
        default:
            break;
        }
    }
    // 关闭（不执行按钮动作）；on_result 在下一轮消息循环收到结果。
    void Dismiss(Result result) {
        if (!open_) return;
        open_ = false;
        target_ = 0.0f;
        auto done = std::move(spec_.on_result);
        spec_ = {};
        auto* closing = card_;
        closing->awaiting_result = static_cast<bool>(done);
        if (MotionScale() <= 0.0f) Finish();
        else Animate();
        Invalidate();
        if (open_changed) open_changed(false);
        if (done) Later([this, closing, done = std::move(done), result] {
            done(result);
            closing->awaiting_result = false;
            // 关闭动画已结束（含系统禁用动画），或回调中已打开下一张卡片。
            if (card_ != closing) Remove(*closing);
        });
    }
    void Cancel() { Invoke(ResolvedCancel()); }
    bool Accept() {
        const Command c = ResolvedDefault();
        if (c == Command::None || c == Command::Auto) return false;
        Invoke(c);
        return true;
    }
    // 打开后把焦点交给第一个输入框，否则交给主按钮。
    void FocusFirst() {
        if (!open_ || !card_) return;
        if (lg::Control* c = FirstInput(card_)) { c->Focus(); return; }
        if (primary_) primary_->Focus();
        else if (close_) close_->Focus();
    }

protected:
    lg::Size Measure(lg::Size available, const lg::Theme& theme) override {
        lg::ZStack::Measure(available, theme);
        return {std::isfinite(available.w) ? available.w : 0.0f, std::isfinite(available.h) ? available.h : 0.0f};
    }
    void Draw(lg::Painter& p, const lg::Theme& theme) override {
        const bool dark = lg::PageOf(*this, theme).dark;
        p.FillRect(absolute_, lg::Color{0.02f, 0.03f, 0.08f, alpha_ * (dark ? 0.42f : 0.22f)});
        lg::ZStack::Draw(p, theme);
    }
    void PushChildDraw(lg::Painter& p) const override {
        const lg::Point c{absolute_.x + absolute_.w * 0.5f, absolute_.y + absolute_.h * 0.5f};
        p.PushOpacity(std::clamp(alpha_, 0.0f, 1.0f));
        p.PushScale(c, scale_, scale_);
    }
    void PopChildDraw(lg::Painter& p) const override {
        p.PopTransform();
        p.PopOpacity();
    }
    bool HitTransparent() const noexcept override { return !open_; }
    void OnMouseDown(lg::Point, uint32_t) override {
        // 点遮罩：只有无按钮的对话框会关（有表单的对话框不因误点丢失输入）。
        if (open_ && !primary_ && !secondary_ && !close_ && spec_.cancel_button != Command::None) Dismiss(Result::None);
    }
    bool OnAnimate(float dt) override {
        dt = std::min(dt, 1.0f / 30.0f);
        bool moving = false;
        if (target_ > 0.5f) {
            moving |= lg::kit::EaseTo(alpha_, 1.0f, dt, 14.0f);
            // 弹簧 ω16 ζ0.62：略冲过 1 再落定。
            const float w = 16.0f, z = 0.62f;
            const float a = -w * w * (scale_ - 1.0f) - 2.0f * z * w * scale_v_;
            scale_v_ += a * dt;
            scale_ += scale_v_ * dt;
            if (std::abs(scale_ - 1.0f) > 0.0005f || std::abs(scale_v_) > 0.002f) moving = true;
            else { scale_ = 1.0f; scale_v_ = 0.0f; }
        } else {
            moving |= lg::kit::EaseTo(alpha_, 0.0f, dt, 22.0f);
            moving |= lg::kit::EaseTo(scale_, 0.97f, dt, 22.0f);
            if (alpha_ < 0.01f) { Finish(); moving = false; }
        }
        Invalidate();
        return moving;
    }

private:
    static bool Destructive(std::wstring_view label) {
        for (const wchar_t* w : {L"删除", L"放弃", L"不保存", L"覆盖", L"清除", L"移除"})
            if (label.find(w) != std::wstring_view::npos) return true;
        return false;
    }
    static lg::Control* FirstInput(lg::Control* c) {
        if (dynamic_cast<lg::TextBox*>(c) && c->Visible() && c->Enabled()) return c;
        if (auto* panel = dynamic_cast<lg::Panel*>(c)) {
            for (size_t i = 0; i < panel->ChildCount(); ++i)
                if (lg::Control* hit = FirstInput(panel->ChildAt(i))) return hit;
        }
        return nullptr;
    }
    Command ResolvedDefault() const noexcept {
        if (spec_.default_button != Command::Auto) return spec_.default_button;
        if (primary_) return Command::Primary;
        if (close_) return Command::Close;
        return Command::None;
    }
    Command ResolvedCancel() const noexcept {
        if (spec_.cancel_button != Command::Auto) return spec_.cancel_button;
        if (close_) return Command::Close;
        if (secondary_) return Command::Secondary;
        if (!primary_) return Command::None;   // 无按钮：Esc 直接关
        return Command::Auto;                  // 只有主按钮：Esc 不做事（与 LUMEN 一致）
    }
    void Later(std::function<void()> fn) {
        if (post) post(std::move(fn));
        else fn();
    }
    // 旧卡片：先藏起来，下一轮消息循环再删（可能正处在它自己按钮的回调里）。
    void Retire(SheetCard* card) {
        card->Visible(false);
        if (card_ == card) card_ = nullptr;
        if (!card->awaiting_result) Later([this, card] { Remove(*card); });
    }
    void Finish() {
        alpha_ = 0.0f;
        if (open_) return;
        Visible(false);
        if (card_) Retire(card_);
        content_ = nullptr;
        primary_ = secondary_ = close_ = nullptr;
    }

    lpdf::DialogSpec spec_{};
    SheetCard* card_ = nullptr;
    lg::Panel* content_ = nullptr;
    PdfButton* primary_ = nullptr;
    PdfButton* secondary_ = nullptr;
    PdfButton* close_ = nullptr;
    bool open_ = false;
    float alpha_ = 0.0f, target_ = 0.0f;
    float scale_ = 1.0f, scale_v_ = 0.0f;
};

}  // namespace lpdf::ui

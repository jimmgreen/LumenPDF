// glass_menu.h —— LumenPDF 的玻璃菜单（取代 LUMEN 的原生弹出菜单窗口）。
//
// 整个界面包在一个 lg::ContextArea 里：菜单是在锚点处凝出的一滴玻璃，长成菜单卡（远边领先、近边跟着、
// 内容随后显出），关上时流回那一点。应用代码用 lpdf::Menu（menu_spec.h）组装菜单项（AddItem / Glyph / Shortcut /
// Checked / Radio / AddHeader / AddSeparator / 子菜单），这里转换成 lg 的菜单项后打开：
//   普通项 → 动作（图标 + 文字 + 右侧快捷键；“删除 / 移除”类为红色）
//   Checked → 勾选项，Radio → 单选项（同组互斥）；点了照旧关菜单并执行（与原来的菜单一致）
//   AddHeader → 分组小标题；子菜单 → 从那一行流出的子卡
// 菜单太长、窗口放不下时，按分组标题折叠成子菜单（“视图 ▸”“导出 ▸”……），一级菜单不超出窗口。
// 动作在下一轮消息循环执行（菜单先开始收回，动作里再开对话框 / 菜单也安全）。
#pragma once
#include "glass_ui.h"
#include "menu_spec.h"
#include <map>

namespace lpdf::ui {

// 读写 lg::Popup 的菜单项（受保护成员；经派生类取成员指针是合法的访问方式）。
struct PopupAccess : lg::ContextMenu {
    static std::vector<lg::PopupItem>& Items(lg::Popup& p) { return p.*(&PopupAccess::items_); }
    static void Changed(lg::Popup& p) { (p.*(&PopupAccess::ItemsChanged))(); }
};

class MenuHost {
public:
    void Attach(lg::ContextArea& area, std::function<void(std::function<void()>)> post) {
        area_ = &area;
        post_ = std::move(post);
        // 只开程序要求的菜单：没有处理右键的空白处不弹空菜单。
        area.OnOpening([this](lg::Point) { return allow_; });
    }
    bool IsOpen() const noexcept { return area_ && area_->Menu().IsOpen(); }
    void Close() {
        if (IsOpen()) area_->Menu().Close();
    }
    // 在窗口坐标（DIP）处打开。
    bool Open(const lpdf::Menu& menu, lg::Point window_dip) {
        if (!area_ || menu.Empty()) return false;
        const lg::Rect a = area_->AbsoluteBounds();
        const float fit = std::max(200.0f, a.h - 48.0f);
        groups_.clear();
        std::vector<lg::PopupItem> items =
            Height(menu.Items()) > fit ? Fold(menu.Items()) : Convert(menu.Items(), true);
        auto& m = area_->Menu();
        if (m.IsOpen()) m.Close();
        PopupAccess::Items(m) = std::move(items);
        PopupAccess::Changed(m);
        allow_ = true;
        area_->OpenAt({window_dip.x - a.x, window_dip.y - a.y});
        allow_ = false;
        return true;
    }
    // 锚在控件下方（左对齐，离 6 DIP；放不下时库会翻到上方）。
    bool Open(const lpdf::Menu& menu, const lg::Control& anchor) {
        const lg::Rect r = anchor.AbsoluteBounds();
        return Open(menu, lg::Point{r.x + 6.0f, r.Bottom() + 6.0f});
    }

private:
    static std::wstring Clean(std::wstring_view text) {
        // “压缩 PDF(&C)…” → “压缩 PDF…”：玻璃菜单不画访问键下划线。
        std::wstring out;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'(' && i + 3 < text.size() && text[i + 1] == L'&' && text[i + 3] == L')') {
                i += 3;
                continue;
            }
            if (text[i] == L'&') {
                if (i + 1 < text.size() && text[i + 1] == L'&') { out += L'&'; ++i; }
                continue;
            }
            out += text[i];
        }
        while (!out.empty() && out.back() == L' ') out.pop_back();
        return out;
    }
    static bool Destructive(std::wstring_view label) {
        return label.find(L"删除") != std::wstring_view::npos || label.find(L"移除") != std::wstring_view::npos;
    }
    // 折叠出来的分组行：按分组名配图标，与上面带图标的项文字对齐。
    static lg::Icon GroupIcon(std::wstring_view label) {
        struct Pair { const wchar_t* key; lg::Icon icon; };
        static const Pair pairs[] = {{L"视图", lg::Icon::Eye},          {L"显示", lg::Icon::Eye},
                                     {L"朗读", lg::Icon::VolumeHigh},   {L"工具", lg::Icon::Settings02},
                                     {L"导出", lg::Icon::FileExport},   {L"导入", lg::Icon::FileImport},
                                     {L"页面", lg::Icon::Files01},      {L"批注", lg::Icon::PenTool02},
                                     {L"系统", lg::Icon::ComputerSettings}, {L"帮助", lg::Icon::HelpCircle}};
        for (const auto& p : pairs)
            if (label.find(p.key) != std::wstring_view::npos) return p.icon;
        return lg::Icon::None;
    }
    static float Height(const std::vector<lpdf::MenuItem>& items) {
        float h = 12.0f;
        for (const auto& it : items) h += it.separator ? 9.0f : it.header ? 28.0f : 40.0f;
        return h;
    }
    // 动作：关菜单 → 下一轮执行。
    std::function<void()> Deferred(std::function<void()> action) {
        if (!action) return {};
        return [this, action = std::move(action)] {
            if (post_) post_(action);
            else action();
        };
    }
    lg::PopupItem One(const lpdf::MenuItem& src) {
        lg::PopupItem it;
        it.label = Clean(src.text);
        it.disabled = src.disabled;
        if (src.separator) { it.kind = lg::PopupItemKind::Separator; return it; }
        if (src.header) { it.kind = lg::PopupItemKind::Label; return it; }
        if (src.radio) {
            it.kind = lg::PopupItemKind::Radio;
            auto [pos, fresh] = groups_.try_emplace(src.radio_group, static_cast<int>(groups_.size()) + 1);
            it.group = pos->second;
            it.checked = src.checked;
        } else if (src.checkable) {
            it.kind = lg::PopupItemKind::Check;
            it.checked = src.checked;
        } else {
            it.kind = lg::PopupItemKind::Action;
            it.icon = LgIcon(src.glyph);
            it.shortcut = src.shortcut;
            it.destructive = Destructive(it.label);
        }
        if (it.kind == lg::PopupItemKind::Action) {
            it.on_select = Deferred(src.action);
        } else {
            // 勾选 / 单选：库默认不关菜单；这里照原来的菜单习惯——关上并执行。
            auto run = Deferred(src.action);
            it.on_check = [this, run](bool) {
                Close();
                if (run) run();
            };
        }
        return it;
    }
    static void Tidy(std::vector<lg::PopupItem>& v) {
        // 去掉开头 / 结尾 / 连续的分隔线，以及后面没有项的分组标题。
        std::vector<lg::PopupItem> out;
        for (auto& it : v) {
            if (it.kind == lg::PopupItemKind::Separator &&
                (out.empty() || out.back().kind == lg::PopupItemKind::Separator))
                continue;
            out.push_back(std::move(it));
        }
        while (!out.empty() && (out.back().kind == lg::PopupItemKind::Separator ||
                                out.back().kind == lg::PopupItemKind::Label))
            out.pop_back();
        v = std::move(out);
    }
    std::vector<lg::PopupItem> Convert(const std::vector<lpdf::MenuItem>& src, bool allow_sub) {
        std::vector<lg::PopupItem> out;
        for (const auto& s : src) {
            if (!s.children.empty()) {
                if (allow_sub) {
                    lg::PopupItem sub;
                    sub.kind = lg::PopupItemKind::Sub;
                    sub.label = Clean(s.text);
                    sub.icon = LgIcon(s.glyph);
                    sub.disabled = s.disabled;
                    sub.sub = Convert(s.children, false);
                    out.push_back(std::move(sub));
                } else {
                    // 子卡里不再套子卡：摊平成“小标题 + 项”。
                    lg::PopupItem label;
                    label.kind = lg::PopupItemKind::Label;
                    label.label = Clean(s.text);
                    out.push_back(std::move(label));
                    for (auto& c : Convert(s.children, false)) out.push_back(std::move(c));
                }
                continue;
            }
            out.push_back(One(s));
        }
        Tidy(out);
        return out;
    }
    // 太长的菜单：第一个分组标题之前的项留在一级，其余每个分组折成一个子菜单。
    std::vector<lg::PopupItem> Fold(const std::vector<lpdf::MenuItem>& src) {
        std::vector<lg::PopupItem> out;
        size_t i = 0;
        std::vector<lpdf::MenuItem> head;
        for (; i < src.size() && !src[i].header; ++i) head.push_back(src[i]);
        out = Convert(head, true);
        if (!out.empty()) {
            lg::PopupItem sep;
            sep.kind = lg::PopupItemKind::Separator;
            out.push_back(std::move(sep));
        }
        while (i < src.size()) {
            const lpdf::MenuItem& header = src[i++];
            std::vector<lpdf::MenuItem> group;
            for (; i < src.size() && !src[i].header; ++i) group.push_back(src[i]);
            lg::PopupItem sub;
            sub.kind = lg::PopupItemKind::Sub;
            sub.label = Clean(header.text);
            sub.icon = header.glyph.empty() ? GroupIcon(sub.label) : LgIcon(header.glyph);
            sub.sub = Convert(group, false);
            if (!sub.sub.empty()) out.push_back(std::move(sub));
        }
        Tidy(out);
        return out;
    }

    lg::ContextArea* area_ = nullptr;
    std::function<void(std::function<void()>)> post_;
    std::map<std::wstring, int> groups_;
    bool allow_ = false;
};

}  // namespace lpdf::ui

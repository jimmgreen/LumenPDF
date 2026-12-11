#pragma once
// menu_spec.h —— 菜单内容（只是数据）：应用代码用它组装菜单项，ui::MenuHost（glass_menu.h）转换成玻璃菜单打开。
// 接口沿用原来 lumen::Menu 的写法（AddItem / Glyph / Shortcut / Checked / Radio / AddHeader / AddSeparator / 子菜单），
// 调用点不用改；不再依赖 LUMEN 的菜单和它的原生弹出窗口。
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lpdf {

struct MenuItem {
    std::wstring text;
    std::wstring shortcut;
    std::wstring glyph;        // 图标键（glyphs.h / ui.h 的字形，映射到库图标）
    std::wstring radio_group;
    bool separator = false;
    bool header = false;       // 分组小标题，不可点
    bool disabled = false;
    bool checked = false;
    bool checkable = false;    // 勾选项
    bool radio = false;        // 单选项：同组互斥；radio_group 空则本层所有单选项一组
    std::function<void()> action;
    std::vector<MenuItem> children;   // 非空 = 子菜单

    MenuItem& Glyph(std::wstring_view value) { glyph = value; return *this; }
    MenuItem& Shortcut(std::wstring_view value) { shortcut = value; return *this; }
    MenuItem& Disabled(bool value = true) { disabled = value; return *this; }
    MenuItem& Checked(bool value = true) {
        checked = value;
        if (!radio) checkable = true;
        return *this;
    }
    MenuItem& Radio(bool value = true) {
        radio = value;
        if (value) checkable = false;
        return *this;
    }
    MenuItem& RadioGroup(std::wstring_view id) {
        radio_group = std::wstring(id);
        radio = true;
        checkable = false;
        return *this;
    }
    MenuItem& AddChild(std::wstring_view child_text, std::function<void()> child_action = {}) {
        MenuItem child;
        child.text = std::wstring(child_text);
        child.action = std::move(child_action);
        children.push_back(std::move(child));
        return children.back();
    }
    static MenuItem Sub(std::wstring_view text) {
        MenuItem item;
        item.text = std::wstring(text);
        return item;
    }
    static MenuItem Header(std::wstring_view text) {
        MenuItem item;
        item.text = std::wstring(text);
        item.header = true;
        return item;
    }
};

class Menu {
public:
    MenuItem& AddItem(std::wstring_view text, std::function<void()> action) {
        MenuItem item;
        item.text = std::wstring(text);
        item.action = std::move(action);
        return AddItem(std::move(item));
    }
    MenuItem& AddItem(MenuItem item) {
        items_.push_back(std::move(item));
        return items_.back();
    }
    MenuItem& AddSeparator() {
        MenuItem item;
        item.separator = true;
        return AddItem(std::move(item));
    }
    MenuItem& AddHeader(std::wstring_view text) { return AddItem(MenuItem::Header(text)); }
    void Clear() { items_.clear(); }
    bool Empty() const noexcept { return items_.empty(); }
    const std::vector<MenuItem>& Items() const noexcept { return items_; }

private:
    std::vector<MenuItem> items_;
};

}  // namespace lpdf

#pragma once
// 状态文字：原底部状态栏的那一行。v3 起状态栏不再常驻，文字改为在画布底部弹出 toast；
// 这里只在 Text() 被设置时通知应用层弹出提示（所有 status_->Text(...) 调用点无需改动）。
#include <lumen/Label.h>
#include <functional>
#include <string>
#include <string_view>
namespace lpdf::ui {
class StatusText final:public lumen::Label{
public:
    using lumen::Label::Label;
    // 文字被设置（即使与当前相同）时回调：同一提示重复出现（如再次按 V）也重新弹出。
    std::function<void()> changed;
    lumen::Label& Text(std::wstring_view value){
        lumen::Label::Text(value);
        if(changed)changed();
        return *this;
    }
    const std::wstring& Text()const{return lumen::Label::Text();}
    // 只更新文字、不弹出提示（恢复链接悬停前的文字等）。
    lumen::Label& Quiet(std::wstring_view value){lumen::Label::Text(value);return *this;}
};
}

#pragma once
#include "core/document.h"
#include <lg/Window.h>
#include <windows.h>
#include <array>
#include <functional>
#include <memory>
namespace lg { class Input; class GlassHost; }
namespace lpdf::ui { class PdfButton; class TextLabel; class ColorDrop; }
namespace lpdf {
class FontField;
// 浮在文字框旁的玻璃格式条（独立的无标题小窗口：焦点与页面上的内联编辑器分开）。
// 窗口里铺着与主窗口同一张流动背景，整条是一块磨砂玻璃；格式作用于整条批注，不做混排。
class TextFormatBar {
public:
    ~TextFormatBar();
    void Begin(HWND,const Annotation&,std::function<void(TextFormat,float)> changed,
        std::function<void(bool)> finish,std::function<void()> focus,std::function<void()> fit);
    void Place(lg::Rect,lg::Rect,float dpi);
    bool CommitFields();
    void Sync(const Annotation&);
    void Overflow(bool);
    void Toggle(wchar_t);
    void End();
    void Dark(bool);   // 跟随应用的浅色 / 深色
    HWND Handle()const{return window_?static_cast<HWND>(window_->NativeHandle()):nullptr;}
    lg::Window* View()const{return window_.get();}
private:
    void Build(HWND);
    void State();
    void Message(std::wstring,bool error=false);
    void Apply(TextFormat,bool returnFocus);
    void ReturnFocus();
    void ChooseColor();
    void Finish(bool);
    HWND owner_{};
    std::unique_ptr<lg::Window> window_;
    lg::GlassHost* host_{};
    FontField* family_{};
    lg::Input* sizeField_{};
    std::array<ui::PdfButton*,3> styles_{},align_{};
    ui::ColorDrop* color_{};
    ui::TextLabel* message_{};
    bool dark_{true};
    TextFormat format_;
    float size_{12};
    std::wstring sizeDisplay_;
    uint64_t session_{};
    bool active_{},syncing_{},committing_{},overflow_{},choosing_{},error_{};
    std::function<void(TextFormat,float)> changed_;
    std::function<void(bool)> finish_;
    std::function<void()> focus_,fit_;
};
}

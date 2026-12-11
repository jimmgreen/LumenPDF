#pragma once
#include "core/document.h"
#include <lg/TextBox.h>
#include <lg/Control.h>
#include <windows.h>
#include <functional>
namespace lpdf {
// A page-attached LUMEN TextBox: no RichEdit HWND, separate font renderer or
// opaque native window. Display, caret, selection and IME share TextLayout.
class InlineEditor {
public:
    InlineEditor()=default;
    ~InlineEditor();
    void Attach(lg::Panel& parent);
    void Begin(HWND owner,const Annotation&,std::function<void(bool)> finish);
    void Place(lg::Rect bounds,lg::Rect viewport,float scale,float dpi);
    void Style(float fontSize,const TextFormat&);
    void Opacity(float value);
    void CaretAt(lg::Point clientPoint,float dpi);
    lg::Size FittedSize(float maximumWidth)const;
    float RequiredHeight()const;
    void ScrollToTop();
    std::wstring Text()const;
    void End();
    void Focus();
    void UndoText();
    void RedoText();
    std::function<void()> save,changed;
    std::function<void(wchar_t)> format_shortcut;
    bool Active()const{return active_&&control_;}
    bool Composing()const{return control_&&control_->Composing();}
    lg::TextBox* View()const{return control_.Get();}
    int Lines()const;
private:
    class EditorControl;
    void ApplyFont();
    lg::WeakRef<lg::TextBox> control_;
    lg::WeakRef<lg::Panel> parent_;
    HWND owner_{};
    bool active_{};
    float fontSize_{12},scale_{1},opacity_{1};
    TextFormat format_;
    std::function<void(bool)> finish_;
};
}

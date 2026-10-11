#pragma once
#include <lumen/TabControl.h>
#include <algorithm>
#include <cmath>
namespace lpdf {
// Local extension: the dependency is read-only. Keep native overflow, keyboard and drag reorder.
class DocumentTabs final : public lumen::TabControl {
public:
    void Title(std::wstring_view id,std::wstring title){
        for(auto& item:items_)if(item.id==id){if(item.title!=title){item.title=std::move(title);RelayoutParent();Invalidate();}return;}
    }
protected:
    // v3：标签放进自绘标题栏，只占标签自身宽度，右侧空白仍是标题栏拖动区；放不下时走原生溢出菜单。
    lumen::Size Measure(lumen::Size available,const lumen::Theme& theme)override{
        const lumen::Size base=TabControl::Measure(available,theme);
        float width=2.0f;
        for(size_t i=0;i<items_.size();++i)width+=TabWidth(i,theme);
        if(std::isfinite(available.w))width=std::min(width,std::max(0.0f,available.w));
        return {width,base.h};
    }
    // 浏览器式标签：选中标签画成与下方工作区同色的圆顶卡片并与之相连，不画下划线，
    // 与左侧模式栏（蓝色胶囊）、侧栏分段控件（白色滑块）在形态上明显区分。
    void Draw(lumen::Painter& p,const lumen::Theme& theme)override{
        const lumen::Color face=lumen::Color::Hex(0x0d0d0d),edge=lumen::Color::Hex(0x303030);
        const lumen::Rect strip{absolute_.x,absolute_.y,StripViewport(),absolute_.h};
        lumen::Rect tab{};
        if(drag_tab_<0&&selected_>=0&&static_cast<size_t>(selected_)<items_.size()){
            float x=absolute_.x-scroll_x_;
            for(int i=0;i<selected_;++i)x+=TabWidth(static_cast<size_t>(i),theme);
            tab={x+1,absolute_.y+5,TabWidth(static_cast<size_t>(selected_),theme)-2,absolute_.h+6};
            p.PushClip(strip);
            p.FillRoundedRect(tab,9,edge);
            p.FillRoundedRect({tab.x+1,tab.y+1,tab.w-2,tab.h},8,face);
            p.PopClip();
        }
        TabControl::Draw(p,theme);
        // 盖掉基类的滑动指示条（含辉光）与底部分隔线；选中处与下方工作区连成一体。
        const float cover=6.0f,bottom=absolute_.y+absolute_.h-cover;
        p.FillRect({absolute_.x,bottom,StripViewport(),cover},theme.bg);
        if(tab.w>0){
            p.PushClip(strip);
            p.FillRect({tab.x,bottom,1,cover},edge);p.FillRect({tab.x+tab.w-1,bottom,1,cover},edge);
            p.FillRect({tab.x+1,bottom,tab.w-2,cover},face);
            p.PopClip();
        }
    }
};
}

namespace lpdf {
class DocumentSplit final : public lumen::Panel {
public:
    void LayoutMode(int mode){mode_=std::clamp(mode,0,2);dragging_=false;Relayout();}
    int LayoutMode()const{return mode_;}
    void Equalize(){ratio_=.5f;Relayout();}
protected:
    lumen::Size Measure(lumen::Size size,const lumen::Theme& theme)override{
        const float w=std::max(0.f,size.w),h=std::max(0.f,size.h);
        for(size_t i=0;i<ChildCount();++i)if(ChildVisible(i))MeasureChildAt(i,{mode_==1?(w-8)*.5f:w,mode_==2?(h-8)*.5f:h},theme);
        return {w,h};
    }
    void Arrange(const lumen::Rect& r)override{
        Control::Arrange(r);if(ChildCount()<2)return;
        const float extent=std::max(0.f,(mode_==1?r.w:r.h)-8),first=extent*ratio_;
        lumen::Rect a{0,0,r.w,r.h},b{};
        if(mode_==1){a.w=first;b={first+8,0,extent-first,r.h};}
        if(mode_==2){a.h=first;b={0,first+8,r.w,extent-first};}
        SetChildBounds(Child(0),a);ArrangeChildAt(0);
        if(mode_){SetChildBounds(Child(1),b);ArrangeChildAt(1);}
    }
    bool Divider(lumen::Point p)const{if(!mode_)return false;const float at=(mode_==1?absolute_.w:absolute_.h)-8;const float v=mode_==1?p.x:p.y;return v>=at*ratio_&&v<=at*ratio_+8;}
    lumen::CursorShape CursorAt(lumen::Point p)const override{return (dragging_||Divider(p))?(mode_==1?lumen::CursorShape::SizeWE:lumen::CursorShape::SizeNS):lumen::CursorShape::Arrow;}
    bool PrefersDragOverPan()const noexcept override{return true;}
    void OnMouseDown(lumen::Point p,uint32_t buttons)override{dragging_=(buttons&1)&&Divider(p);}
    void OnMouseMove(lumen::Point p,uint32_t)override{if(dragging_){const float extent=std::max(1.f,(mode_==1?absolute_.w:absolute_.h)-8);ratio_=std::clamp((mode_==1?p.x:p.y)/extent,.25f,.75f);Relayout();}}
    void OnMouseUp(lumen::Point,uint32_t)override{dragging_=false;}
private:
    int mode_{};float ratio_{.5f};bool dragging_{};
};
}
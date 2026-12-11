#pragma once
#include "core/conversion.h"
#include <algorithm>
#include <iterator>
#include <lg/Core.h>
#include <lg/Control.h>
#include <lg/Kit.h>
#include <functional>
#include <cmath>
#include <limits>
#include "glass_ui.h"
namespace lpdf::ui {
inline constexpr float GlowIntensity=.18f;
inline constexpr wchar_t Cursor[]=L"\uF101",Text[]=L"\uF102",Marker[]=L"\uF103",Rectangle[]=L"\uF104",
    Arrow[]=L"\uF105",Ink[]=L"\uF106",Fit[]=L"\uF107",Merge[]=L"\uF108",
    PdfFile[]=L"\uF109",WordFile[]=L"\uF10A",TextFile[]=L"\uF10B",Underline[]=L"\uF10C",StrikeOut[]=L"\uF10D",
    Ellipse[]=L"\uF10E",Line[]=L"\uF10F",Stamp[]=L"\uF110",Compress[]=L"\uF111",Split[]=L"\uF112",Watermark[]=L"\uF113",Hand[]=L"\uF114",Sign[]=L"\uF115",ExcelFile[]=L"\uF116",SlidesFile[]=L"\uF117",ZoomBox[]=L"\uF118";
inline std::wstring_view FileGlyph(InputFileKind kind){
    switch(kind){case InputFileKind::Pdf:return PdfFile;case InputFileKind::Word:return WordFile;
        case InputFileKind::Excel:return ExcelFile;case InputFileKind::PowerPoint:return SlidesFile;
        case InputFileKind::Text:return TextFile;case InputFileKind::Image:return glyph::kImage;default:return glyph::kFile;}
}
// 文件类型配色：PDF 红、Word 蓝、Excel 深绿、PPT 橙、文本浅灰、图片绿，与常见办公软件的习惯一致，列表里一眼可分。
inline uint32_t FileColor(InputFileKind kind){
    switch(kind){case InputFileKind::Pdf:return 0xf0564a;case InputFileKind::Word:return 0x4f8ff7;
        case InputFileKind::Excel:return 0x21a366;case InputFileKind::PowerPoint:return 0xf0883e;
        case InputFileKind::Text:return 0xc4c4c4;case InputFileKind::Image:return 0x3dbf7f;default:return 0x9a9a9a;}
}
// 带淡色底块的文件图标（合并列表、最近文件行共用）。
inline void DrawFileIcon(lg::Painter& p,InputFileKind kind,const lg::Rect& r,float tile,float glyph,bool dim=false){
    const float s=std::min({r.w,r.h,tile});
    const lg::Rect box{r.x+(r.w-s)/2,r.y+(r.h-s)/2,s,s};
    // PDF：直接画品牌文档图标（与资源管理器里一致），不再用淡色底块 + 线条字形。
    if(kind==InputFileKind::Pdf&&!dim&&!PdfIconImage().Empty()){PdfIconImage().Draw(p,box);return;}
    const uint32_t rgb=dim?0x6a6a6a:FileColor(kind);
    p.FillRoundedRect(box,s*.24f,lg::Color::Hex(rgb,.15f));
    p.StrokeRoundedRect(box.Inset(.5f,.5f),s*.24f,lg::Color::Hex(rgb,.28f),1);
    DrawGlyph(p,FileGlyph(kind),box,glyph+2,lg::Color::Hex(rgb));
}
inline std::wstring_view ToolGlyph(Tool tool){
    using namespace lpdf::glyph;
    switch(tool){
    case Tool::Select:return Cursor;case Tool::Text:return Text;case Tool::Note:return kChat;case Tool::Highlight:return Marker;
    case Tool::Rectangle:return Rectangle;case Tool::Arrow:return Arrow;case Tool::Ink:return Ink;case Tool::Image:return kImage;
    case Tool::Underline:return Underline;case Tool::StrikeOut:return StrikeOut;case Tool::Ellipse:return Ellipse;
    case Tool::Line:return Line;case Tool::Stamp:return Stamp;
    }
    return {};
}
inline const wchar_t* ToolName(Tool tool){
    static const wchar_t* names[]={L"选择",L"文字",L"便签",L"高亮",L"矩形",L"箭头",L"手绘",L"图片",L"下划线",L"删除线",L"椭圆",L"直线",L"印章"};
    static_assert(std::size(names)==ToolCount);
    return names[static_cast<size_t>(tool)];
}
inline std::wstring_view Glyph(std::wstring_view name){
    using namespace lpdf::glyph;
    if(name==L"阅读")return kFile;if(name==L"批注")return kEdit;if(name==L"页面"||name==L"缩略图")return kGrid;
    if(name==L"合并"||name==L"合并并导出")return Merge;
    if(name==L"打开"||name==L"打开文档")return kFolderOpen;
    if(name==L"新建"||name==L"添加文件"||name==L"插入空白页")return kAdd;
    if(name==L"另存为")return kSave;if(name==L"撤销")return kUndo;if(name==L"重做")return kRedo;
    if(name==L"−")return kRemove;if(name==L"＋")return kAdd;if(name==L"适合页面")return Fit;if(name==L"适合宽度")return kMaximize;if(name==L"手型")return Hand;
    if(name==L"复制本页")return kCopy;if(name==L"打印")return kPrint;if(name==L"页面配色")return kSun;if(name==L"查找")return kSearch;
    if(name==L"上一处")return kChevronUp;if(name==L"下一处")return kChevronDown;
    if(name==L"选择")return Cursor;if(name==L"文字")return Text;if(name==L"高亮")return Marker;
    if(name==L"矩形")return Rectangle;if(name==L"箭头")return Arrow;if(name==L"手绘")return Ink;
    if(name==L"下划线")return Underline;if(name==L"删除线")return StrikeOut;if(name==L"椭圆")return Ellipse;
    if(name==L"直线")return Line;if(name==L"印章")return Stamp;if(name==L"签名")return Sign;
    if(name==L"便签")return kChat;if(name==L"图片")return kImage;if(name==L"目录")return kBookmark;
    if(name==L"旋转 90°"||name==L"图片旋转 90°")return kRefresh;
    if(name==L"插入 PDF")return kFile;if(name==L"提取选中页")return kDownload;
    if(name==L"删除选中页"||name==L"删除批注"||name==L"移除")return kDelete;
    if(name==L"应用修改")return kCheckMark;if(name==L"上移")return kArrowUp;if(name==L"下移")return kArrowDown;
    if(name==L"生成预览")return kView;if(name==L"取消任务")return kClose;
    return {};
}
class DocumentArt final:public lg::Control{
protected:
    lg::Size Measure(lg::Size,const lg::Theme&)override{return {120,120};}
    void Draw(lg::Painter& p,const lg::Theme&)override{
        const float x=absolute_.x+(absolute_.w-120)/2,y=absolute_.y;
        p.FillRoundedRect({x+9,y+24,66,86},7,lg::Color::Hex(0x171717));
        p.StrokeRoundedRect({x+9,y+24,66,86},7,lg::Color::Hex(0x353535),1);
        p.FillRoundedRect({x+36,y+9,70,90},7,lg::Color::Hex(0x202020));
        p.StrokeRoundedRect({x+36,y+9,70,90},7,lg::Color::Hex(0x737373),1);
        p.DrawLine({x+52,y+37},{x+89,y+37},lg::Color::Hex(0xe6e6e6),2);
        p.DrawLine({x+52,y+51},{x+89,y+51},lg::Color::Hex(0x8d8d8d),2);
        p.DrawLine({x+52,y+65},{x+78,y+65},lg::Color::Hex(0x8d8d8d),2);
        DrawGlyph(p,glyph::kAdd,{x+78,y+78,30,30},18,lg::Color::Hex(0xffffff));
    }
    bool HitTransparent()const noexcept override{return true;}
};
// ---- v3 界面：悬浮工具层与左侧模式栏（设计稿见 docs/ui-mockup/floating-tools.html）----
// 穿透容器：自身空白处不接收鼠标，点击 / 滚轮落到下面的画布或标题栏拖动区；子控件照常命中。
class PassRow final:public lg::Row{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
class PassColumn final:public lg::Column{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
class PassStack final:public lg::ZStack{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
// 按内容高度测量、但不超过可用高度的列（悬浮属性卡：内容少时贴合，内容多时内部 ScrollViewer 滚动）。
class ClampColumn:public lg::Column{
protected:
    lg::Size Measure(lg::Size available,const lg::Theme& theme)override{
        lg::Size size=Column::Measure({available.w,std::numeric_limits<float>::infinity()},theme);
        if(std::isfinite(available.h))size.h=std::min(size.h,available.h);
        return size;
    }
};
// 悬浮卡片里的细分隔线（横向用于竖排工具坞，竖向用于横排视图条）。
class DockSeparator final:public lg::Control{
public:
    explicit DockSeparator(bool vertical=false):vertical_(vertical){}
    // 工具坞吸附到顶部 / 底部时改为横排，分隔线随之改成竖线。
    void Vertical(bool value){if(vertical_==value)return;vertical_=value;RelayoutParent();Invalidate();}
protected:
    lg::Size Measure(lg::Size,const lg::Theme&)override{return vertical_?lg::Size{9,22}:lg::Size{30,9};}
    void Draw(lg::Painter& p,const lg::Theme& theme)override{
        auto color=lg::PageOf(*this,theme).foreground;color.a=.12f;
        if(vertical_)p.FillRect({absolute_.x+4,absolute_.y+3,1,absolute_.h-6},color);
        else p.FillRect({absolute_.x+5,absolute_.y+4,absolute_.w-10,1},color);
    }
    bool HitTransparent()const noexcept override{return true;}
private:
    bool vertical_;
};
// 悬浮卡片统一外观：液态玻璃（Glass<…> 面板，磨砂着色比卡片薄一些，背景的颜色透出来）；
// 仍是普通 LUMEN 面板时退回深色卡片。玻璃折射的是 GlassHost 的彩色背景，不是下方的 PDF 页面，所以白页上也有清楚的边界。
template<class P> P& Floating(P& panel,float radius=24){
    if constexpr(requires{panel.Coverage(0.5f);}){panel.Radius(radius);panel.Coverage(.78f);}  // 浮在页面上：白纸会透亮玻璃，磨砂要厚些才压得住白字
    else panel.Card(lg::Color::Hex(0x1f1f1f),lg::Color::Hex(0x3a3a3a),radius);
    return panel;
}
// 批注常用色（属性卡色板与工具坞颜色快捷点共用）。
inline constexpr uint32_t AnnotationColors[]{0xd33445u,0xf2a33cu,0xffd54au,0x36a56du,0x2864dcu,0x6d4fd3u};
// 工具坞拖动手柄：按住拖动，松开时吸附到最近的一边（左 / 右 / 顶 / 底）。坐标均为窗口 DIP。
// 拖动期间工具坞本身不重新布局，只由 DockLayer 平移绘制，松开后才改布局。
class DockGrip final:public lg::Control{
public:
    std::function<void(lg::Point)> drag_start,drag_move,drag_end;
    std::function<void()> drag_cancel;
    void Vertical(bool value){if(vertical_==value)return;vertical_=value;RelayoutParent();Invalidate();}
    bool Dragging()const noexcept{return moved_;}
protected:
    lg::Size Measure(lg::Size,const lg::Theme&)override{return vertical_?lg::Size{36,14}:lg::Size{14,36};}
    void Draw(lg::Painter& p,const lg::Theme& theme)override{
        // 2×3 小圆点；竖排工具坞横向排列，横排工具坞纵向排列。
        const float cx=absolute_.x+absolute_.w/2,cy=absolute_.y+absolute_.h/2;
        auto color=lg::PageOf(*this,theme).foreground;color.a=hover_||moved_?.62f:.30f;
        for(int i=-1;i<=1;++i)for(int j=0;j<2;++j){
            const float a=i*5.0f,b=j?2.5f:-2.5f;
            const float x=vertical_?cx+a:cx+b,y=vertical_?cy+b:cy+a;
            p.FillRoundedRect({x-1.2f,y-1.2f,2.4f,2.4f},1.2f,color);
        }
    }
    lg::CursorShape CursorAt(lg::Point)const override{return lg::CursorShape::SizeAll;}
    void OnMouseEnter()override{lg::Control::OnMouseEnter();hover_=true;Invalidate();}
    void OnMouseLeave()override{lg::Control::OnMouseLeave();hover_=false;Invalidate();}
    void OnMouseDown(lg::Point local,uint32_t buttons)override{
        if(!(buttons&1u))return;   // MK_LBUTTON：只响应左键
        pressed_=true;moved_=false;start_={absolute_.x+local.x,absolute_.y+local.y};
    }
    void OnMouseMove(lg::Point local,uint32_t buttons)override{
        if(!pressed_)return;
        if(!(buttons&1u)){Cancel();return;}   // 捕获丢失（如弹出对话框）后不再跟随
        const lg::Point at{absolute_.x+local.x,absolute_.y+local.y};
        if(!moved_){
            const float dx=at.x-start_.x,dy=at.y-start_.y;
            if(dx*dx+dy*dy<16)return;   // 4 DIP 以内视为单击，不开始拖动
            moved_=true;if(drag_start)drag_start(start_);
        }
        if(drag_move)drag_move(at);
    }
    void OnMouseUp(lg::Point local,uint32_t)override{
        if(!pressed_)return;
        pressed_=false;
        if(moved_){moved_=false;Invalidate();if(drag_end)drag_end({absolute_.x+local.x,absolute_.y+local.y});}
    }
    bool OnKey(uint32_t vk)override{if(vk==0x1B&&moved_){Cancel();return true;}return false;}   // Esc 取消拖动
private:
    void Cancel(){const bool was=moved_;pressed_=moved_=false;Invalidate();if(was&&drag_cancel)drag_cancel();}
    bool vertical_{true},hover_{},pressed_{},moved_{};
    lg::Point start_{};
};
// 工具坞所在的穿透层：方向 / 对齐决定工具坞停靠在哪一边；拖动时平移绘制工具坞并画出四个吸附区。
class DockLayer final:public lg::StackPanel{
public:
    enum Side{Left=0,Right=1,Top=2,Bottom=3};
    void BeginDrag(lg::Point at){dragging_=true;origin_=at;offset_={};hot_=SideAt(at);Invalidate();}
    void DragTo(lg::Point at){offset_={at.x-origin_.x,at.y-origin_.y};hot_=SideAt(at);Invalidate();}
    void EndDrag(){dragging_=false;offset_={};hot_=-1;Invalidate();}
    // 离指针最近的一边（与效果稿一致：比较到四边的距离）。
    int SideAt(lg::Point at)const{
        const float x=at.x-absolute_.x,y=at.y-absolute_.y;
        const float d[4]{x,absolute_.w-x,y,absolute_.h-y};
        int best=0;for(int i=1;i<4;++i)if(d[i]<d[best])best=i;
        return best;
    }
    void PushChildDraw(lg::Painter& p)const override{pushed_=dragging_;if(pushed_)p.PushTranslate(offset_.x,offset_.y);}
    void PopChildDraw(lg::Painter& p)const override{if(pushed_)p.PopTransform();pushed_=false;}
protected:
    bool HitTransparent()const noexcept override{return true;}
    void Draw(lg::Painter& p,const lg::Theme& theme)override{
        lg::StackPanel::Draw(p,theme);
        if(!dragging_)return;
        const auto& a=absolute_;
        const float sideH=std::max(0.0f,a.h-140),topW=std::max(0.0f,a.w-180);
        const lg::Rect zones[4]{{a.x+8,a.y+60,64,sideH},{a.Right()-72,a.y+60,64,sideH},{a.x+90,a.y+6,topW,60},{a.x+90,a.Bottom()-140,topW,60}};
        for(int i=0;i<4;++i){
            if(i==hot_){
                p.FillRoundedRect(zones[i],16,lg::Color::Hex(0x2f6fe4,.10f));
                p.StrokeRoundedRect(zones[i].Inset(1,1),15,lg::Color::Hex(0x5b8ff0,.75f),2);
            }else{auto c=lg::PageOf(*this,theme).foreground;c.a=.12f;p.StrokeRoundedRect(zones[i].Inset(.5f,.5f),16,c,1);}
        }
    }
private:
    bool dragging_{};int hot_{-1};
    mutable bool pushed_{};
    lg::Point origin_{},offset_{};
};
// 整体淡入淡出的穿透列（底部视图条闲置淡出、toast 提示）。透明度作用于全部子控件。
class FadeColumn final:public lg::Column{
public:
    void FadeTo(float target,float speed=12){
        target=std::clamp(target,0.0f,1.0f);speed_=speed;
        if(target_==target&&std::abs(alpha_-target)<.002f)return;
        target_=target;Animate();
    }
    void Snap(float value){alpha_=target_=std::clamp(value,0.0f,1.0f);Invalidate();}
    float Alpha()const noexcept{return alpha_;}
    float Target()const noexcept{return target_;}
    std::function<void()> settled;   // 到达目标透明度时回调（淡出完毕后隐藏内容，避免透明控件仍可点击）
    void PushChildDraw(lg::Painter& p)const override{p.PushOpacity(alpha_);}
    void PopChildDraw(lg::Painter& p)const override{p.PopOpacity();}
protected:
    bool HitTransparent()const noexcept override{return true;}
    bool OnAnimate(float dt)override{
        const bool base=lg::Column::OnAnimate(dt);
        const bool moving=lg::kit::EaseTo(alpha_,target_,dt,speed_);
        Invalidate();
        if(!moving){alpha_=target_;if(settled)settled();}
        return base||moving;
    }
private:
    float alpha_{1},target_{1},speed_{12};
};

}

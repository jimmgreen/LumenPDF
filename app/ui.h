#pragma once
#include <lumen/Button.h>
#include "core/conversion.h"
#include <algorithm>
#include <iterator>
#include <lumen/Painter.h>
#include <lumen/Icons.h>
#include <lumen/IconView.h>
#include <lumen/Panel.h>
#include <lumen/Animate.h>
#include <functional>
#include <cmath>
#include <limits>
namespace lpdf::ui {
inline constexpr float GlowIntensity=.18f;
inline constexpr wchar_t Cursor[]=L"\uF101",Text[]=L"\uF102",Marker[]=L"\uF103",Rectangle[]=L"\uF104",
    Arrow[]=L"\uF105",Ink[]=L"\uF106",Fit[]=L"\uF107",Merge[]=L"\uF108",
    PdfFile[]=L"\uF109",WordFile[]=L"\uF10A",TextFile[]=L"\uF10B",Underline[]=L"\uF10C",StrikeOut[]=L"\uF10D",
    Ellipse[]=L"\uF10E",Line[]=L"\uF10F",Stamp[]=L"\uF110",Compress[]=L"\uF111",Split[]=L"\uF112",Watermark[]=L"\uF113",Hand[]=L"\uF114",Sign[]=L"\uF115",ExcelFile[]=L"\uF116",SlidesFile[]=L"\uF117",ZoomBox[]=L"\uF118";
inline void RegisterIcons(){
    using lumen::icon::Register;
    Register(Cursor[0],"M48 28 L198 136 L126 148 L92 216 Z M126 148 L166 212",false,false);
    Register(Text[0],"M48 60 V40 H208 V60 M128 40 V216 M92 216 H164",false,false);
    Register(Marker[0],"M64 160 L152 40 L216 88 L128 208 Z M84 132 L152 180 M64 160 L44 204 L88 212 M36 232 H216",false,false);
    Register(Rectangle[0],"M48 56 H208 V200 H48 Z",false,false);
    Register(Arrow[0],"M48 208 L204 52 M112 52 H204 V144",false,false);
    Register(Ink[0],"M36 188 C60 76 96 60 104 96 C112 132 52 204 112 188 C140 180 140 124 156 140 C168 152 144 188 172 184 L220 168",false,false);
    Register(Fit[0],"M40 48 V208 M216 48 V208 M56 128 H200 M88 96 L56 128 L88 160 M168 96 L200 128 L168 160",false,false);
    Register(Merge[0],"M64 32 V80 C64 112 128 100 128 140 M192 32 V80 C192 112 128 100 128 140 V216 M88 180 L128 220 L168 180",false,false);
    Register(PdfFile[0],"M48 80 V24 H160 L208 72 V224 H48 V208 M160 24 V72 H208 M28 180 V116 H52 C82 116 82 148 52 148 H28 M100 180 V116 H116 C150 116 150 180 116 180 Z M170 180 V116 H210 M170 148 H202",false,false);
    Register(WordFile[0],"M48 24 H160 L208 72 V232 H48 Z M160 24 V72 H208 M72 112 L88 184 L124 124 L152 184 L176 112 M76 208 H176",false,false);
    Register(Underline[0],"M76 40 V120 C76 188 180 188 180 120 V40 M56 220 H200",false,false);
    Register(StrikeOut[0],"M180 64 C164 36 92 32 84 76 C76 120 176 116 180 168 C184 216 100 224 72 188 M40 128 H216",false,false);
    Register(Ellipse[0],"M128 52 C200 52 228 92 228 128 C228 164 200 204 128 204 C56 204 28 164 28 128 C28 92 56 52 128 52 Z",false,false);
    Register(Line[0],"M48 208 L208 48",false,false);
    Register(Stamp[0],"M100 128 V96 C100 76 88 72 88 52 C88 32 104 24 128 24 C152 24 168 32 168 52 C168 72 156 76 156 96 V128 M40 128 H216 V176 H40 Z M56 212 H200",false,false);
    Register(Compress[0],"M128 24 V100 M96 68 L128 100 L160 68 M128 232 V156 M96 188 L128 156 L160 188 M40 128 H216",false,false);
    Register(Split[0],"M48 32 H128 V224 H48 Z M160 32 H208 V224 H160 M144 32 V224",false,false);
    Register(Watermark[0],"M48 24 H160 L208 72 V232 H48 Z M160 24 V72 H208 M88 192 L168 104 M84 104 H116 M140 192 H172",false,false);
    Register(Hand[0],"M84 140 V64 C84 48 108 48 108 64 V124 M108 124 V48 C108 32 132 32 132 48 V124 M132 124 V56 C132 40 156 40 156 56 V128 M156 128 V80 C156 64 180 64 180 80 V160 C180 204 152 228 118 228 C88 228 72 214 58 192 L30 150 C22 136 40 124 54 136 L84 164",false,false);
    Register(Sign[0],"M28 168 C52 88 84 56 92 88 C100 120 60 176 92 164 C124 152 132 104 148 120 C160 132 152 164 176 152 L228 128 M28 212 H228",false,false);
    Register(ExcelFile[0],"M48 24 H160 L208 72 V232 H48 Z M160 24 V72 H208 M84 112 L164 200 M164 112 L84 200",false,false);
    Register(SlidesFile[0],"M48 24 H160 L208 72 V232 H48 Z M160 24 V72 H208 M96 204 V112 H136 C176 112 176 164 136 164 H96",false,false);
    Register(TextFile[0],"M48 24 H160 L208 72 V232 H48 Z M160 24 V72 H208 M80 112 H176 M80 144 H176 M80 176 H176 M80 208 H140",false,false);
    Register(ZoomBox[0],"M108 36 C148 36 180 68 180 108 C180 148 148 180 108 180 C68 180 36 148 36 108 C36 68 68 36 108 36 Z M160 160 L220 220 M80 108 H136 M108 80 V136",false,false);
}
inline std::wstring_view FileGlyph(InputFileKind kind){
    switch(kind){case InputFileKind::Pdf:return PdfFile;case InputFileKind::Word:return WordFile;
        case InputFileKind::Excel:return ExcelFile;case InputFileKind::PowerPoint:return SlidesFile;
        case InputFileKind::Text:return TextFile;case InputFileKind::Image:return lumen::icon::kImage;default:return lumen::icon::kFile;}
}
// 文件类型配色：PDF 红、Word 蓝、Excel 深绿、PPT 橙、文本浅灰、图片绿，与常见办公软件的习惯一致，列表里一眼可分。
inline uint32_t FileColor(InputFileKind kind){
    switch(kind){case InputFileKind::Pdf:return 0xf0564a;case InputFileKind::Word:return 0x4f8ff7;
        case InputFileKind::Excel:return 0x21a366;case InputFileKind::PowerPoint:return 0xf0883e;
        case InputFileKind::Text:return 0xc4c4c4;case InputFileKind::Image:return 0x3dbf7f;default:return 0x9a9a9a;}
}
// 带淡色底块的文件图标（合并列表、最近文件行共用）。
inline void DrawFileIcon(lumen::Painter& p,InputFileKind kind,const lumen::Rect& r,float tile,float glyph,bool dim=false){
    const float s=std::min({r.w,r.h,tile});
    const lumen::Rect box{r.x+(r.w-s)/2,r.y+(r.h-s)/2,s,s};
    const uint32_t rgb=dim?0x6a6a6a:FileColor(kind);
    p.FillRoundedRect(box,s*.24f,lumen::Color::Hex(rgb,.15f));
    p.StrokeRoundedRect(box.Inset(.5f,.5f),s*.24f,lumen::Color::Hex(rgb,.28f),1);
    p.DrawIcon(FileGlyph(kind),box,glyph,lumen::Color::Hex(rgb));
}
inline std::wstring_view ToolGlyph(Tool tool){
    using namespace lumen::icon;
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
    using namespace lumen::icon;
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
class ColorSwatch final:public lumen::Button{
public:
    explicit ColorSwatch(uint32_t rgb):Button(L"",lumen::ButtonKind::Subtle),rgb_(rgb){Height(30);MinSize({30,30});MaxSize({30,30});}
    void Active(bool value){active_=value;Invalidate();}
protected:
    void Draw(lumen::Painter& p,const lumen::Theme& t)override{
        Button::Draw(p,t);
        const lumen::Rect r{absolute_.x+(absolute_.w-18)/2,absolute_.y+(absolute_.h-18)/2,18,18};
        p.FillRoundedRect(r,9,lumen::Color::Hex(rgb_));
        if(active_)p.StrokeRoundedRect(r.Inset(-3,-3),12,lumen::Color::Hex(0xf0f0f0),1.5f);
    }
private:uint32_t rgb_;bool active_{};
};
class Tab final:public lumen::Button{
public:
    explicit Tab(std::wstring_view label):Button(label,lumen::ButtonKind::Subtle){}
    void Active(bool value){active_=value;Role(value?lumen::TextRole::CaptionStrong:lumen::TextRole::Caption);Invalidate();}
protected:
    void Draw(lumen::Painter& p,const lumen::Theme& t)override{
        Button::Draw(p,t);
        if(active_)p.FillRoundedRect({absolute_.x+12,absolute_.Bottom()-2,absolute_.w-24,2},1,lumen::Color::Hex(0xefefef));
    }
private:bool active_{};
};
class DocumentArt final:public lumen::Control{
protected:
    lumen::Size Measure(lumen::Size,const lumen::Theme&)override{return {120,120};}
    void Draw(lumen::Painter& p,const lumen::Theme&)override{
        const float x=absolute_.x+(absolute_.w-120)/2,y=absolute_.y;
        p.FillRoundedRect({x+9,y+24,66,86},7,lumen::Color::Hex(0x171717));
        p.StrokeRoundedRect({x+9,y+24,66,86},7,lumen::Color::Hex(0x353535),1);
        p.FillRoundedRect({x+36,y+9,70,90},7,lumen::Color::Hex(0x202020));
        p.StrokeRoundedRect({x+36,y+9,70,90},7,lumen::Color::Hex(0x737373),1);
        p.DrawLine({x+52,y+37},{x+89,y+37},lumen::Color::Hex(0xe6e6e6),2);
        p.DrawLine({x+52,y+51},{x+89,y+51},lumen::Color::Hex(0x8d8d8d),2);
        p.DrawLine({x+52,y+65},{x+78,y+65},lumen::Color::Hex(0x8d8d8d),2);
        p.DrawIcon(lumen::icon::kAdd,{x+78,y+78,30,30},18,lumen::Color::Hex(0xffffff));
    }
    bool HitTransparent()const noexcept override{return true;}
};
// ---- v3 界面：悬浮工具层与左侧模式栏（设计稿见 docs/ui-mockup/floating-tools.html）----
// 穿透容器：自身空白处不接收鼠标，点击 / 滚轮落到下面的画布或标题栏拖动区；子控件照常命中。
class PassRow final:public lumen::Row{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
class PassColumn final:public lumen::Column{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
class PassStack final:public lumen::ZStack{
protected:
    bool HitTransparent()const noexcept override{return true;}
};
// 按内容高度测量、但不超过可用高度的列（悬浮属性卡：内容少时贴合，内容多时内部 ScrollViewer 滚动）。
class ClampColumn final:public lumen::Column{
protected:
    lumen::Size Measure(lumen::Size available,const lumen::Theme& theme)override{
        lumen::Size size=Column::Measure({available.w,std::numeric_limits<float>::infinity()},theme);
        if(std::isfinite(available.h))size.h=std::min(size.h,available.h);
        return size;
    }
};
// 悬浮卡片里的细分隔线（横向用于竖排工具坞，竖向用于横排视图条）。
class DockSeparator final:public lumen::Control{
public:
    explicit DockSeparator(bool vertical=false):vertical_(vertical){}
    // 工具坞吸附到顶部 / 底部时改为横排，分隔线随之改成竖线。
    void Vertical(bool value){if(vertical_==value)return;vertical_=value;RelayoutParent();Invalidate();}
protected:
    lumen::Size Measure(lumen::Size,const lumen::Theme&)override{return vertical_?lumen::Size{9,22}:lumen::Size{30,9};}
    void Draw(lumen::Painter& p,const lumen::Theme&)override{
        const auto color=lumen::Color::Hex(0xffffff,.12f);
        if(vertical_)p.FillRect({absolute_.x+4,absolute_.y+3,1,absolute_.h-6},color);
        else p.FillRect({absolute_.x+5,absolute_.y+4,absolute_.w-10,1},color);
    }
    bool HitTransparent()const noexcept override{return true;}
private:
    bool vertical_;
};
// 悬浮卡片统一外观：深色不透明底 + 细描边，叠在白色页面上也有清楚的边界。
// 不用半透明：LUMEN 没有逐卡片背景模糊，半透明底会把页面白边透成一道亮条（效果稿的 glass 依赖 backdrop-filter）。
template<class P> P& Floating(P& panel,float radius=14){
    panel.Card(lumen::Color::Hex(0x1f1f1f),lumen::Color::Hex(0x3a3a3a),radius);
    return panel;
}
// 左侧模式栏条目：图标在上、文字在下；选中项用灰色胶囊 + 左缘指示条，与顶部标签（卡片式）和侧栏分段控件（白色滑块）形态区分。
class RailButton final:public lumen::Button{
public:
    explicit RailButton(std::wstring_view label):Button(label,lumen::ButtonKind::Subtle){}
    void Active(bool value){if(active_==value)return;active_=value;Invalidate();}
    bool Active()const noexcept{return active_;}
protected:
    lumen::Size Measure(lumen::Size,const lumen::Theme&)override{return {64,60};}
    void Draw(lumen::Painter& p,const lumen::Theme& theme)override{
        const bool enabled=Enabled();
        const float hover=enabled?glow_t_:0.0f;
        const lumen::Rect pill{absolute_.x+(absolute_.w-48)/2,absolute_.y+4,48,30};
        // 选中：中性灰胶囊 + 模式栏左缘白色指示条（与界面其余部分一样只用黑白灰，不再用蓝色）。
        if(active_){
            p.FillRoundedRect(pill,15,lumen::Color::Hex(0xffffff,.10f));
            p.FillRoundedRect({absolute_.x-4,pill.y+4,3,22},1.5f,lumen::Color::Hex(0xf2f2f2));
        }else if(hover>.01f)p.FillRoundedRect(pill,15,lumen::Color::Hex(0xffffff,.08f*hover));
        const uint32_t icon=!enabled?0x4a4a4a:active_?0xffffff:hover>.5f?0xe8e8e8:0x9c9c9c;
        p.DrawIcon(glyph_,pill,18,lumen::Color::Hex(icon));
        const uint32_t label=!enabled?0x4a4a4a:active_?0xffffff:hover>.5f?0xdedede:0x8e8e8e;
        p.DrawText(text_,{absolute_.x,absolute_.y+37,absolute_.w,18},active_?lumen::TextRole::CaptionStrong:lumen::TextRole::Caption,
            lumen::Color::Hex(label),lumen::Align::Center);
        if(FocusVisible())p.StrokeRoundedRect(pill.Inset(-2,-2),17,theme.accent,1.5f);
    }
private:
    bool active_{};
};
// 批注常用色（属性卡色板与工具坞颜色快捷点共用）。
inline constexpr uint32_t AnnotationColors[]{0xd33445u,0xf2a33cu,0xffd54au,0x36a56du,0x2864dcu,0x6d4fd3u};
// 工具坞拖动手柄：按住拖动，松开时吸附到最近的一边（左 / 右 / 顶 / 底）。坐标均为窗口 DIP。
// 拖动期间工具坞本身不重新布局，只由 DockLayer 平移绘制，松开后才改布局。
class DockGrip final:public lumen::Control{
public:
    std::function<void(lumen::Point)> drag_start,drag_move,drag_end;
    std::function<void()> drag_cancel;
    void Vertical(bool value){if(vertical_==value)return;vertical_=value;RelayoutParent();Invalidate();}
    bool Dragging()const noexcept{return moved_;}
protected:
    lumen::Size Measure(lumen::Size,const lumen::Theme&)override{return vertical_?lumen::Size{36,14}:lumen::Size{14,36};}
    void Draw(lumen::Painter& p,const lumen::Theme&)override{
        // 2×3 小圆点；竖排工具坞横向排列，横排工具坞纵向排列。
        const float cx=absolute_.x+absolute_.w/2,cy=absolute_.y+absolute_.h/2;
        const auto color=lumen::Color::Hex(0xffffff,hover_||moved_?.62f:.30f);
        for(int i=-1;i<=1;++i)for(int j=0;j<2;++j){
            const float a=i*5.0f,b=j?2.5f:-2.5f;
            const float x=vertical_?cx+a:cx+b,y=vertical_?cy+b:cy+a;
            p.FillRoundedRect({x-1.2f,y-1.2f,2.4f,2.4f},1.2f,color);
        }
    }
    lumen::CursorShape CursorAt(lumen::Point)const override{return lumen::CursorShape::SizeAll;}
    void OnMouseEnter()override{lumen::Control::OnMouseEnter();hover_=true;Invalidate();}
    void OnMouseLeave()override{lumen::Control::OnMouseLeave();hover_=false;Invalidate();}
    void OnMouseDown(lumen::Point local,uint32_t buttons)override{
        if(!(buttons&1u))return;   // MK_LBUTTON：只响应左键
        pressed_=true;moved_=false;start_={absolute_.x+local.x,absolute_.y+local.y};
    }
    void OnMouseMove(lumen::Point local,uint32_t buttons)override{
        if(!pressed_)return;
        if(!(buttons&1u)){Cancel();return;}   // 捕获丢失（如弹出对话框）后不再跟随
        const lumen::Point at{absolute_.x+local.x,absolute_.y+local.y};
        if(!moved_){
            const float dx=at.x-start_.x,dy=at.y-start_.y;
            if(dx*dx+dy*dy<16)return;   // 4 DIP 以内视为单击，不开始拖动
            moved_=true;if(drag_start)drag_start(start_);
        }
        if(drag_move)drag_move(at);
    }
    void OnMouseUp(lumen::Point local,uint32_t)override{
        if(!pressed_)return;
        pressed_=false;
        if(moved_){moved_=false;Invalidate();if(drag_end)drag_end({absolute_.x+local.x,absolute_.y+local.y});}
    }
    bool OnKey(uint32_t vk)override{if(vk==0x1B&&moved_){Cancel();return true;}return false;}   // Esc 取消拖动
private:
    void Cancel(){const bool was=moved_;pressed_=moved_=false;Invalidate();if(was&&drag_cancel)drag_cancel();}
    bool vertical_{true},hover_{},pressed_{},moved_{};
    lumen::Point start_{};
};
// 工具坞所在的穿透层：方向 / 对齐决定工具坞停靠在哪一边；拖动时平移绘制工具坞并画出四个吸附区。
class DockLayer final:public lumen::StackPanel{
public:
    enum Side{Left=0,Right=1,Top=2,Bottom=3};
    void BeginDrag(lumen::Point at){dragging_=true;origin_=at;offset_={};hot_=SideAt(at);Invalidate();}
    void DragTo(lumen::Point at){offset_={at.x-origin_.x,at.y-origin_.y};hot_=SideAt(at);Invalidate();}
    void EndDrag(){dragging_=false;offset_={};hot_=-1;Invalidate();}
    // 离指针最近的一边（与效果稿一致：比较到四边的距离）。
    int SideAt(lumen::Point at)const{
        const float x=at.x-absolute_.x,y=at.y-absolute_.y;
        const float d[4]{x,absolute_.w-x,y,absolute_.h-y};
        int best=0;for(int i=1;i<4;++i)if(d[i]<d[best])best=i;
        return best;
    }
    void PushChildDraw(lumen::Painter& p)const override{pushed_=dragging_;if(pushed_)p.PushTranslate(offset_.x,offset_.y);}
    void PopChildDraw(lumen::Painter& p)const override{if(pushed_)p.PopTransform();pushed_=false;}
protected:
    bool HitTransparent()const noexcept override{return true;}
    void Draw(lumen::Painter& p,const lumen::Theme& theme)override{
        lumen::StackPanel::Draw(p,theme);
        if(!dragging_)return;
        const auto& a=absolute_;
        const float sideH=std::max(0.0f,a.h-140),topW=std::max(0.0f,a.w-180);
        const lumen::Rect zones[4]{{a.x+8,a.y+60,64,sideH},{a.Right()-72,a.y+60,64,sideH},{a.x+90,a.y+6,topW,60},{a.x+90,a.Bottom()-140,topW,60}};
        for(int i=0;i<4;++i){
            if(i==hot_){
                p.FillRoundedRect(zones[i],16,lumen::Color::Hex(0x2f6fe4,.10f));
                p.StrokeRoundedRect(zones[i].Inset(1,1),15,lumen::Color::Hex(0x5b8ff0,.75f),2);
            }else p.StrokeRoundedRect(zones[i].Inset(.5f,.5f),16,lumen::Color::Hex(0xffffff,.10f),1);
        }
    }
private:
    bool dragging_{};int hot_{-1};
    mutable bool pushed_{};
    lumen::Point origin_{},offset_{};
};
// 整体淡入淡出的穿透列（底部视图条闲置淡出、toast 提示）。透明度作用于全部子控件。
class FadeColumn final:public lumen::Column{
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
    void PushChildDraw(lumen::Painter& p)const override{p.PushOpacity(alpha_);}
    void PopChildDraw(lumen::Painter& p)const override{p.PopOpacity();}
protected:
    bool HitTransparent()const noexcept override{return true;}
    bool OnAnimate(float dt)override{
        const bool base=lumen::Column::OnAnimate(dt);
        const bool moving=lumen::EaseTo(alpha_,target_,dt,speed_);
        Invalidate();
        if(!moving){alpha_=target_;if(settled)settled();}
        return base||moving;
    }
private:
    float alpha_{1},target_{1},speed_{12};
};
// 工具坞颜色快捷点：显示当前工具 / 选中批注的颜色，点击展开色板。
class ColorDot final:public lumen::Button{
public:
    ColorDot():Button(L"",lumen::ButtonKind::Subtle){Height(36);MinSize({36,36});MaxSize({36,36});}
    void Rgb(uint32_t rgb){if(rgb_==rgb)return;rgb_=rgb;Invalidate();}
    uint32_t Rgb()const noexcept{return rgb_;}
    void Open(bool value){if(open_==value)return;open_=value;Invalidate();}
protected:
    void Draw(lumen::Painter& p,const lumen::Theme& t)override{
        Button::Draw(p,t);
        const bool on=Enabled();
        const lumen::Rect r{absolute_.x+(absolute_.w-18)/2,absolute_.y+(absolute_.h-18)/2,18,18};
        p.FillRoundedRect(r,9,lumen::Color::Hex(rgb_,on?1.0f:.35f));
        p.StrokeRoundedRect(r.Inset(-2.5f,-2.5f),11.5f,lumen::Color::Hex(0xffffff,open_?.85f:on?.30f:.12f),open_?1.5f:1);
    }
private:
    uint32_t rgb_{0xd33445};bool open_{};
};
}

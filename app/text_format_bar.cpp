#include "text_format_bar.h"
#include "core/font_catalog.h"
#include "ui.h"
#include <lg/Core.h>
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace lpdf {
// 字体名输入：玻璃输入框 + 行内补全——打字时用最匹配的本机字体补全后半段（选中，可继续打字覆盖），
// ↑ ↓ 在匹配的字体之间轮换；输入法组字期间不补全。失焦回调交给格式条提交。
class FontField final:public lg::Input{
public:
    FontField():lg::Input(L"搜索本机字体",lg::InputSize::Small){
        StartIcon(lg::Icon::TextFont);Clearable(false);
        OnTextChanged([this](std::wstring_view text){Typed(text);});
    }
    void Fonts(std::vector<std::wstring> fonts){fonts_=std::move(fonts);}
    std::function<void(bool)> focus_changed;
protected:
    void OnFocusChanged(bool focused)override{lg::Input::OnFocusChanged(focused);if(!focused)last_.clear();if(focus_changed)focus_changed(focused);}
    bool OnKey(uint32_t vk)override{
        if((vk==VK_UP||vk==VK_DOWN)&&!Composing()&&!fonts_.empty()){Cycle(vk==VK_DOWN?1:-1);return true;}
        return lg::Input::OnKey(vk);
    }
private:
    static std::wstring Lower(std::wstring_view s){std::wstring o(s);for(auto& c:o)c=static_cast<wchar_t>(std::towlower(c));return o;}
    void Typed(std::wstring_view text){
        const std::wstring now(text);
        const bool grew=now.size()>last_.size()&&now.compare(0,last_.size(),last_)==0;
        last_=now;
        if(busy_||!grew||Composing()||now.empty()||SelectionEnd()!=now.size())return;
        const auto key=Lower(now);
        for(const auto& f:fonts_){
            if(f.size()<=now.size()||Lower(std::wstring_view(f).substr(0,now.size()))!=key)continue;
            busy_=true;Text(now+f.substr(now.size()));Select(now.size(),f.size());busy_=false;return;
        }
    }
    void Cycle(int step){
        // 以选区前的部分为前缀；没有前缀时在整张字体表里走。
        const std::wstring prefix=Lower(std::wstring_view(Text()).substr(0,std::min(SelectionStart(),Text().size())));
        std::vector<size_t> hits;
        for(size_t i=0;i<fonts_.size();++i)if(Lower(std::wstring_view(fonts_[i]).substr(0,std::min(prefix.size(),fonts_[i].size())))==prefix)hits.push_back(i);
        if(hits.empty())return;
        const auto cur=Lower(Text());size_t at=hits.size();
        for(size_t k=0;k<hits.size();++k)if(Lower(fonts_[hits[k]])==cur){at=k;break;}
        const size_t next=at==hits.size()?(step>0?0:hits.size()-1):(at+hits.size()+step)%hits.size();
        const auto& f=fonts_[hits[next]];
        busy_=true;Text(f);Select(std::min(prefix.size(),f.size()),f.size());last_=f;busy_=false;
    }
    std::vector<std::wstring> fonts_;
    std::wstring last_;
    bool busy_=false;
};
namespace {
constexpr float Height=164;
// 加粗 / 斜体 / 下划线 / 对齐：外观是安静玻璃钮（选中时一滴实色玻璃），对读屏是开关（UIA Toggle，报告开 / 关）。
class ToggleGlass final:public ui::PdfButton{
public:
    bool On()const noexcept{return Kind()==lpdf::ButtonKind::Primary;}
protected:
    uint32_t AutomationPatterns()const noexcept override{return lg::kPatternToggle;}
    int AutomationToggleState()const noexcept override{return On()?1:0;}
    bool AutomationToggle()override{if(!Enabled())return false;return AutomationInvoke();}
};
uint32_t Rgb(lg::Color c){
    const auto byte=[](float v){return static_cast<uint32_t>(std::lround(std::clamp(v,0.0f,1.0f)*255));};
    return byte(c.r)<<16|byte(c.g)<<8|byte(c.b);
}
bool ParseHex(std::wstring text,uint32_t& out){
    text.erase(std::remove_if(text.begin(),text.end(),[](wchar_t c){return c==L'#'||c==L' ';}),text.end());
    if(text.size()==3)text={text[0],text[0],text[1],text[1],text[2],text[2]};
    if(text.size()!=6)return false;
    for(auto c:text)if(!std::iswxdigit(c))return false;
    out=static_cast<uint32_t>(std::wcstoul(text.c_str(),nullptr,16));return true;
}
std::wstring Hex(uint32_t rgb){wchar_t b[8];swprintf(b,8,L"%06X",rgb&0xffffff);return b;}
// 一块铺着流动背景的玻璃底（格式条窗口与取色弹出层共用）：外层 GlassHost 给玻璃可折射的背景，里面一整块玻璃卡。
lg::GlassHost& GlassBase(lg::Panel& parent,bool dark){
    auto& host=parent.Add<lg::GlassHost>();host.Grow();host.Padding(0,0);host.Spacing(0);
    host.Scheme(dark?lg::Scheme::Dark:lg::Scheme::Light);host.BackdropShader(ui::Backdrop(dark));host.Material(lg::MaterialKind::Regular);
    lg::ThemeOverride compact{};compact.input_height=32;compact.button_height=32;host.Style(compact);
    return host;
}
}
TextFormatBar::~TextFormatBar()=default;
void TextFormatBar::Dark(bool dark){
    dark_=dark;if(!window_||!host_)return;
    window_->Root().Background(ui::BaseColor(dark));
    host_->Scheme(dark?lg::Scheme::Dark:lg::Scheme::Light);host_->BackdropShader(ui::Backdrop(dark));window_->Invalidate();
}
void TextFormatBar::Build(HWND owner){
    using namespace lg;
    WindowSpec spec;spec.title=L"文字格式 · 整条批注";spec.size={480,Height};spec.titleBar=false;
    spec.backdrop=Backdrop::None;spec.owner=owner;spec.matchDpiHwnd=owner;spec.cornerRadius=18;
    window_=std::make_unique<Window>(spec);window_->MinSize({320,Height});window_->GlowIntensity(ui::GlowIntensity);
    auto& root=window_->Root();root.Padding(0,0);root.Spacing(0);root.Background(ui::BaseColor(dark_));
    host_=&GlassBase(root,dark_);
    auto& card=host_->Add<ui::GlassColumn>();card.Radius(18).Grow();card.Padding(14,12);card.Spacing(8);
    host_->Add<lg::Tooltip>().Track(*window_);   // 本窗口的 .ToolTip 同样画成玻璃胶囊（尺寸 0，不占位）
    // 标题行：名称 · 作用范围 · 关闭
    auto& heading=card.Add<Row>();heading.MinSize({0,22}).MaxSize({100000,22});heading.AlignCross(CrossAlign::Center);heading.Spacing(8);
    heading.Add<ui::TextLabel>(L"文字格式",TextRole::CaptionStrong);
    heading.Add<ui::TextLabel>(L"整条批注",TextRole::Caption).Tone(lg::LabelTone::Secondary).Grow();
    auto& close=heading.Add<ui::PdfButton>();close.Icon(lg::Icon::KitClose,false);
    close.MinSize({28,22}).MaxSize({28,22}).AccessibleName(L"取消文字编辑").ToolTip(L"取消文字编辑 · Esc").OnClick([this]{Finish(false);});
    // 字体 + 字号：两颗玻璃输入框
    auto& fields=card.Add<Row>();fields.Spacing(8);fields.MinSize({0,32}).MaxSize({100000,32});fields.AlignCross(CrossAlign::Center);
    family_=&fields.Add<FontField>();family_->Fonts(InstalledFontFamilies());family_->Width(120).Grow();
    family_->AccessibleName(L"字体");family_->ToolTip(L"输入本机字体名称（自动补全，↑↓ 轮换）；字体将嵌入 PDF");
    family_->OnSubmit([this]{if(!syncing_&&CommitFields())ReturnFocus();});
    family_->focus_changed=[this](bool focused){if(!focused&&active_&&!syncing_){
        const auto session=session_;window_->Post([this,session]{
            if(active_&&session_==session&&!window_->PopupActive()&&!family_->HasFocus())CommitFields();
        });
    }};
    sizeField_=&fields.Add<lg::Input>(L"",lg::InputSize::Small);sizeField_->Number(6,96,.5,1).End(L"pt");sizeField_->Width(112);
    sizeField_->MinSize({112,32}).MaxSize({112,32});sizeField_->AccessibleName(L"字号");sizeField_->ToolTip(L"6–96 pt；可输入小数，↑↓ 每次调整 0.5 pt");
    sizeField_->OnValue([this](double){if(!syncing_)CommitFields();});
    sizeField_->OnSubmit([this]{if(CommitFields())ReturnFocus();});
    // 样式 / 对齐：安静玻璃钮，选中时常驻一滴实色玻璃；颜色是一颗着色玻璃珠
    auto& tools=card.Add<Row>();tools.MinSize({0,32}).MaxSize({100000,32});tools.Spacing(2);tools.AlignCross(CrossAlign::Center);
    const wchar_t* names[]={L"加粗",L"斜体",L"下划线"};
    const lg::Icon styleIcons[]={lg::Icon::TextBold,lg::Icon::TextItalic,lg::Icon::Underline};
    const wchar_t* tips[]={L"加粗 · Ctrl+B",L"斜体 · Ctrl+I",L"下划线 · Ctrl+U"};
    for(size_t i=0;i<3;++i){
        auto& button=tools.Add<ToggleGlass>();styles_[i]=&button;button.Icon(styleIcons[i],false);
        button.MinSize({32,32}).MaxSize({32,32}).AccessibleName(names[i]).ToolTip(tips[i]);
        button.OnClick([this,i]{if(!CommitFields()){State();return;}
            auto next=format_;if(i==0)next.bold=!next.bold;if(i==1)next.italic=!next.italic;if(i==2)next.underline=!next.underline;
            Apply(std::move(next),!styles_[i]->FocusVisible());});
    }
    tools.Add<lg::Divider>().Vertical(true).MinSize({1,18}).MaxSize({1,18}).Margin(6,0);
    const wchar_t* alignment[]={L"左对齐",L"居中",L"右对齐"};
    const lg::Icon alignIcons[]={lg::Icon::TextAlignLeft,lg::Icon::TextAlignCenter,lg::Icon::TextAlignRight};
    const wchar_t* alignTips[]={L"左对齐 · Ctrl+L",L"居中 · Ctrl+E",L"右对齐 · Ctrl+R"};
    for(size_t i=0;i<3;++i){
        auto& button=tools.Add<ToggleGlass>();align_[i]=&button;button.Icon(alignIcons[i],false);
        button.MinSize({32,32}).MaxSize({32,32}).AccessibleName(alignment[i]).ToolTip(alignTips[i]);
        button.OnClick([this,i]{if(!CommitFields()){State();return;}
            auto next=format_;next.alignment=static_cast<int>(i);Apply(std::move(next),!align_[i]->FocusVisible());});
    }
    tools.Add<lg::Divider>().Vertical(true).MinSize({1,18}).MaxSize({1,18}).Margin(6,0);
    // 当前文字颜色：一颗着色玻璃珠常年套着清透玻璃环（黑色文字在深色玻璃上也看得出是一颗可点的珠子）。
    color_=&tools.Add<ui::ColorDrop>(0x171717,34.0f);color_->Active(true);color_->AccessibleName(L"文字颜色");color_->ToolTip(L"文字颜色 · 色板与十六进制输入");
    color_->OnClick([this]{ChooseColor();});
    tools.Add<Panel>().Grow();
    auto& fit=tools.Add<ui::PdfButton>();fit.Icon(lg::Icon::ArrowVertical,false);
    fit.MinSize({32,32}).MaxSize({32,32}).AccessibleName(L"适合文字").ToolTip(L"调整高度以容纳全部文字，宽度不变");
    fit.OnClick([this,&fit]{if(CommitFields()){if(fit_)fit_();if(!fit.FocusVisible())ReturnFocus();}});
    // 底行：提示 / 错误 + 完成
    auto& footer=card.Add<Row>();footer.MinSize({0,28}).MaxSize({100000,28});footer.Spacing(8);footer.AlignCross(CrossAlign::Center);
    message_=&footer.Add<ui::TextLabel>(L"",TextRole::Caption);message_->Tone(lg::LabelTone::Secondary).Grow();
    footer.Add<ui::PdfButton>(L"完成",ButtonKind::Primary).MinSize({64,28}).MaxSize({64,28})
        .AccessibleName(L"完成文字编辑").ToolTip(L"完成文字编辑 · Ctrl+Enter").OnClick([this]{Finish(true);});
    window_->BindShortcut(L"Escape",[this]{Finish(false);});
    for(const auto key:{L'B',L'I',L'U',L'L',L'E',L'R'}){
        window_->BindShortcut(std::wstring(L"Ctrl+")+key,[this,key]{Toggle(key);});
    }
    window_->OnNativeMessage([this](uint32_t msg,std::uintptr_t w,std::intptr_t){
        if(msg==WM_KEYDOWN&&w==VK_RETURN&&(GetKeyState(VK_CONTROL)&0x8000)&&
            !window_->PopupActive()&&!family_->Composing()){
            const auto session=session_;window_->Post([this,session]{if(active_&&session_==session)Finish(true);});
        }
    });
    window_->OnClosing([this]{Finish(false);return false;});
}
void TextFormatBar::Begin(HWND owner,const Annotation& a,std::function<void(TextFormat,float)> changed,
    std::function<void(bool)> finish,std::function<void()> focus,std::function<void()> fit){
    owner_=owner;changed_=std::move(changed);finish_=std::move(finish);focus_=std::move(focus);fit_=std::move(fit);
    if(!window_)Build(owner);++session_;active_=true;overflow_=false;error_=false;Sync(a);Overflow(false);
}
void TextFormatBar::State(){
    if(!window_)return;
    using K=lpdf::ButtonKind;
    const bool on[]={format_.bold,format_.italic,format_.underline};
    for(size_t i=0;i<3;++i){styles_[i]->Kind(on[i]?K::Primary:K::Subtle);align_[i]->Kind(static_cast<int>(i)==format_.alignment?K::Primary:K::Subtle);}
    color_->Rgb(format_.color);
}
void TextFormatBar::Sync(const Annotation& a){
    format_=a.textFormat;size_=a.fontSize;if(!window_)return;syncing_=true;
    family_->Text(format_.family);sizeField_->Value(size_);sizeDisplay_=sizeField_->Text();State();syncing_=false;
}
bool TextFormatBar::CommitFields(){
    if(!active_||syncing_||committing_)return true;
    if(choosing_||family_->Composing()||sizeField_->Composing())return false;
    auto next=format_;next.family=family_->Text();double size=0;
    {const auto& t=sizeField_->Text();wchar_t* end=nullptr;size=std::wcstod(t.c_str(),&end);
     while(end&&*end==L' ')++end;if(t.empty()||!end||(*end&&std::wstring_view(end)!=L"pt"))size=0;}
    if(size<6||size>96){Message(L"字号请输入 6–96 pt；草稿已保留。",true);return false;}
    try{if(next.family!=format_.family)(void)ResolveSystemFont(next.family,next.bold,next.italic);}
    catch(...){Message(L"字体不可用或不允许嵌入；请重新选择。",true);return false;}
    // Display precision is not a document edit. Preserve imported fractional
    // point sizes until the user actually changes the NumberBox's text/value.
    const float effectiveSize=sizeField_->Text()==sizeDisplay_?size_:static_cast<float>(size);
    const bool changed=next!=format_||effectiveSize!=size_;
    format_=std::move(next);size_=effectiveSize;sizeDisplay_=sizeField_->Text();error_=false;committing_=true;
    // Commit the field's baseline too: subsequent Escape must not restore a stale family.
    State();Overflow(overflow_);
    if(changed&&changed_)changed_(format_,size_);committing_=false;return true;
}
void TextFormatBar::Message(std::wstring text,bool error){
    error_=error;if(!message_)return;message_->Text(text);message_->Tone(error?lg::LabelTone::Danger:lg::LabelTone::Secondary);message_->ToolTip(text);message_->AccessibleName(text);
}
void TextFormatBar::Overflow(bool value){
    overflow_=value;if(error_)return;
    Message(value?L"内容超出框 · 可点“适合文字”":L"Ctrl+Enter 完成 · Esc 取消");
}
void TextFormatBar::ReturnFocus(){
    const auto session=session_;window_->Post([this,session]{
        if(active_&&session_==session&&!choosing_&&!window_->PopupActive()){
            window_->ClearFocus();if(focus_)focus_();
        }
    });
}
void TextFormatBar::Apply(TextFormat next,bool returnFocus){
    try{if(next.family!=format_.family||next.bold!=format_.bold||next.italic!=format_.italic)
        (void)ResolveSystemFont(next.family,next.bold,next.italic);}
    catch(...){Message(L"此字体样式不允许嵌入；请换一个字体。",true);State();return;}
    const bool changed=next!=format_;format_=std::move(next);State();
    if(changed&&changed_)changed_(format_,size_);if(returnFocus)ReturnFocus();
}
void TextFormatBar::Toggle(wchar_t key){
    if(!active_||choosing_||!CommitFields())return;auto next=format_;
    if(key==L'B')next.bold=!next.bold;if(key==L'I')next.italic=!next.italic;if(key==L'U')next.underline=!next.underline;
    if(key==L'L')next.alignment=0;if(key==L'E')next.alignment=1;if(key==L'R')next.alignment=2;
    Apply(std::move(next),true);
}
void TextFormatBar::ChooseColor(){
    using namespace lg;
    if(!active_||choosing_||window_->PopupActive()||!CommitFields())return;
    const auto session=session_;const auto before=format_.color;bool accepted=false;
    // 弹出层越过格式条小窗口（色板比格式条高）。里面同样铺流动背景、整块玻璃：
    //   当前色（大颗着色玻璃珠）+ Hex 输入；12 颗色滴；取消 / 使用颜色。
    Column content;content.Spacing(0);content.Padding(0,0);
    auto& host=GlassBase(content,dark_);
    auto& card=host.Add<ui::GlassColumn>();card.Radius(18).Grow();card.Padding(14,14);card.Spacing(10);
    card.Add<ui::TextLabel>(L"文字颜色",TextRole::CaptionStrong);
    auto& top=card.Add<Row>();top.Spacing(10);top.AlignCross(CrossAlign::Center);top.MinSize({0,40}).MaxSize({100000,40});
    auto& current=top.Add<ui::ColorDrop>(before,40.0f);current.AccessibleName(L"当前颜色");
    auto& hex=top.Add<lg::Input>(L"RRGGBB",lg::InputSize::Small);hex.Start(L"#");hex.Clearable(false);hex.Width(120);hex.Grow();
    hex.AccessibleName(L"十六进制颜色");hex.Text(Hex(before));
    std::vector<ui::ColorDrop*> drops;
    const uint32_t colors[]={0x171717,0x64748b,0xffffff,0x2456a8,0x0ea5e9,0x14b8a6,0x24844b,0xeab308,0xf97316,0xd43c42,0xdb2777,0x7c3aed};
    const wchar_t* names[]={L"黑色",L"灰色",L"白色",L"蓝色",L"天蓝",L"青色",L"绿色",L"黄色",L"橙色",L"红色",L"玫红",L"紫色"};
    auto pick=[this,session,&current,&drops,&colors](uint32_t rgb){
        if(!active_||session_!=session)return;
        current.Rgb(rgb);for(size_t k=0;k<drops.size();++k)drops[k]->Active(colors[k]==rgb);
        auto next=format_;next.color=rgb;Apply(std::move(next),false);
    };
    for(int line=0;line<2;++line){
        auto& row=card.Add<Row>();row.Spacing(4);row.MinSize({0,34}).MaxSize({100000,34});
        for(int k=0;k<6;++k){const size_t i=static_cast<size_t>(line*6+k);const auto rgb=colors[i];
            auto& d=row.Add<ui::ColorSwatch>(rgb);d.MinSize({34,34}).MaxSize({34,34});d.AccessibleName(names[i]);d.ToolTip(names[i]);
            d.Active(rgb==before);drops.push_back(&d);
            d.OnClick([&hex,pick,rgb]{hex.Text(Hex(rgb));pick(rgb);});
        }
    }
    hex.OnTextChanged([pick](std::wstring_view text){uint32_t rgb=0;if(ParseHex(std::wstring(text),rgb))pick(rgb);});
    hex.OnSubmit([this,&hex,&accepted,pick]{uint32_t rgb=0;if(ParseHex(hex.Text(),rgb)){pick(rgb);accepted=true;window_->ClosePopup();}else hex.Shake();});
    auto& footer=card.Add<Row>();footer.Spacing(8);footer.AlignMain(MainAlign::End);footer.MinSize({0,32}).MaxSize({100000,32});
    footer.Add<ui::PdfButton>(L"取消",ButtonKind::Subtle).OnClick([this]{window_->ClosePopup();});
    footer.Add<ui::PdfButton>(L"使用颜色",ButtonKind::Primary).OnClick([this,&accepted]{accepted=true;window_->ClosePopup();});
    choosing_=true;
    window_->Post([weak=std::make_shared<WeakRef<lg::Input>>(&hex)]{if(auto* value=weak->Get()){value->Focus();value->Select(0,value->Text().size());}});
    window_->ShowPopup(content,color_,276);
    choosing_=false;
    if(!active_||session_!=session)return;
    if(!accepted){auto next=format_;next.color=before;Apply(std::move(next),false);}
    ReturnFocus();
}
void TextFormatBar::Finish(bool apply){
    if(!active_||choosing_)return;if(apply&&!CommitFields())return;
    const auto finish=finish_;if(finish)finish(apply);
}
void TextFormatBar::Place(lg::Rect box,lg::Rect viewport,float dpi){
    if(!active_||!window_)return;
    if(box.Bottom()<viewport.y||box.y>viewport.Bottom()||box.Right()<viewport.x||box.x>viewport.Right()){
        window_->Hide();return;
    }
    const float width=std::min(480.0f,std::max(320.0f,viewport.w-24));
    const float x=std::clamp(box.x-6,viewport.x+12,std::max(viewport.x+12,viewport.Right()-width-12));
    float y=box.y-Height-18;if(y<viewport.y+8)y=box.Bottom()+18;
    y=std::clamp(y,viewport.y+8,std::max(viewport.y+8,viewport.Bottom()-Height-8));
    POINT origin{};ClientToScreen(owner_,&origin);
    SetWindowPos(Handle(),HWND_TOP,origin.x+static_cast<int>(std::lround(x*dpi)),origin.y+static_cast<int>(std::lround(y*dpi)),
        static_cast<int>(std::lround(width*dpi)),static_cast<int>(std::lround(Height*dpi)),SWP_NOACTIVATE);
    if(!window_->Visible())window_->Show(false);
}
void TextFormatBar::End(){
    active_=false;++session_;if(window_){window_->ClosePopup();window_->ClearFocus();window_->Hide();}
}
}

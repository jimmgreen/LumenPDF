#include "recent_view.h"
#include "ui.h"
#include <lg/Kit.h>
#include "menu_spec.h"
#include <lg/Window.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
namespace lpdf {
namespace {
using lg::Color;using lg::TextRole;using lg::Align;
Color C(unsigned rgb,float alpha=1){return Color::Hex(rgb,alpha);}
// 外壳明暗下的墨色：文字 / 线 / 浅底都从页面前景色按透明度取，浅色与深色主题共用一套写法。
Color Ink(const lg::Control& owner,const lg::Theme& theme,float alpha){auto c=lg::PageOf(owner,theme).foreground;c.a=alpha;return c;}
bool DarkShell(const lg::Control& owner,const lg::Theme& theme){return lg::PageOf(owner,theme).dark;}
constexpr float kRow=58,kRowGap=2,kHeader=34,kCardH=228,kCardGap=16,kCardMin=190,kThumbH=150,kBar=10;
std::wstring Lower(std::wstring s){for(auto& c:s)c=static_cast<wchar_t>(std::towlower(c));return s;}
// 超宽文本截断：middle=true 保留首尾（路径），否则保留开头（文件名）。二分查找，测量次数 O(log n)。
std::wstring Elide(lg::Painter& p,const std::wstring& text,TextRole role,float width,bool middle){
    if(width<=8||text.empty())return {};
    if(p.MeasureText(text,role).w<=width)return text;
    auto make=[&](size_t keep){
        if(!middle)return text.substr(0,keep)+L"…";
        const size_t head=std::min<size_t>(keep/3,text.size()),tail=std::min(keep-head,text.size()-head);
        return text.substr(0,head)+L"…"+text.substr(text.size()-tail);
    };
    size_t lo=0,hi=text.size();
    while(lo<hi){const size_t mid=(lo+hi+1)/2;if(p.MeasureText(make(mid),role).w<=width)lo=mid;else hi=mid-1;}
    return make(lo);
}
}
std::wstring FormatBytes(uint64_t bytes){
    const wchar_t* units[]={L"B",L"KB",L"MB",L"GB"};double v=static_cast<double>(bytes);int u=0;
    while(v>=1024&&u<3){v/=1024;++u;}
    wchar_t b[32];if(u==0)swprintf_s(b,L"%llu B",static_cast<unsigned long long>(bytes));else swprintf_s(b,v<10?L"%.1f %s":L"%.0f %s",v,units[u]);
    return b;
}
RecentView::RecentView(){AccessibleName(L"最近打开的文件");}
void RecentView::Entries(const std::vector<RecentEntry>& entries){
    std::vector<Item> next;next.reserve(entries.size());
    for(const auto& e:entries){
        Item item;item.entry=e;item.kind=FileKind(e.path);item.name=e.path.filename().wstring();item.folder=e.path.parent_path().wstring();
        item.lowered=Lower(item.name+L"\n"+item.folder);
        // 同一路径、同一次打开记录的信息与缩略图直接复用；重新打开/保存后时间变化，重新获取。
        auto old=std::find_if(items_.begin(),items_.end(),[&](const Item& o){return o.entry.opened==e.opened&&RecentFiles::SamePath(o.entry.path,e.path);});
        if(old!=items_.end()){item.info=std::move(old->info);item.requested=old->requested;item.bitmap=std::move(old->bitmap);}
        next.push_back(std::move(item));
    }
    items_=std::move(next);Layout();
    selected_=rows_.empty()?-1:std::clamp(selected_,-1,static_cast<int>(rows_.size())-1);
    Invalidate();
}
void RecentView::Filter(std::wstring text){
    auto lowered=Lower(std::move(text));
    while(!lowered.empty()&&lowered.back()==L' ')lowered.pop_back();
    if(lowered==filter_)return;
    filter_=std::move(lowered);scroll_=target_=0;selected_=-1;hover_={};Layout();Invalidate();
}
void RecentView::AcceptInfo(const fs::path& path,int64_t opened,RecentInfo info){
    for(auto& item:items_)if(item.entry.opened==opened&&RecentFiles::SamePath(item.entry.path,path)){
        const bool relayout=(info.state==RecentInfo::State::Missing)!=(item.info.state==RecentInfo::State::Missing);
        item.info=std::move(info);item.bitmap.Reset();
        if(relayout){item.shortWidth=-1;Layout();}
        Invalidate();return;
    }
}
lg::Size RecentView::Measure(lg::Size a,const lg::Theme&){return {std::max(320.0f,a.w),std::max(200.0f,a.h)};}
void RecentView::Arrange(const lg::Rect& r){Control::Arrange(r);Layout();}
void RecentView::Layout(){
    cards_.clear();rows_.clear();headers_.clear();
    const float width=std::max(0.0f,absolute_.w-kBar);float y=0;now_=UnixNow();
    if(filter_.empty()&&items_.size()>=3){
        // 继续阅读：最近打开且仍存在的文件，按时间倒序，一行放得下几张放几张。
        std::vector<int> recent;
        for(int i=0;i<static_cast<int>(items_.size());++i)if(items_[i].info.state!=RecentInfo::State::Missing)recent.push_back(i);
        std::stable_sort(recent.begin(),recent.end(),[&](int a,int b){return items_[a].entry.opened>items_[b].entry.opened;});
        const int columns=std::clamp(static_cast<int>((width+kCardGap)/(kCardMin+kCardGap)),2,5);
        const int count=std::min(columns,static_cast<int>(recent.size()));
        if(count>0){
            headers_.push_back({L"继续阅读",y});y+=kHeader;
            const float cardW=(width-(columns-1)*kCardGap)/columns;
            for(int i=0;i<count;++i)cards_.push_back({recent[i],{i*(cardW+kCardGap),y,cardW,kCardH}});
            y+=kCardH+22;
        }
    }
    std::optional<RecentGroup> last;int matches=0;
    for(int i=0;i<static_cast<int>(items_.size());++i){
        const auto& item=items_[i];
        if(!filter_.empty()&&item.lowered.find(filter_)==std::wstring::npos)continue;
        ++matches;
        if(filter_.empty()){
            const auto group=GroupOf(item.entry,now_);
            if(group!=last){if(last)y+=10;headers_.push_back({std::wstring(GroupTitle(group)),y});y+=kHeader;last=group;}
        }else if(matches==1){headers_.push_back({L"筛选结果",y});y+=kHeader;}
        rows_.push_back({i,{0,y,width,kRow}});y+=kRow+kRowGap;
    }
    if(!filter_.empty()&&!headers_.empty())headers_.front().text=L"筛选结果 · "+std::to_wstring(matches);
    content_=rows_.empty()&&cards_.empty()?0:y+12;
    const float limit=std::max(0.0f,content_-absolute_.h);
    scroll_=std::clamp(scroll_,0.0f,limit);target_=std::clamp(target_,0.0f,limit);
}
lg::Rect RecentView::ActionRect(const lg::Rect& row,int index)const{
    return {row.x+row.w-10-(3-index)*34.0f,row.y+(row.h-30)/2,30,30};
}
RecentView::Hit RecentView::HitTest(lg::Point local)const{
    if(rows_.empty()&&cards_.empty()){
        const lg::Rect button{absolute_.w*.5f-70,emptyButtonY_,140,36};
        if(filter_.empty()&&button.Contains(local))return {Part::Empty,-1};
        return {};
    }
    if(local.x<0||local.y<0||local.x>absolute_.w||local.y>absolute_.h)return {};
    const lg::Point p{local.x,local.y+scroll_};
    for(const auto& c:cards_)if(c.rect.Contains(p))return {Part::Card,c.item};
    for(const auto& r:rows_)if(r.rect.Contains(p)){
        for(int i=0;i<3;++i)if(ActionRect(r.rect,i).Contains(p))return {i==0?Part::Pin:i==1?Part::Reveal:Part::Remove,r.item};
        return {Part::Row,r.item};
    }
    return {};
}
void RecentView::Prepare(lg::Painter& p){
    if(device_!=p.DeviceIdentity()){for(auto& item:items_)item.bitmap.Reset();device_=p.DeviceIdentity();}
    for(auto& item:items_){
        const auto& t=item.info.thumb;
        if(!item.bitmap&&!t.bgra.empty()&&t.width>0&&t.height>0)
            item.bitmap.Attach(p.CreateBitmapBgra(static_cast<uint32_t>(t.width),static_cast<uint32_t>(t.height),t.bgra.data(),static_cast<uint32_t>(t.stride)));
    }
}
const std::wstring& RecentView::ShortFolder(lg::Painter& p,const Item& item,float width)const{
    if(std::abs(item.shortWidth-width)>.5f){
        item.shortFolder=item.info.state==RecentInfo::State::Missing?
            Elide(p,L"文件已移动或删除 · "+item.folder,TextRole::Caption,width,false):
            Elide(p,item.folder,TextRole::Caption,width,true);
        item.shortWidth=width;
    }
    return item.shortFolder;
}
void RecentView::Draw(lg::Painter& p,const lg::Theme& theme){
    now_=UnixNow();
    p.PushClip(absolute_);
    if(rows_.empty()&&cards_.empty()){DrawEmpty(p,theme);p.PopClip();return;}
    const float top=scroll_-40,bottom=scroll_+absolute_.h+40;
    auto want=[&](Item& item){if(!item.requested&&request_info){item.requested=true;request_info(item.entry.path,item.entry.opened);}};
    for(const auto& h:headers_){
        if(h.y+kHeader<top||h.y>bottom)continue;
        const auto r=Screen({0,h.y,absolute_.w-kBar,kHeader-8});
        p.DrawText(h.text,{r.x+2,r.y,r.w,r.h},TextRole::CaptionStrong,Ink(*this,theme,.55f));
        const float tw=p.MeasureText(h.text,TextRole::CaptionStrong).w;
        const float ly=r.y+r.h*.5f+.5f;
        if(r.x+tw+14<r.Right())p.DrawLine({r.x+tw+14,ly},{r.Right(),ly},Ink(*this,theme,.08f),1);
    }
    for(const auto& c:cards_)if(c.rect.Bottom()>=top&&c.rect.y<=bottom){want(items_[c.item]);DrawCard(p,theme,c);}
    for(const auto& r:rows_)if(r.rect.Bottom()>=top&&r.rect.y<=bottom){want(items_[r.item]);DrawRow(p,theme,r);}
    if(content_>absolute_.h){
        const float track=absolute_.h-8,h=std::max(28.0f,track*absolute_.h/content_);
        const float y=absolute_.y+4+(track-h)*scroll_/std::max(1.0f,content_-absolute_.h);
        p.FillRoundedRect({absolute_.Right()-6,y,4,h},2,Ink(*this,theme,.22f));
    }
    p.PopClip();
}
void RecentView::DrawCard(lg::Painter& p,const lg::Theme& theme,const Slot& slot)const{
    const auto& item=items_[slot.item];const auto r=Screen(slot.rect);
    const bool hot=hover_.item==slot.item&&hover_.part==Part::Card,down=hot&&pressed_.part==Part::Card&&pressed_.item==slot.item;
    // 每张卡是一块玻璃（折射背景）；悬停时玻璃更亮、按下时略压暗，缩略图放在玻璃里一块下凹的浅槽上。
    const bool dark=DarkShell(*this,theme);
    ui::PaintPanelGlass(p,*this,r,20,theme,dark?.55f:.72f);
    if(hot)p.FillRoundedRect(r,20,dark?C(0xffffff,down?.03f:.07f):C(0xffffff,down?.10f:.32f));
    const lg::Rect well{r.x+10,r.y+10,r.w-20,kThumbH};
    p.FillRoundedRect(well,14,dark?C(0x000000,.24f):C(0x1b2140,.05f));
    const auto& info=item.info;
    if(item.bitmap&&info.thumb.width>0){
        const float sx=(well.w-24)/info.thumb.width,sy=(well.h-20)/info.thumb.height,s=std::min(sx,sy);
        const float w=info.thumb.width*s,h=info.thumb.height*s;
        const lg::Rect page{well.x+(well.w-w)*.5f,well.y+(well.h-h)*.5f,w,h};
        p.FillRoundedRect({page.x+1,page.y+3,page.w,page.h},3,C(0x000000,dark?.45f:.12f));
        p.DrawBitmap(item.bitmap.Get(),page,true);
    }else{
        if(!info.locked&&item.kind==InputFileKind::Pdf&&!ui::PdfIconImage().Empty()){
            const float s=std::min(64.0f,well.h-24);
            ui::PdfIconImage().Draw(p,{std::round(well.x+(well.w-s)*.5f),std::round(well.y+(well.h-s)*.5f),s,s});
        }else{
            const auto glyph=info.locked?std::wstring_view(glyph::kLock):ui::FileGlyph(item.kind);
            ui::DrawGlyph(p,glyph,well,32,Ink(*this,theme,info.state==RecentInfo::State::Unknown?.18f:.40f));
        }
    }
    if(item.entry.pinned){
        const lg::Rect badge{well.Right()-30,well.y+6,24,24};
        p.FillRoundedRect(badge,12,dark?C(0x000000,.45f):C(0xffffff,.88f));ui::DrawGlyph(p,glyph::kPin,badge,14,Ink(*this,theme,.9f));
    }
    auto name=Elide(p,item.name,TextRole::BodyStrong,r.w-28,false);
    p.DrawText(name,{r.x+14,well.Bottom()+10,r.w-28,22},TextRole::BodyStrong,Ink(*this,theme,.92f));
    std::wstring meta=RelativeTime(item.entry.opened,now_);
    if(info.pages>0)meta+=L"  ·  "+std::to_wstring(info.pages)+L" 页";
    else if(info.locked)meta+=L"  ·  受密码保护";
    p.DrawText(Elide(p,meta,TextRole::Caption,r.w-28,false),{r.x+14,well.Bottom()+34,r.w-28,18},TextRole::Caption,Ink(*this,theme,.55f));
}
void RecentView::DrawRow(lg::Painter& p,const lg::Theme& theme,const Slot& slot)const{
    const auto& item=items_[slot.item];const auto r=Screen(slot.rect);
    const bool hot=hover_.item==slot.item&&hover_.part!=Part::Card&&hover_.part!=Part::None;
    const bool down=pressed_.item==slot.item&&pressed_.part==Part::Row&&hot;
    const bool missing=item.info.state==RecentInfo::State::Missing;
    const int index=static_cast<int>(&slot-rows_.data());
    // 行：悬停时凝出一条清透玻璃（浅色是白色磨砂、深色是一层薄亮），键盘选中加一圈细线。
    const bool dark=DarkShell(*this,theme);
    if(hot||down)ui::PaintPanelGlass(p,*this,r,16,theme,dark?(down?.40f:.50f):(down?.62f:.78f));
    if(focused_&&index==selected_)p.StrokeRoundedRect(r.Inset(.5f,.5f),16,Ink(*this,theme,.35f),1);
    const lg::Rect tile{r.x+10,r.y+(r.h-38)/2,38,38};
    if(missing){
        // 状态色只作附加提示：文字仍写明“文件已移动或删除”。
        p.FillRoundedRect(tile,9,theme.warning_subtle);
        ui::DrawGlyph(p,glyph::kWarning,tile,19,theme.warning);
    }else if(item.info.locked){
        p.FillRoundedRect(tile,11,Ink(*this,theme,.07f));
        ui::DrawGlyph(p,glyph::kLock,tile,19,Ink(*this,theme,.8f));
    }else ui::DrawFileIcon(p,item.kind,tile,38,17);
    // 日期始终在操作区左侧。窄窗口也为按钮留位，避免悬停时日期和文件名跳动。
    const bool wide=r.w>=620;
    const float right=r.Right()-16;
    const float dateX=wide?right-250:ActionRect(r,0).x-8-80;
    const float textX=tile.Right()+12,textW=std::max(0.0f,dateX-textX-8);
    auto name=Elide(p,item.name,TextRole::Body,textW-(item.entry.pinned?20:0),false);
    p.DrawText(name,{textX,r.y+9,textW,22},TextRole::Body,Ink(*this,theme,missing?.38f:.92f));
    if(item.entry.pinned){
        const float nw=p.MeasureText(name,TextRole::Body).w;
        ui::DrawGlyph(p,glyph::kPin,{textX+nw+6,r.y+13,14,14},13,Ink(*this,theme,.6f));
    }
    p.DrawText(ShortFolder(p,item,textW),{textX,r.y+31,textW,18},TextRole::Caption,Ink(*this,theme,missing?.32f:.5f));
    p.DrawText(RelativeTime(item.entry.opened,now_),{dateX,r.y,wide?120.f:80.f,r.h},TextRole::Caption,
               Ink(*this,theme,hot||(focused_&&index==selected_)?.72f:.58f));
    if(hot){
        const wchar_t* glyphs[]={glyph::kPin,glyph::kFolderOpen,glyph::kClose};
        const Part parts[]={Part::Pin,Part::Reveal,Part::Remove};
        for(int i=0;i<3;++i){
            const auto a=Screen(ActionRect(slot.rect,i));
            const bool over=hover_.part==parts[i];const bool disabled=missing&&i<2;
            if(over&&!disabled)p.FillRoundedRect(a,a.h*.5f,Ink(*this,theme,pressed_.part==parts[i]?.14f:.08f));
            const bool active=i==0&&item.entry.pinned;
            ui::DrawGlyph(p,glyphs[i],a,16,Ink(*this,theme,disabled?.2f:active?1.0f:over?.9f:.55f));
        }
        return;
    }
    if(wide&&item.info.state==RecentInfo::State::Present){
        auto size=FormatBytes(item.info.bytes);
        if(item.info.pages>0)size=std::to_wstring(item.info.pages)+L" 页 · "+size;
        p.DrawText(size,{right-125,r.y,125,r.h},TextRole::Caption,Ink(*this,theme,.45f),Align::Trailing);
    }
}
void RecentView::DrawEmpty(lg::Painter& p,const lg::Theme& theme)const{
    const bool filtered=!filter_.empty()&&!items_.empty();
    const float cx=absolute_.x+absolute_.w*.5f;
    const float y=absolute_.y+std::max(24.0f,absolute_.h*.5f-120);
    const lg::Rect circle{cx-38,y,76,76};
    // 空状态：一粒玻璃珠托着图标。
    ui::PaintPanelGlass(p,*this,circle,38,theme);
    ui::DrawGlyph(p,filtered?glyph::kSearch:glyph::kClock,circle,30,Ink(*this,theme,.8f));
    const float w=std::min(absolute_.w-32,420.0f);
    p.DrawText(filtered?L"没有匹配的文件":L"还没有最近打开的文档",{cx-w*.5f,circle.Bottom()+22,w,26},TextRole::BodyStrong,Ink(*this,theme,.92f),Align::Center);
    p.DrawText(filtered?L"换个文件名或文件夹关键字试试":L"打开过的 PDF、Word、TXT 与图片会出现在这里",{cx-w*.5f,circle.Bottom()+50,w,20},TextRole::Caption,Ink(*this,theme,.55f),Align::Center);
    if(!filtered)p.DrawText(L"下次启动即可一键继续阅读",{cx-w*.5f,circle.Bottom()+70,w,20},TextRole::Caption,Ink(*this,theme,.55f),Align::Center);
    const_cast<RecentView*>(this)->emptyButtonY_=circle.Bottom()+108-absolute_.y;
    if(filtered)return;
    // 主操作：强调蓝的实色玻璃胶囊（与操作条“另存为”同一种）。
    const lg::Rect button{cx-70,absolute_.y+emptyButtonY_,140,40};
    const bool hot=hover_.part==Part::Empty;
    lg::DrawBoxShadow(p,button,20,6,16,C(ui::AccentRgb,hot?.35f:.22f));
    p.FillRoundedRect(button,20,C(ui::AccentRgb,hot?1.0f:.92f));
    p.FillRoundedRect({button.x+1,button.y+1,button.w-2,button.h*.5f},19,C(0xffffff,.16f));
    ui::DrawGlyph(p,glyph::kFolderOpen,{button.x+18,button.y,18,button.h},16,C(0xffffff));
    p.DrawText(L"打开文档",{button.x+40,button.y,button.w-54,button.h},TextRole::BodyStrong,C(0xffffff),Align::Center);
}
bool RecentView::OnAnimate(float dt){
    const bool base=Control::OnAnimate(dt);
    const float before=scroll_;
    const bool moving=lg::kit::EaseTo(scroll_,target_,dt,18.0f,.1f);
    if(before!=scroll_)Invalidate();
    return base||moving;
}
void RecentView::ScrollTo(float y,bool smooth){
    target_=std::clamp(y,0.0f,std::max(0.0f,content_-absolute_.h));
    if(smooth)Animate();else{scroll_=target_;Invalidate();}
}
bool RecentView::OnWheel(float delta){
    if(content_<=absolute_.h)return false;
    UINT lines=3;SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
    const float step=lines==WHEEL_PAGESCROLL?absolute_.h*.85f:36.0f*lines;
    if(delta*(scroll_-target_)>0)target_=scroll_;
    ScrollTo(target_-delta*step,std::abs(delta)>=.35f);
    hover_={};return true;
}
void RecentView::Reveal(int row){
    if(row<0||row>=static_cast<int>(rows_.size()))return;
    const auto& r=rows_[row].rect;
    if(r.y<target_+8)ScrollTo(r.y-(row==0?kHeader+8:8));
    else if(r.Bottom()>target_+absolute_.h-8)ScrollTo(r.Bottom()-absolute_.h+8);
}
bool RecentView::OnKey(uint32_t key){
    if(rows_.empty())return false;
    const int last=static_cast<int>(rows_.size())-1;
    if(key==VK_DOWN){selected_=std::min(last,selected_+1);Reveal(selected_);Invalidate();return true;}
    if(key==VK_UP){selected_=std::max(0,selected_<0?0:selected_-1);Reveal(selected_);Invalidate();return true;}
    if(key==VK_HOME){selected_=0;Reveal(0);Invalidate();return true;}
    if(key==VK_END){selected_=last;Reveal(last);Invalidate();return true;}
    if(selected_<0)return false;
    if(key==VK_RETURN){Activate(rows_[selected_].item,Part::Row);return true;}
    if(key==VK_DELETE){Activate(rows_[selected_].item,Part::Remove);return true;}
    return false;
}
void RecentView::OnMouseMove(lg::Point local,uint32_t){
    const auto hit=HitTest(local);
    if(hit.part!=hover_.part||hit.item!=hover_.item){hover_=hit;Invalidate();}
}
void RecentView::OnMouseDown(lg::Point local,uint32_t buttons){
    if(!(buttons&1))return;Focus();pressed_=HitTest(local);
    for(int i=0;i<static_cast<int>(rows_.size());++i)if(rows_[i].item==pressed_.item&&pressed_.part!=Part::Card){selected_=i;break;}
    Invalidate();
}
void RecentView::OnMouseUp(lg::Point local,uint32_t){
    const auto hit=HitTest(local);const auto was=pressed_;pressed_={};Invalidate();
    if(hit.part!=Part::None&&hit.part==was.part&&hit.item==was.item)Activate(hit.item,hit.part);
}
void RecentView::OnMouseLeave(){hover_={};pressed_={};Invalidate();}
void RecentView::OnFocusChanged(bool focused){Control::OnFocusChanged(focused);focused_=focused;if(focused&&selected_<0&&!rows_.empty())selected_=0;Invalidate();}
void RecentView::Activate(int index,Part part){
    if(part==Part::Empty){if(browse)browse();return;}
    if(index<0||index>=static_cast<int>(items_.size()))return;
    // 回调可能重建列表，先复制所需数据。
    const auto path=items_[index].entry.path;const bool pinned=items_[index].entry.pinned;
    const bool missing=items_[index].info.state==RecentInfo::State::Missing;
    switch(part){
        case Part::Card:case Part::Row:if(open)open(path);break;
        case Part::Pin:if(!missing&&pin)pin(path,!pinned);break;
        case Part::Reveal:if(!missing&&reveal)reveal(path);break;
        case Part::Remove:if(remove)remove(path);break;
        default:break;
    }
}
bool RecentView::ShowContextMenu(lg::Point window_dip){
    auto* window=WindowOf();if(!window)return false;
    const auto hit=HitTest({window_dip.x-absolute_.x,window_dip.y-absolute_.y});
    if(hit.item<0||hit.item>=static_cast<int>(items_.size()))return false;
    const auto path=items_[hit.item].entry.path;const bool pinned=items_[hit.item].entry.pinned;
    const bool missing=items_[hit.item].info.state==RecentInfo::State::Missing;
    lpdf::Menu menu;
    menu.AddItem(L"打开",[this,path]{if(open)open(path);}).Glyph(glyph::kOpenFile).Shortcut(L"Enter").Disabled(missing);
    menu.AddItem(pinned?L"取消固定":L"固定到顶部",[this,path,pinned]{if(pin)pin(path,!pinned);}).Glyph(glyph::kPin).Disabled(missing);
    menu.AddItem(L"在文件夹中显示",[this,path]{if(reveal)reveal(path);}).Glyph(glyph::kFolderOpen).Disabled(missing);
    menu.AddItem(L"复制文件路径",[this,path]{if(copy_path)copy_path(path);}).Glyph(glyph::kCopy);
    menu.AddSeparator();
    menu.AddItem(L"从列表中移除",[this,path]{if(remove)remove(path);}).Glyph(glyph::kClose).Shortcut(L"Delete");
    hover_={};Invalidate();
    if(popup_menu)popup_menu(menu,window_dip);
    return true;
}
lg::CursorShape RecentView::CursorAt(lg::Point local)const{
    return HitTest(local).part==Part::None?lg::CursorShape::Arrow:lg::CursorShape::Hand;
}
}

#include "app/canvas.h"
#include "app/worker.h"
#include <future>
#include "core/annotation_geometry.h"
#include <lg/Window.h>
#include <lg/runtime/Tree.h>
#include <lg/GlassHost.h>
#include <d3d11.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <iostream>
#include <stdexcept>
namespace lpdf {
static int canvasAssertions=0;
static void Check(bool value,const char* what){++canvasAssertions;if(!value)throw std::runtime_error(what);}
struct CanvasTestAccess{
static void Run(){
    {
        Worker empty;empty.Stop();empty.Stop();
        Check(empty.Finished(),"never-started worker did not stop");
        for(int kind=0;kind<3;++kind){
            std::promise<std::thread::id> first,second;
            auto a=first.get_future(),b=second.get_future();Worker worker;
            auto init=[&](Engine&){first.set_value(std::this_thread::get_id());};
            if(!kind)worker.Submit(init);else if(kind==1)worker.SubmitDeferred(init);else worker.SubmitBackground(init);
            Check(a.wait_for(std::chrono::seconds(5))==std::future_status::ready,"lazy worker first job timed out");
            worker.Submit([&](Engine&){second.set_value(std::this_thread::get_id());});
            Check(b.wait_for(std::chrono::seconds(5))==std::future_status::ready&&a.get()==b.get(),"engine thread changed");
            worker.Stop();Check(worker.WaitFinished(std::chrono::seconds(5)),"worker did not retire");
        }
    }
    if(GetEnvironmentVariableW(L"LPDF_CANVAS_BENCH",nullptr,0)){
        PdfCanvas perf;
        perf.DocumentPages(std::vector<PageInfo>(10000,{595,842,0,0}),1);
        perf.Arrange({0,0,1440,900});
        using Clock=std::chrono::steady_clock;
        std::vector<double> samples;
        for(int round=0;round<11;++round){
            const auto start=Clock::now();
            for(int i=0;i<100;++i)perf.LayoutPages();
            samples.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count()/100);
        }
        std::sort(samples.begin(),samples.end());
        perf.request_tile=[](TileRequest){};
        perf.Spread(true,true);perf.Paged(true);
        std::vector<double> jumps;
        double checksum=0;
        for(int round=0;round<11;++round){
            const auto start=Clock::now();
            for(int i=0;i<200;++i){
                perf.GoTo((i*137+round*31)%10000);
                checksum+=perf.scroll_;
            }
            jumps.push_back(std::chrono::duration<double,std::micro>(Clock::now()-start).count()/200);
        }
        std::sort(jumps.begin(),jumps.end());
        std::cout<<"spread_10k_jump_median_us="<<jumps[5]<<" checksum="<<static_cast<uint64_t>(checksum)<<std::endl;
        // Metadata only: estimate retained BGRA payload without allocating GPU resources.
        perf.visible_={0};perf.tiles_.clear();perf.wanted_.clear();
        for(int i=0;i<48;++i){
            TileKey key{0,100+i,0,0};
            perf.tiles_[key].pixels=Bitmap{768,768,3072,{}};
            if(i>=44)perf.wanted_.insert(key);
        }
        perf.TrimTiles();
        std::cout<<"layout_10k_median_us="<<samples[5]<<" retained_tiles="<<perf.tiles_.size()
                 <<" estimated_MiB="<<perf.tiles_.size()*2.25<<std::endl;
    }
    {
        lg::rt::Tree tree;tree.SetClientSize({1000,700});
        auto& canvas=tree.EmplaceRoot<PdfCanvas>();
        canvas.DocumentPages({{595,842,0,0},{595,842,0,0}},1);
        tree.Layout();tree.TakeDirty();
        canvas.OnMouseMove({480,350},0);canvas.OnMouseMove({481,349},0);
        Check(!tree.HasDirty(),"blank hover repainted canvas");
        canvas.OnMouseMove({995,350},0);
        Check(tree.HasDirty()&&canvas.scrollbar_hover_,"scrollbar hover not redrawn");
        tree.TakeDirty();canvas.OnMouseMove({500,350},0);
        Check(tree.HasDirty()&&!canvas.scrollbar_hover_,"scrollbar hover not cleared");
        tree.TakeDirty();canvas.hover_link_=0;canvas.hover_link_page_=0;
        int exits=0;canvas.link_hover=[&](const Link* link){if(!link)++exits;};
        canvas.OnMouseMove({500,350},0);
        Check(tree.HasDirty()&&exits==1,"link exit lost");
        tree.TakeDirty();canvas.hover_annotation_=7;canvas.OnMouseMove({500,350},0);
        Check(tree.HasDirty()&&canvas.hover_annotation_<0,"annotation hover stale");
        tree.TakeDirty();canvas.hover_field_=7;canvas.hover_field_page_=0;canvas.OnMouseMove({500,350},0);
        Check(tree.HasDirty()&&canvas.hover_field_<0,"field hover stale");
    }
    {
        lg::rt::Tree tree;tree.SetClientSize({800,600});
        auto& glass=tree.EmplaceRoot<lg::GlassHost>();glass.BackdropPointer(true);
        tree.Layout();tree.MouseMove({20,40},0);tree.TakeDirty();
        glass.DeferSpotlight(true);tree.MouseMove({123,155},0);tree.MouseMove({432,234},0);
        Check(glass.SpotlightInside()&&glass.MouseLocal().x==432,"lost last pointer position");
        Check(!tree.HasDirty(),"deferred spotlight invalidated tree");
        glass.DeferSpotlight(false);Check(tree.HasDirty(),"no redraw on resume");
        tree.TakeDirty();glass.DeferSpotlight(false);Check(!tree.HasDirty(),"duplicate resume redraw");
        tree.MouseMove({101,103},0);Check(tree.HasDirty(),"spotlight stayed paused");
    }
    {
        PdfCanvas dirty;dirty.request_tile=[](TileRequest){};
        dirty.DocumentPages({{595,842,0,0},{842,595,0,0}},1);
        dirty.Arrange({20,30,1800,900});dirty.FitPage();dirty.visible_={0};
        const float narrow=dirty.ScrollDirtyLeft();
        Check(narrow>0&&narrow<dirty.layout_[0].rect.x-45,"lost shadow margin");
        dirty.visible_={0,1};
        Check(dirty.ScrollDirtyLeft()<narrow,"wide page must expand dirty area");
        dirty.lens_on_=true;Check(dirty.ScrollDirtyLeft()==0,"lens needs full repaint");dirty.lens_on_=false;
        dirty.dragging_=true;Check(dirty.ScrollDirtyLeft()==0,"drag needs full repaint");dirty.dragging_=false;
        dirty.spread_=true;Check(dirty.ScrollDirtyLeft()==0,"spread needs full repaint");dirty.spread_=false;
        dirty.visible_.clear();Check(dirty.ScrollDirtyLeft()==0,"empty layout must not leave stale pixels");
    }
    {
        PdfCanvas book;book.request_tile=[](TileRequest){};
        book.DocumentPages({{595,842,0,0},{595,400,0,0},{595,842,0,0},
                            {595,842,0,0},{595,400,0,0},{595,842,0,0}},1);
        book.Arrange({0,0,1200,900});book.Paged(true);book.GoTo(2);
        Check(book.visible_==std::vector<int>{2},"single-page range leaked a neighbor");
        book.Spread(true,true);book.GoTo(0);
        Check(book.visible_==std::vector<int>{0},"cover not isolated");
        Check(!book.FlipRow(-1,true),"moved before cover");
        Check(book.FlipRow(1,true)&&book.visible_==std::vector<int>{1,2},"first mixed-size spread");
        const auto y=book.scroll_;book.GoTo(2);
        Check(book.scroll_==y,"different offsets for the same row");
        Check(book.FlipRow(1,true)&&book.visible_==std::vector<int>{3,4},"second mixed-size spread");
        Check(book.FlipRow(1,true)&&book.visible_==std::vector<int>{5},"single trailing page");
        Check(!book.FlipRow(1,true),"moved beyond trailing page");
        book.Spread(true,false);book.GoTo(1);
        Check(book.visible_==std::vector<int>{0,1},"first spread without cover");
    }
    {
        // Exercise the upload boundary with real WARP bitmaps, not synthetic pointers.
        using Microsoft::WRL::ComPtr;
        auto require=[](HRESULT hr){if(FAILED(hr))throw std::runtime_error("WARP device setup failed");};
        ComPtr<ID3D11Device> d3d;
        require(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr));
        ComPtr<IDXGIDevice> dxgi;require(d3d.As(&dxgi));
        ComPtr<ID2D1Device> device;require(D2D1CreateDevice(dxgi.Get(),nullptr,&device));
        ComPtr<ID2D1DeviceContext> context;require(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,&context));
        ComPtr<ID2D1DeviceContext2> dc;require(context.As(&dc));
        lg::Painter painter;painter.BeginFrame(dc.Get(),1.f);
        PdfCanvas large;large.DocumentPages({{595,842,0,0}},9);large.Arrange({0,0,3840,2160});
        TileKey current{0,int(std::lround(large.TileScale(0)*100)),0,0,-1,9,true};
        auto old=current,nearby=current,hidden=current;old.scale+=10;nearby.x=1;hidden.scale+=10;hidden.hidden=3;
        large.wanted_.insert(current);
        for(auto k:{current,old,nearby,hidden})large.tiles_[k].pixels=Bitmap{1,1,4,{1,2,3,255}};
        auto prepare=[&]{large.uploads_pending_=true;large.Prepare(painter);};
        large.tiles_[current].provisional=true;prepare();
        Check(large.tiles_.at(current).bitmap.Get()!=nullptr,"real tile not uploaded");
        Check(large.tiles_.contains(old),"lost fallback during provisional upload");
        large.tiles_[current].provisional=false;large.lens_on_=true;prepare();
        Check(large.tiles_.contains(old),"lost fallback during magnification");
        large.lens_on_=false;auto missing=current;missing.y=1;large.wanted_.insert(missing);prepare();
        Check(large.tiles_.contains(old),"lost fallback before final tile");
        large.wanted_.erase(missing);prepare();
        Check(!large.tiles_.contains(old),"obsolete zoom level retained");
        Check(large.tiles_.contains(current)&&large.tiles_.contains(nearby),"current zoom tiles evicted");
        Check(large.tiles_.contains(hidden),"annotation preview evicted");
        Check(painter.EndFrame(),"unbalanced test painter");
    }
    {
        PdfCanvas cache;
        cache.Arrange({0,0,1280,720});cache.visible_={0};
        for(int i=0;i<24;++i){
            TileKey key{0,100,i,0};
            cache.tiles_[key].pixels=Bitmap{768,768,3072,{}};
            if(i<4)cache.wanted_.insert(key);
        }
        cache.TrimTiles();
        Check(cache.tiles_.size()<=14,"stale tiles exceed small viewport budget");
        for(const auto& key:cache.wanted_)Check(cache.tiles_.contains(key),"wanted tile evicted");
        for(int i=0;i<24;++i){
            TileKey key{0,100,i,0};cache.wanted_.insert(key);
            cache.tiles_[key].pixels=Bitmap{768,768,3072,{}};
        }
        cache.TrimTiles();Check(cache.tiles_.size()==24,"soft budget discarded current tiles");
        cache.wanted_.clear();
        for(auto& entry:cache.tiles_)entry.second.pixels=Bitmap{64,64,256,{}};
        cache.TrimTiles();Check(cache.tiles_.size()==24,"unnecessary small tile eviction");
    }
    {
        PdfCanvas motion;std::vector<TileRequest> requests;
        motion.request_tile=[&](TileRequest r){requests.push_back(r);};
        motion.DocumentPages({{800,1000,0,0}},42);motion.Arrange({0,0,900,700});
        motion.TouchMotion();motion.ZoomTo(4.f);
        auto fast=std::find_if(requests.begin(),requests.end(),[](const TileRequest& r){return r.key.motionPreview&&!r.cancelled->load();});
        Check(fast!=requests.end(),"no moving scan request");auto preview=*fast;
        motion.AcceptTile(preview,Bitmap{1,1,4,{1,2,3,255}},false,true);
        motion.refineAt_=1;motion.OnAnimate(.016f);
        auto full=preview.key;full.motionPreview=false;
        Check(motion.pending_.contains(full)&&motion.tiles_.contains(preview.key),"missing HQ or fallback during handoff");
        Check(!motion.wanted_.contains(preview.key),"preview survived as final target");
        motion.TouchMotion();motion.RequestVisible();Check(motion.pending_.contains(full),"motion cancelled existing HQ");
    }
    {
        // 模拟瓦片尚未返回时连续滚轮输入，跨过原来的预取阈值不能反复取消和重发。
        PdfCanvas scroll;
        std::vector<TileRequest> sent;
        scroll.request_tile=[&](TileRequest t){sent.push_back(t);};
        scroll.DocumentPages(std::vector<PageInfo>(30,{595,842,0,0}),12);
        scroll.Arrange({0,0,900,600});scroll.FitPage();scroll.GoTo(8);
        const float start=scroll.scroll_;
        scroll.target_scroll_=start+170;scroll.RequestVisible();
        auto lead=std::find_if(sent.begin(),sent.end(),[](const TileRequest& t){
            return t.key.page==10&&!t.cancelled->load();
        });
        Check(lead!=sent.end(),"forward prefetch missing");
        const auto token=lead->cancelled;
        const size_t count=sent.size();
        scroll.scroll_=start+90;scroll.RequestVisible();
        Check(!token->load(),"lost prefetch between notches");
        scroll.target_scroll_+=96;scroll.RequestVisible();
        Check(sent.size()==count,"prefetch requested twice between notches");
        scroll.target_scroll_=scroll.scroll_-65;scroll.RequestVisible();
        Check(token->load()&&scroll.prefetch_direction_==0,"reversal kept forward prefetch");
        scroll.target_scroll_=scroll.scroll_-130;scroll.RequestVisible();
        Check(scroll.prefetch_direction_==-1,"reverse prefetch missing");
        std::vector<int> links;
        scroll.request_links=[&](int page,uint64_t){links.push_back(page);};
        for(int i=0;i<90;++i)scroll.OnAnimate(1.f/120);
        Check(scroll.prefetch_direction_==0&&!links.empty(),"settled viewport did not resume link requests");
        scroll.Scroll(160);scroll.OnAnimate(.05f);
        Check(scroll.prefetch_direction_==1,"a slow first frame suppressed sustained prefetch");
    }
    {
        PdfCanvas longDoc;longDoc.request_tile=[](TileRequest){};
        longDoc.DocumentPages(std::vector<PageInfo>(10000,{595,842,0,0}),9);longDoc.Arrange({0,0,900,700});
        for(int hz:{60,120}){
            longDoc.GoTo(9500);
            longDoc.target_scroll_=longDoc.scroll_+96;
            bool active=true;
            for(int i=0;i<hz&&active;++i)active=longDoc.OnAnimate(1.f/hz);
            Check(!active&&longDoc.scroll_==longDoc.target_scroll_,"large scroll coordinate never settled");
        }
    }
    {
        lg::rt::Tree tree;tree.SetClientSize({1600,700});
        auto& view=tree.EmplaceRoot<PdfCanvas>();
        std::vector<TileRequest> sent;
        view.request_tile=[&](TileRequest t){sent.push_back(t);};
        view.DocumentPages(std::vector<PageInfo>(8,{595,842,0,0}),8);tree.Layout();tree.TakeDirty();
        view.Scroll(-20,false);view.OnHWheel(1);
        Check(!tree.HasDirty()&&!view.refineAt_,"blocked wheel started redraw or refinement");
        view.AcceptLinks(0,8,{});view.AcceptTextLayer(0,8,{});
        Check(!tree.HasDirty(),"empty metadata repainted canvas");
        view.Scroll(12,false);
        auto dirty=tree.TakeDirty();
        Check(view.scroll_==12&&dirty.size()==1&&dirty.front().x>0,"precision scrolling repainted left gutter");
        Check(!view.OnAnimate(1.f/60),"ordinary precision scrolling forced idle refinement frames");
        view.target_scroll_=view.scroll_+150;view.RequestVisible();
        auto away=std::find_if(sent.begin(),sent.end(),[](const TileRequest& t){return t.key.page==2&&!t.cancelled->load();});
        Check(away!=sent.end(),"no offscreen tile for repaint test");
        view.AcceptTile(*away,Bitmap{1,1,4,{1,2,3,255}});
        Check(view.tiles_.contains(away->key)&&view.uploads_pending_&&!tree.HasDirty(),"offscreen prefetch forced a frame");
        auto here=std::find_if(sent.begin(),sent.end(),[](const TileRequest& t){return t.key.page==0&&!t.cancelled->load();});
        Check(here!=sent.end(),"no onscreen tile for repaint test");
        view.AcceptTile(*here,Bitmap{1,1,4,{1,2,3,255}});
        Check(tree.HasDirty(),"visible tile failed to redraw");
    }
    PdfCanvas canvas;
    canvas.request_tile=[](TileRequest){};
    canvas.DocumentPages(std::vector<PageInfo>(1000,{595,842,0,0}),1);
    canvas.Arrange({0,0,900,700});
    UINT lines=3;SystemParametersInfoW(SPI_GETWHEELSCROLLLINES,0,&lines,0);
    const float step=lines==WHEEL_PAGESCROLL?595.0f:32.0f*lines;
    canvas.OnWheel(-1);
    Check(std::abs(canvas.target_scroll_-step)<.1f,"wheel notch must use logical steps, not subpixel distance");
    Check(canvas.scroll_==0,"discrete wheel should animate");
    for(int i=0;i<20;++i)canvas.OnAnimate(1.0f/120);
    Check(std::abs(canvas.scroll_-step)<.5f,"wheel animation still lagging after 167 ms");
    for(int i=0;i<60;++i)canvas.OnAnimate(1.0f/120);
    Check(std::abs(canvas.scroll_-step)<.2f,"wheel animation did not settle");
    for(int i=0;i<12;++i)canvas.OnWheel(-1);
    for(int i=0;i<120;++i)canvas.OnAnimate(1.0f/120);
    Check(std::abs(canvas.scroll_-13*step)<.2f,"rapid wheel input lost distance");
    if(step>0)Check(canvas.current_page_>0,"long document never advances a page");
    canvas.GoTo(0);canvas.OnWheel(-.1f);
    Check(std::abs(canvas.scroll_-step*.1f)<.1f,"precision wheel delta discarded");
    if(step>0){
        PdfCanvas turns;
        turns.request_tile=[](TileRequest){};
        turns.DocumentPages(std::vector<PageInfo>(20,{595,842,0,0}),1);
        turns.Arrange({0,0,900,700});turns.FitPage();turns.Paged(true);
        Check(turns.visible_==std::vector<int>{0}&&std::ranges::any_of(turns.wanted_,[](const auto& k){return k.page==1;}),
              "adjacent paged row must be requested but hidden");
        for(int i=0;i<10;++i)turns.OnWheel(-1);
        Check(turns.CurrentPage()==10,"rapid paged wheel lost notches");
        for(int i=0;i<3;++i)turns.OnWheel(1);
        Check(turns.CurrentPage()==7&&turns.visible_==std::vector<int>{7},"reverse wheel must respond immediately");
        Check(std::ranges::all_of(turns.wanted_,[](const auto& k){return k.page==6||k.page==7;}),"wrong reverse prefetch");
        turns.OnWheel(.05f);Check(turns.CurrentPage()==7,"precision inertia skipped a page");
        turns.Presenting(true);turns.OnWheel(-1);turns.OnWheel(-1);turns.OnWheel(1);
        Check(turns.CurrentPage()==8,"presentation swallowed a discrete wheel notch");
        turns.Presenting(false);turns.GoTo(0);turns.OnWheel(1);
        Check(turns.CurrentPage()==0,"wheel crossed first page");
        turns.GoTo(19);turns.OnWheel(-1);Check(turns.CurrentPage()==19,"wheel crossed last page");
        turns.OnWheel(3);Check(turns.CurrentPage()==16,"coalesced notches lost");
        turns.OnWheel(-5);Check(turns.CurrentPage()==19,"coalesced notches went past document");
        turns.GoTo(0);turns.FitWidth();turns.Scroll(100000,false);
        turns.OnWheel(-1);Check(turns.CurrentPage()==1,"wheel swallowed at bottom of enlarged page");
        turns.Spread(true,true);turns.FitPage();turns.GoTo(0);turns.OnWheel(-2);
        Check(turns.CurrentPage()==3&&turns.visible_==std::vector<int>{3,4},"coalesced wheel must advance by spread");
    }
    canvas.OnMouseDown({895,350},1);
    canvas.OnMouseMove({895,695},1);canvas.OnMouseUp({895,695},0);
    Check(canvas.scroll_>canvas.content_height_-1500,"scrollbar cannot reach long document end");
    canvas.OnMouseDown({895,5},1);canvas.OnMouseMove({895,0},1);canvas.OnMouseUp({895,0},0);
    Check(canvas.scroll_==0,"scrollbar cannot return to top");
    canvas.Scroll(-1000);for(int i=0;i<60;++i)canvas.OnAnimate(1.0f/60);
    Check(canvas.scroll_==0,"scroll beyond top");
    // 手型工具：拖动跟手平移（不走动画），松开不留文字选择；中键拖动同样平移；Enter 下一屏（Acrobat）。
    canvas.HandTool(true);
    Check(canvas.CursorAt({400,300})==lg::CursorShape::Hand,"hand tool must show the hand cursor");
    canvas.OnMouseDown({400,500},1);canvas.OnMouseMove({400,200},1);
    Check(std::abs(canvas.scroll_-300)<.1f&&canvas.CursorAt({400,200})==lg::CursorShape::SizeAll,"hand drag must scroll with the pointer");
    canvas.OnMouseUp({400,200},0);
    Check(!canvas.panning_&&!canvas.HasTextSelection(),"hand drag left a selection or capture");
    canvas.HandTool(false);
    Check(canvas.CursorAt({400,300})!=lg::CursorShape::Hand,"hand cursor must end with the hand tool");
    canvas.OnMouseDown({400,200},MK_MBUTTON);canvas.OnMouseMove({400,400},MK_MBUTTON);canvas.OnMouseUp({400,400},0);
    Check(std::abs(canvas.scroll_-100)<.1f&&!canvas.panning_,"middle-button drag must pan");
    canvas.GoTo(0);canvas.OnKey(VK_RETURN);
    Check(std::abs(canvas.target_scroll_-595)<1,"Enter must advance one screen");
    canvas.GoTo(0);
    {
        // 横向平移只按屏幕上的页面计算：宽页可左右拖，窄页不能被拖进右侧空白；离开宽页后回正。
        PdfCanvas wide;wide.request_tile=[](TileRequest){};
        std::vector<PageInfo> mixed(20,{595,842,0,0});mixed[0]={2400,842,0,0};
        wide.DocumentPages(mixed,1);wide.Arrange({0,0,900,700});wide.ActualSize();wide.GoTo(0);wide.HandTool(true);
        wide.OnMouseDown({400,300},1);wide.OnMouseMove({100,300},1);wide.OnMouseUp({100,300},0);
        Check(std::abs(wide.horizontal_-300)<.5f,"wide page must pan horizontally");
        wide.GoTo(10);wide.UpdateViewport();
        Check(wide.horizontal_==0,"narrow pages must re-center after leaving the wide page");
        wide.OnMouseDown({400,300},1);wide.OnMouseMove({100,300},1);wide.OnMouseUp({100,300},0);
        Check(wide.horizontal_==0,"narrow page must not be dragged into the empty margin");
        wide.OnHWheel(3);
        Check(wide.horizontal_==0,"horizontal wheel must not push a fitting page aside");
    }
    // Fit must constrain both portrait and landscape pages and react to viewport changes.
    canvas.DocumentPages({{595,842,0,0},{1200,400,0,0}},2);canvas.FitPage();
    for(const auto& l:canvas.layout_)Check(l.rect.w<=848.1f&&l.rect.h<=660.1f,"fit overflow");
    canvas.Arrange({0,0,500,400});
    for(const auto& l:canvas.layout_)Check(l.rect.w<=448.1f&&l.rect.h<=360.1f,"resized fit overflow");
    canvas.Arrange({0,0,900,700});canvas.GoTo(0);
    Annotation a;a.id=9;a.type=Tool::Text;a.bounds={100,100,180,50};
    canvas.Selection(0,{a},9);
    auto r=canvas.ScreenRect(0,a.bounds).Inset(-6,-6);
    const lg::Point handles[]={{r.x,r.y},{r.x+r.w/2,r.y},{r.Right(),r.y},
        {r.x,r.y+r.h/2},{r.Right(),r.y+r.h/2},{r.x,r.Bottom()},{r.x+r.w/2,r.Bottom()},{r.Right(),r.Bottom()}};
    for(int i=0;i<8;++i)Check(canvas.HandleAt(a,handles[i])==i,"eight text handles missing");
    canvas.OnMouseDown(handles[0],1);
    Check(canvas.resizing_,"top-left text handle missing");
    canvas.OnMouseMove({r.x-30,r.y-15},1);
    Check(canvas.moving_&&canvas.moving_->bounds.w>a.bounds.w,"text frame did not resize");
    canvas.OnMouseUp({r.x-30,r.y-15},0);
    // 拖动实时预览：按下即请求批注外观位图；预览就绪前瓦片仍显示原位文字；就绪后瓦片改为隐藏该批注并由预览跟随。
    std::vector<TileRequest> tiles;std::vector<SpriteRequest> sprites;
    canvas.request_tile=[&](TileRequest t){tiles.push_back(t);};
    canvas.request_sprite=[&](SpriteRequest s){sprites.push_back(s);};
    canvas.Selection(0,{a},9);canvas.GoTo(0);
    r=canvas.ScreenRect(0,a.bounds);
    canvas.OnMouseDown({r.x+20,r.y+20},1);
    Check(sprites.size()==1&&sprites[0].id==9&&sprites[0].page==0,"press on text must request a drag sprite");
    Check(std::any_of(tiles.begin(),tiles.end(),[](const TileRequest& t){return t.key.page==0&&t.hiddenAnnotation==9;}),"press must request tiles with the dragged text hidden");
    canvas.OnMouseMove({r.x+60,r.y+50},1);
    Check(canvas.moving_&&std::abs(canvas.moving_->bounds.x-(a.bounds.x+40/canvas.layout_[0].scale))<.5f,"drag preview did not follow pointer");
    Sprite sprite;sprite.bounds={a.bounds.x-2,a.bounds.y-2,a.bounds.w+4,a.bounds.h+4};sprite.pixels.width=4;sprite.pixels.height=4;sprite.pixels.stride=16;sprite.pixels.bgra.assign(64,0);
    canvas.AcceptSprite(sprites[0],sprite);
    Check(canvas.ghost_&&canvas.ghost_->request.id==9,"sprite was not accepted for the dragged text");
    int updated=-1;Rect dropped{};canvas.update_annotation=[&](int,Annotation v){updated=v.id;dropped=v.bounds;};
    canvas.OnMouseUp({r.x+60,r.y+50},0);
    Check(updated==9&&std::abs(dropped.x-(a.bounds.x+40/canvas.layout_[0].scale))<.5f,"drop did not commit the moved bounds");
    Check(canvas.settling_&&canvas.settling_->id==9,"drop must keep the preview until fresh tiles arrive");
    Check(!canvas.moving_,"drag state must end on drop");
    // 文档更新后（新版本），全部完整瓦片到达时预览退场。
    tiles.clear();canvas.DocumentPages({{595,842,0,0},{1200,400,0,0}},3);canvas.Selection(0,{a},9);canvas.GoTo(0);
    Check(canvas.settling_.has_value(),"preview must survive the document refresh until new tiles arrive");
    Check(!tiles.empty()&&std::all_of(tiles.begin(),tiles.end(),[](const TileRequest& t){return t.hiddenAnnotation<0;}),"new generation must request full tiles");
    for(const auto& t:tiles){Bitmap b;b.width=b.height=1;b.stride=4;b.bgra.assign(4,255);canvas.AcceptTile(t,b);}
    Check(!canvas.settling_,"preview did not retire after fresh tiles arrived");
    canvas.request_tile=[](TileRequest){};canvas.request_sprite={};
    bool edited=false;canvas.edit_text=[&](int page,int id,Point){edited=page==0&&id==9;};
    r=canvas.ScreenRect(0,a.bounds);canvas.OnMouseDoubleClick({r.x+10,r.y+10});
    Check(edited,"double click did not enter text edit");
    canvas.Draft(a,0);const auto before=canvas.scroll_;canvas.OnWheel(-1);
    for(int i=0;i<30;++i)canvas.OnAnimate(1.0f/60);
    Check(canvas.scroll_!=before,"page scrolling was blocked while editing text");
    canvas.Draft({});

    // The six restored tools share selection, move/resize, cancellation and deletion.
    canvas.DocumentPages({{595,842,0,0}},4);canvas.Arrange({0,0,900,700});canvas.GoTo(0);canvas.EditingTool(Tool::Select);
    auto screen=[&](Point p){auto r=canvas.ScreenRect(0,{p.x,p.y,0,0});return lg::Point{r.x,r.y};};
    Annotation shape;shape.id=20;shape.type=Tool::Rectangle;shape.bounds={100,100,150,70};
    canvas.Selection(0,{shape},-1);
    canvas.OnMouseDown(screen({175,135}),1);Check(!canvas.moving_,"empty rectangle captured its interior");canvas.OnMouseUp(screen({175,135}),0);
    canvas.OnMouseDown(screen({101,135}),1);Check(canvas.moving_&&canvas.moving_->type==Tool::Rectangle,"rectangle outline cannot be selected");
    canvas.OnMouseMove(screen({121,145}),1);Check(std::abs(canvas.moving_->bounds.x-120)<.1f,"rectangle did not follow the pointer");canvas.OnMouseUp(screen({121,145}),0);
    shape.type=Tool::Arrow;shape.id=21;shape.bounds={100,200,150,60};shape.points={{100,260},{250,200}};
    canvas.Selection(0,{shape},21);
    Check(canvas.HandleAt(shape,screen(shape.points[0]))==0&&canvas.HandleAt(shape,screen(shape.points[1]))==1,"arrow endpoint handles missing");
    Annotation committed;canvas.update_annotation=[&](int,Annotation a){committed=a;};
    canvas.OnMouseDown(screen(shape.points[1]),1);canvas.OnMouseMove(screen({275,220}),1);canvas.OnMouseUp(screen({275,220}),0);
    Check(committed.geometryEdited&&PointDistance(committed.points[0],shape.points[0])<.1f&&PointDistance(committed.points[1],{275,220})<.1f,"arrow endpoint edit moved the opposite endpoint");
    shape.id=22;shape.type=Tool::Image;shape.bounds={100,350,160,80};shape.points.clear();canvas.Selection(0,{shape},22);
    r=canvas.ScreenRect(0,shape.bounds).Inset(-6,-6);
    Check(canvas.HandleAt(shape,{r.Right(),r.y+r.h/2})==-1,"image should not have stretching edge handles");
    canvas.OnMouseDown({r.Right(),r.Bottom()},1);canvas.OnMouseMove({r.Right()+40,r.Bottom()+25},1);
    Check(canvas.moving_&&std::abs(canvas.moving_->bounds.w/canvas.moving_->bounds.h-2)<.01f,"image corner distorted its aspect ratio");canvas.OnMouseUp({r.Right()+40,r.Bottom()+25},0);
    shape.id=23;shape.type=Tool::Note;shape.bounds={350,100,24,24};canvas.Selection(0,{shape},23);
    Check(canvas.HandleAt(shape,screen({350,100}))==-1,"note icon must not expose resize handles");
    bool noteEdit=false,deleted=false;canvas.edit_text=[&](int,int id,Point){noteEdit=id==23;};canvas.delete_annotation=[&](int,int id){deleted=id==23;};
    canvas.OnMouseDoubleClick(screen({360,110}));Check(noteEdit,"double-click note did not open its editor");canvas.OnKey(VK_DELETE);Check(deleted,"Delete key did not delete selected annotation");
    int created=0;Tool createdTool=Tool::Select;std::vector<Point> createdPoints;
    canvas.create_annotation=[&](int,Tool t,Rect,std::vector<Point> points){++created;createdTool=t;createdPoints=std::move(points);};
    canvas.Selection(0,{});canvas.EditingTool(Tool::Ink);
    canvas.OnMouseDown(screen({60,450}),1);canvas.OnMouseUp(screen({60,450}),0);
    Check(created==1&&createdTool==Tool::Ink&&!createdPoints.empty(),"a pen tap must produce an editable dot");
    canvas.OnMouseDown(screen({60,470}),1);canvas.OnMouseMove(screen({240,470}),1);canvas.OnMouseUp(screen({240,470}),0);
    Check(created==2&&createdPoints.back().x>239,"horizontal freehand stroke was discarded");
    canvas.EditingTool(Tool::Rectangle);canvas.OnMouseDown(screen({300,400}),1);canvas.OnMouseMove(screen({430,490}),1);
    canvas.EditingTool(Tool::Select);canvas.OnMouseUp(screen({430,490}),0);Check(created==2,"cancelled drawing mutated the PDF");
    std::vector<HighlightRequest> requests;canvas.request_highlight=[&](HighlightRequest q){requests.push_back(q);};canvas.EditingTool(Tool::Highlight);
    canvas.OnMouseDown(screen({60,50}),1);canvas.OnMouseMove(screen({270,70}),1);
    Check(requests.size()>=2&&requests.front().cancelled->load(),"obsolete highlight work not cancelled");
    const std::vector<Quad> marks{{{60,50},{150,50},{60,64},{150,64}},{{60,70},{250,70},{60,84},{250,84}}};
    canvas.AcceptHighlight(requests.back(),marks);Check(canvas.highlight_preview_.size()==2,"multi-line preview did not arrive");
    canvas.OnMouseUp(screen({270,70}),0);Check(createdTool==Tool::Highlight&&createdPoints.size()==2,"highlight lost selection endpoints");
    canvas.AcceptHighlight(requests.back(),marks);Check(!canvas.dragging_,"late preview restarted a finished gesture");
    canvas.OnMouseDown(screen({50,500}),1);canvas.area_highlight_=true;canvas.OnMouseMove(screen({180,560}),1);canvas.OnMouseUp(screen({180,560}),0);
    Check(createdTool==Tool::Highlight&&createdPoints.empty(),"area highlight was incorrectly sent as text selection");

    // Eight independent axes/anchors, not just eight drawn handles.
    canvas.Draft({});canvas.DocumentPages({{595,842,0,0}},8);canvas.Arrange({0,0,900,700});canvas.GoTo(0);canvas.EditingTool(Tool::Select);
    Annotation text;text.id=31;text.type=Tool::Text;text.bounds={140,240,180,75};text.fontSize=18;
    auto isClose=[](float a,float b){return std::abs(a-b)<.12f;};
    for(int i=0;i<8;++i){
        canvas.Selection(0,{text},text.id);const auto frame=canvas.ScreenRect(0,text.bounds).Inset(-6,-6);
        const lg::Point grips[]={{frame.x,frame.y},{frame.x+frame.w/2,frame.y},{frame.Right(),frame.y},
            {frame.x,frame.y+frame.h/2},{frame.Right(),frame.y+frame.h/2},{frame.x,frame.Bottom()},{frame.x+frame.w/2,frame.Bottom()},{frame.Right(),frame.Bottom()}};
        const bool left=i==0||i==3||i==5,top=i<=2,vertical=i==1||i==6,horizontal=i==3||i==4;
        auto expectedCursor=vertical?lg::CursorShape::SizeNS:horizontal?lg::CursorShape::SizeWE:(i==0||i==7)?lg::CursorShape::SizeNWSE:lg::CursorShape::SizeNESW;
        Check(canvas.CursorAt(grips[i])==expectedCursor,"native eight-way cursor is wrong");
        if(vertical)Check(canvas.CursorAt(grips[i])==lg::CursorShape::SizeNS,"vertical fallback cursor must not be horizontal");
        const float scale=canvas.layout_[0].scale;
        const lg::Point to{grips[i].x+(vertical?0:left?-24:24)*scale,grips[i].y+(horizontal?0:top?-18:18)*scale};
        committed={};canvas.update_annotation=[&](int,Annotation value){committed=value;};
        canvas.OnMouseDown(grips[i],1);
        Check(canvas.CursorAt({-20,-20})==expectedCursor,"resize cursor changed while captured outside canvas");
        canvas.OnMouseUp(to,0);
        Check(isClose(committed.bounds.w,text.bounds.w+(vertical?0:24)),"resize changed the wrong width axis");
        Check(isClose(committed.bounds.h,text.bounds.h+(horizontal?0:18)),"resize changed the wrong height axis");
        Check(isClose(committed.bounds.x,text.bounds.x-(left?24:0)),"resize moved opposite horizontal anchor");
        Check(isClose(committed.bounds.y,text.bounds.y-(top?18:0)),"resize moved opposite vertical anchor");
        Check(committed.fixedTextBox&&isClose(committed.fontSize,18),"text resize must lock frame without scaling font size");
    }
    // Even very small old frames retain the unaffected dimension.
    text.bounds.w=16;text.bounds.h=12;canvas.Selection(0,{text},text.id);
    auto tiny=canvas.ScreenRect(0,text.bounds).Inset(-6,-6);auto bottom=lg::Point{tiny.x+tiny.w/2,tiny.Bottom()};
    canvas.OnMouseDown(bottom,1);canvas.OnMouseUp({bottom.x,bottom.y+40},0);
    Check(isClose(committed.bounds.w,16),"top/bottom handle widened a narrow legacy frame");
    text.bounds={140,240,180,75};canvas.Draft(text,0);
    bool draftResized=false;int draftChanges=0;
    canvas.draft_resized=[&](Rect bounds,bool resized){++draftChanges;draftResized=resized;auto next=text;next.bounds=bounds;next.fixedTextBox=resized;canvas.Draft(next,0);};
    auto draftFrame=canvas.ScreenRect(0,text.bounds).Inset(-6,-6);bottom={draftFrame.x+draftFrame.w/2,draftFrame.Bottom()};
    canvas.OnMouseDown(bottom,1);canvas.OnMouseUp({bottom.x,bottom.y+35},0);
    Check(draftChanges==1&&draftResized&&canvas.draft_->bounds.h>text.bounds.h,"draft vertical resize not committed safely");
    canvas.Draft(text,0);auto inner=canvas.ScreenRect(0,text.bounds);lg::Point border{inner.x+inner.w*.25f,inner.y-6};
    canvas.OnMouseDown(border,1);canvas.OnMouseUp({border.x+20,border.y+10},0);
    Check(draftChanges==2&&!draftResized&&!canvas.draft_->fixedTextBox,"moving draft incorrectly locked its height");
    canvas.Draft({});canvas.EditingTool(Tool::Text);canvas.Selection(0,{text},-1);
    int directEdits=0,newTexts=0,commits=0;Point caret{};
    canvas.create_annotation=[&](int,Tool,Rect,std::vector<Point>){++newTexts;};
    canvas.edit_text=[&](int page,int id,Point point){Check(page==0&&id==text.id,"wrong direct-edit target");++directEdits;caret=point;canvas.Draft(text,0);};
    inner=canvas.ScreenRect(0,text.bounds);lg::Point click{inner.x+10,inner.y+10};
    canvas.OnMouseDown(click,1);canvas.OnMouseUp(click,0);
    Check(directEdits==0&&newTexts==0,"single click must select existing text without editing or overlay creation");
    canvas.OnMouseDoubleClick(click);
    Check(directEdits==1&&newTexts==0,"double click did not enter the existing text draft");
    Check(caret.x>text.bounds.x&&caret.y>text.bounds.y,"double click did not retain caret position");
    canvas.commit_text=[&]{++commits;canvas.Draft({});};
    canvas.OnMouseDown(screen({500,700}),1);canvas.OnMouseUp(screen({500,700}),0);
    Check(commits==1&&newTexts==0,"blank click did not commit exactly once");
    // Both user tool states enter the same page editor. Other tools, hidden
    // views and disabled/locked annotations must not leak into that path.
    canvas.Draft({});text.readOnly=false;
    for(auto tool:{Tool::Select,Tool::Text}){
        canvas.EditingTool(tool);canvas.Selection(0,{text},text.id);
        const int count=directEdits;const float zoom=canvas.ActualZoom(),scroll=canvas.scroll_;
        canvas.OnMouseDoubleClick(click);
        Check(directEdits==count+1&&canvas.draft_.has_value(),"Select/Text double-click paths disagree");
        Check(canvas.tool_==tool&&canvas.ActualZoom()==zoom&&canvas.scroll_==scroll,"double-click entry reset tool, zoom or scroll");
        canvas.Draft({});
    }
    const int beforeIgnored=directEdits;
    canvas.EditingTool(Tool::Rectangle);canvas.OnMouseDoubleClick(click);
    canvas.EditingTool(Tool::Select);canvas.Editable(false);canvas.OnMouseDoubleClick(click);canvas.Editable(true);
    Check(directEdits==beforeIgnored,"unrelated or disabled tool entered text editing");
    canvas.EditingTool(Tool::Text);
    text.readOnly=true;canvas.Selection(0,{text},-1);canvas.OnMouseDown(click,1);canvas.OnMouseUp(click,0);
    Check(directEdits==beforeIgnored&&newTexts==0,"locked text was edited or covered by a new box");

    canvas.Draft({});canvas.EditingTool(Tool::Select);canvas.FitPage();canvas.GoTo(0);
    const float entryZoom=canvas.zoom_,entryScroll=canvas.scroll_;
    canvas.FocusText(0,{140,240,180,75});
    Check(canvas.zoom_==entryZoom&&canvas.scroll_==entryScroll,"visible text edit must not change zoom or scroll");
    canvas.Zoom(2);canvas.Scroll(500,false);const float scrolledZoom=canvas.zoom_;
    canvas.FocusText(0,{60,70,160,60});const auto revealed=canvas.ScreenRect(0,{60,70,160,60});
    Check(canvas.zoom_==scrolledZoom&&revealed.y>=canvas.absolute_.y&&revealed.y<canvas.absolute_.Bottom(),"offscreen text was not revealed without a zoom change");

    // 适合宽度：页面宽度贴合视口（留边距），不受高度约束；之后 Ctrl+0 回到整页适配。
    PdfCanvas reader;std::vector<TileRequest> order;int changed=-1;
    reader.request_tile=[&](TileRequest t){order.push_back(t);};reader.page_changed=[&](int p){changed=p;};
    reader.DocumentPages(std::vector<PageInfo>(20,{595,842,0,0}),3);reader.Arrange({0,0,900,700});
    reader.FitWidth();
    Check(reader.FitMode()==PdfCanvas::Fit::Width&&std::abs(reader.layout_[0].rect.w-848)<1,"fit width does not fill the viewport");
    Check(reader.layout_[0].rect.h>700,"fit width still constrained by page height");
    reader.FitPage();Check(reader.layout_[0].rect.h<=660.1f,"fit page after fit width overflowed");
    // 整页适配时 PageDown/PageUp 按页翻，到末页不越界。
    reader.GoTo(0);reader.OnKey(VK_NEXT);for(int i=0;i<120;++i)reader.OnAnimate(1.0f/60);
    Check(changed==1&&std::abs(reader.scroll_-(reader.layout_[1].rect.y-16))<1,"PageDown did not flip to the next page");
    reader.OnKey(VK_PRIOR);for(int i=0;i<120;++i)reader.OnAnimate(1.0f/60);
    Check(changed==0&&reader.scroll_<1,"PageUp did not flip back");
    reader.GoTo(19);reader.OnKey(VK_NEXT);Check(reader.current_page_==19,"page flip passed the last page");
    // 瓦片优先级：屏幕内的瓦片先于预取边距提交。
    reader.ActualSize();reader.Zoom(3);order.clear();reader.tiles_.clear();
    for(auto& [key,token]:reader.pending_){(void)key;token->Cancel();}reader.pending_.clear();reader.RequestVisible();
    Check(order.size()>1,"zoomed page produced too few tiles");
    auto onScreen=[&](const TileRequest& t){const auto r=reader.ScreenRect(t.key.page,t.clip);return r.Bottom()>=reader.absolute_.y&&r.y<=reader.absolute_.Bottom();};
    bool sawOff=false,ordered=true;for(const auto& t:order){if(!onScreen(t))sawOff=true;else if(sawOff)ordered=false;}
    Check(ordered,"prefetch tiles were requested before visible tiles");
    // 搜索：全部结果保存，当前结果不在视口时才滚动。
    reader.FitPage();reader.GoTo(0);
    reader.SearchResults({{0,{50,50,40,12}},{5,{80,300,40,12}},{12,{80,700,40,12}}},1);
    Check(reader.search_hits_.size()==3&&reader.search_current_==1&&reader.search_&&reader.search_->page==5,"search results not stored");
    const auto shown=reader.ScreenRect(5,{80,300,40,12});
    Check(shown.y>=reader.absolute_.y&&shown.Bottom()<=reader.absolute_.Bottom(),"current search hit not revealed");
    const float kept=reader.scroll_;reader.SearchResults(reader.search_hits_,1);Check(reader.scroll_==kept,"visible search hit scrolled again");
    reader.DocumentPages(std::vector<PageInfo>(20,{595,842,0,0}),4);Check(reader.search_hits_.empty(),"stale search hits survived a document change");

    // 文字选择：拖动按文字流请求高亮，松手后保留（最终请求不被取消），单击空白清除；Ctrl+C 复制选中内容。
    {
        PdfCanvas sel;std::vector<HighlightRequest> asks;std::vector<PdfCanvas::TextSelection> copies;std::vector<Rect> areas;int changes=0;
        sel.request_tile=[](TileRequest){};sel.request_highlight=[&](HighlightRequest q){asks.push_back(q);};
        sel.copy_selection=[&](PdfCanvas::TextSelection t){copies.push_back(t);};sel.text_selection=[&](int,Rect r){areas.push_back(r);};
        sel.selection_changed=[&](PdfCanvas::TextSelection){++changes;};
        sel.DocumentPages({{595,842,0,0}},9);sel.Arrange({0,0,900,700});sel.GoTo(0);sel.EditingTool(Tool::Select);
        auto at=[&](Point p){auto r=sel.ScreenRect(0,{p.x,p.y,0,0});return lg::Point{r.x,r.y};};
        sel.OnMouseDown(at({80,100}),1);sel.OnMouseMove(at({300,140}),1);
        Check(!asks.empty()&&asks.back().page==0,"text drag must request flow highlight");
        sel.OnMouseUp(at({300,140}),0);
        Check(!asks.back().cancelled->load(),"final selection request must survive mouse-up");
        sel.AcceptHighlight(asks.back(),{{{80,100},{300,100},{80,112},{300,112}}});
        Check(sel.HasTextSelection()&&sel.Selected().quads.size()==1,"selection must persist after release");
        Check(changes>0,"selection change was not reported");
        Check(areas.empty(),"flow selection must not fall back to area copy");
        sel.copy_selection(sel.Selected());Check(copies.size()==1&&copies[0].page==0,"copy callback");
        sel.OnMouseDown(at({500,700}),1);sel.OnMouseUp(at({500,700}),0);
        Check(!sel.HasTextSelection(),"click on empty space must clear the selection");
        // 过期请求（文档变更后）被忽略。
        sel.OnMouseDown(at({80,100}),1);sel.OnMouseMove(at({300,140}),1);sel.OnMouseUp(at({300,140}),0);
        const auto stale=asks.back();sel.DocumentPages({{595,842,0,0}},10);sel.AcceptHighlight(stale,{{{1,1},{2,1},{1,2},{2,2}}});
        Check(!sel.HasTextSelection(),"stale highlight reply applied after document change");
    }
    // 链接：可见页请求链接；悬停变手形并报告目标；单击（不拖动）激活，拖动不激活。
    {
        PdfCanvas lk;std::vector<std::pair<int,uint64_t>> linkAsks;std::vector<Link> activated;const Link* hovered=nullptr;int hovers=0;
        lk.request_tile=[](TileRequest){};lk.request_links=[&](int p,uint64_t g){linkAsks.push_back({p,g});};
        lk.activate_link=[&](Link l){activated.push_back(l);};lk.link_hover=[&](const Link* l){hovered=l;++hovers;};
        lk.request_highlight=[](HighlightRequest){};
        lk.DocumentPages(std::vector<PageInfo>(5,{612,792,0,0}),21);lk.Arrange({0,0,900,700});lk.GoTo(0);lk.EditingTool(Tool::Select);
        Check(!linkAsks.empty()&&linkAsks.front().first==0&&linkAsks.front().second==21,"visible page links not requested");
        const size_t asked=linkAsks.size();lk.RequestVisible();Check(linkAsks.size()==asked,"links requested twice for the same page");
        Link innerLink;innerLink.bounds={70,118,190,20};innerLink.page=2;innerLink.targetY=372;
        lk.AcceptLinks(0,21,{innerLink});
        auto at=[&](Point p){auto r=lk.ScreenRect(0,{p.x,p.y,0,0});return lg::Point{r.x-lk.absolute_.x,r.y-lk.absolute_.y};};
        lk.OnMouseMove(at({100,128}),0);
        Check(hovered&&hovered->page==2&&hovers==1,"link hover not reported");
        Check(lk.CursorAt(at({100,128}))==lg::CursorShape::Hand,"link cursor must be a hand");
        lk.OnMouseMove(at({400,400}),0);Check(hovered==nullptr&&hovers==2,"leaving a link must clear the hover");
        lk.OnMouseDown(at({100,128}),1);lk.OnMouseUp(at({100,128}),0);
        Check(activated.size()==1&&activated[0].page==2,"link click not activated");
        lk.OnMouseDown(at({100,128}),1);lk.OnMouseMove(at({240,160}),1);lk.OnMouseUp(at({240,160}),0);
        Check(activated.size()==1,"dragging from a link must select text, not follow it");
        lk.AcceptLinks(0,20,{innerLink});lk.DocumentPages(std::vector<PageInfo>(5,{612,792,0,0}),22);
        Check(lk.LinkAt(0,{100,128})==nullptr,"links from an old document version survived");
        // 跳转到目标纵坐标（适合宽度时生效）。
        lk.FitWidth();lk.GoToPoint(2,372);
        const auto target=lk.ScreenRect(2,{0,372,0,0});
        Check(lk.current_page_==2&&target.y>=lk.absolute_.y&&target.y<lk.absolute_.y+80,"link target position not placed near the top");
    }
    // 页面配色：白纸映射到纸色/深色，黑字映射到深字/浅字；切换配色丢弃旧瓦片并按新配色重新请求。
    {
        Check(ToneColor(PageTone::Normal,0xffffff)==0xffffff,"normal tone is identity");
        Check(ToneColor(PageTone::Sepia,0xffffff)==kSepiaPaper&&ToneColor(PageTone::Sepia,0)==0,"sepia maps paper and keeps ink");
        const auto night=ToneColor(PageTone::Night,0xffffff),ink=ToneColor(PageTone::Night,0);
        Check((night&0xff)==kNightPaper&&(ink&0xff)==kNightInk,"night inverts within a soft range");
        const auto red=ToneColor(PageTone::Night,0xd33445);
        Check(((red>>16)&0xff)>((red>>8)&0xff)+60&&((red>>16)&0xff)>(red&0xff)+60,"night must keep hue (red stays red)");
        std::vector<unsigned char> px{255,255,255,255,0,0,0,255};ApplyTone(PageTone::Night,px,2,1,8);
        Check(px[0]==kNightPaper&&px[4]==kNightInk&&px[3]==255&&px[7]==255,"bitmap tone keeps alpha");
        PdfCanvas tc;std::vector<TileRequest> asks;tc.request_tile=[&](TileRequest t){asks.push_back(t);};
        tc.DocumentPages({{595,842,0,0}},41);tc.Arrange({0,0,900,700});
        Check(!asks.empty()&&asks.back().tone==PageTone::Normal,"tiles default to normal tone");
        const auto old=asks.back();asks.clear();tc.Tone(PageTone::Night);
        Check(!asks.empty()&&asks.back().tone==PageTone::Night&&old.cancelled->load(),"tone change must cancel and re-request");
        tc.AcceptTile(old,{});Check(tc.tiles_.empty(),"tile rendered with the previous tone was accepted");
    }
    // 双页：封面单独放右侧，其后两两成行；同一行的两页顶部对齐、互不重叠；翻页按行跳。
    {
        PdfCanvas sp;sp.request_tile=[](TileRequest){};
        sp.DocumentPages(std::vector<PageInfo>(5,{595,842,0,0}),61);sp.Arrange({0,0,1200,800});
        sp.Spread(true,true);
        const auto& L=sp.layout_;
        Check(L.size()==5&&L[0].row==0&&L[1].row==1&&L[2].row==1&&L[3].row==2&&L[4].row==2,"cover spread rows");
        Check(L[0].rect.x>600&&std::abs(L[1].rect.y-L[2].rect.y)<.5f&&L[1].rect.Right()<=L[2].rect.x,"spread pages side by side");
        Check(L[1].rect.h<=800-40+1,"fit page applies to the spread height");
        sp.GoTo(0);sp.StepPage(1);Check(sp.CurrentPage()==1,"step from cover to first spread");
        sp.StepPage(1);Check(sp.CurrentPage()==3,"step moves one spread");
        sp.Spread(true,false);
        Check(sp.layout_[0].row==0&&sp.layout_[1].row==0&&sp.layout_[4].row==2&&sp.layout_[4].rect.x<600,"no-cover spread and trailing single page on the left");
        sp.Spread(false);Check(sp.layout_[1].rect.y>sp.layout_[0].rect.Bottom(),"back to single column");
    }
    // 页面视图右键：先选中光标下的页面，再弹出菜单。
    {
        PdfCanvas pv(PdfCanvas::View::Pages);pv.request_tile=[](TileRequest){};int menuPage=-2;
        pv.page_menu=[&](lg::Point,int p){menuPage=p;};
        pv.DocumentPages(std::vector<PageInfo>(6,{595,842,0,0}),51);pv.Arrange({0,0,900,700});
        const auto cell=pv.layout_[2].rect;
        Check(pv.ShowContextMenu({cell.x+cell.w/2,cell.y+cell.h/2}),"page menu handled");
        Check(menuPage==2&&pv.SelectedPages()==std::vector<int>{2},"right-click must select the page under the cursor");
        pv.SelectedPages({1,2});pv.ShowContextMenu({cell.x+cell.w/2,cell.y+cell.h/2});
        Check(pv.SelectedPages().size()==2,"right-click inside a multi-selection keeps it");
    }
    // 网格拖动重排：超过阈值才浮起；浮起页跟手、其余页按预览顺序缓动让位；松手提交并本地换号，瓦片随页走；Esc / 被拒绝时退回。
    {
        PdfCanvas pv(PdfCanvas::View::Pages);pv.request_tile=[](TileRequest){};
        std::vector<int> got,gotSelected;int gotCurrent=-1,calls=0;bool accept=true;
        pv.reorder_pages=[&](std::vector<int> order,std::vector<int> selected,int current){++calls;got=order;gotSelected=selected;gotCurrent=current;return accept;};
        pv.DocumentPages(std::vector<PageInfo>(8,{595,842,0,0}),71);pv.Arrange({0,0,900,700});
        Check(pv.grid_columns_==4&&pv.grid_rows_.size()==2,"grid columns and rows");
        auto center=[&](int page,float fx=.5f){const auto r=pv.layout_[page].rect;return lg::Point{r.x+r.w*fx,r.y+r.h*.5f};};
        const auto first=pv.layout_[0].rect;
        PdfCanvas::Tile tile;tile.request.key={0,28,0,0,-1,71,false};pv.tiles_.emplace(tile.request.key,tile);
        pv.OnMouseDown(center(0),1);pv.OnMouseMove({center(0).x+2,center(0).y},1);
        Check(!pv.page_drag_.active&&pv.order_.empty(),"a tiny movement is still a click");
        const auto target=center(2,.75f);pv.OnMouseMove(target,1);
        Check(pv.page_drag_.active&&pv.order_==std::vector<int>{1,2,0,3,4,5,6,7},"preview order follows the cursor");
        Check(std::abs(pv.layout_[1].rect.x-first.x)<.5f,"neighbour target moves into the vacated cell");
        Check(std::abs(pv.shown_[1].x-pv.layout_[1].rect.x)>10,"neighbours ease instead of jumping");
        Check(std::abs(pv.shown_[0].x+pv.shown_[0].w*.5f-target.x)<1&&std::abs(pv.shown_[0].y+pv.shown_[0].h*.5f-target.y)<1,"lifted card stays under the cursor");
        Check(pv.layout_[0].label==L"3"&&pv.layout_[1].label==L"1","labels preview the new numbering");
        pv.OnMouseUp(target,0);
        Check(calls==1&&got==std::vector<int>{1,2,0,3,4,5,6,7}&&gotSelected==std::vector<int>{2}&&gotCurrent==2,"drop commits the new order");
        Check(pv.SelectedPages()==std::vector<int>{2}&&pv.CurrentPage()==2&&!pv.page_drag_.active,"moved page stays selected");
        Check(pv.tiles_.size()==1&&pv.tiles_.begin()->first.page==2&&pv.tiles_.begin()->second.request.key.page==2,"tiles follow their page");
        Check(pv.motion_&&pv.Lifted(2),"dropped page flies into its slot");
        for(int i=0;i<180;++i)pv.OnAnimate(1.0f/60);
        Check(!pv.motion_&&pv.lifted_.empty()&&pv.lift_==0,"drop animation settles");
        for(int i=0;i<8;++i)Check(std::abs(pv.shown_[i].x-pv.layout_[i].rect.x)<.5f&&std::abs(pv.shown_[i].y-pv.layout_[i].rect.y)<.5f,"every page rests in its cell");
        // 多选整组拖动：不连续的选中页聚拢成组，插到目标之后，保持原相对顺序。
        pv.SelectedPages({0,5});pv.OnMouseDown(center(5),1);
        Check(pv.SelectedPages().size()==2,"pressing a selected page keeps the multi-selection");
        pv.OnMouseMove({center(5).x+20,center(5).y},1);Check(pv.page_drag_.active&&pv.page_drag_.group==std::vector<int>{0,5},"group drag");
        pv.OnMouseMove(center(7,.8f),1);
        Check(pv.order_==std::vector<int>{1,2,3,4,6,7,0,5},"group lands after the target");
        pv.OnMouseUp(center(7,.8f),0);
        Check(got==std::vector<int>{1,2,3,4,6,7,0,5}&&gotSelected==std::vector<int>{6,7},"group order committed");
        for(int i=0;i<180;++i)pv.OnAnimate(1.0f/60);
        // Esc 取消：不提交，顺序复原，页面退回。
        const int callsBefore=calls;pv.SelectedPages({3});pv.OnMouseDown(center(3),1);pv.OnMouseMove(center(0,.2f),1);
        Check(pv.page_drag_.active&&!pv.order_.empty(),"drag before cancel");
        Check(pv.OnKey(VK_ESCAPE)&&!pv.page_drag_.active&&pv.order_.empty(),"Esc cancels the drag");
        pv.OnMouseMove(center(1),1);pv.OnMouseUp(center(1),0);
        Check(calls==callsBefore&&!pv.page_drag_.active,"cancelled drag never commits or restarts");
        for(int i=0;i<180;++i)pv.OnAnimate(1.0f/60);
        Check(std::abs(pv.shown_[3].x-pv.layout_[3].rect.x)<.5f,"cancelled page returns home");
        pv.SelectedPages({3});pv.OnMouseDown(center(3),1);pv.OnMouseMove(center(0,.2f),1);pv.CancelPageDrag();
        Check(!pv.page_drag_.active&&pv.order_.empty()&&calls==callsBefore,"window-level Esc cancels the drag");
        pv.OnMouseUp(center(0,.2f),0);pv.SelectedPages({3});pv.OnMouseDown(center(3),1);pv.OnMouseMove(center(0,.2f),1);pv.EditingTool(Tool::Select);
        Check(!pv.page_drag_.active&&pv.order_.empty(),"tool changes never strand a lifted page");
        pv.OnMouseUp(center(0,.2f),0);for(int i=0;i<180;++i)pv.OnAnimate(1.0f/60);
        // 被拒绝（例如正忙）：不本地换号。
        accept=false;pv.SelectedPages({1});pv.OnMouseDown(center(1),1);pv.OnMouseMove(center(4,.8f),1);pv.OnMouseUp(center(4,.8f),0);
        Check(calls==callsBefore+1&&pv.order_.empty()&&pv.layout_[1].label==L"2","refused reorder leaves the order intact");
        // 另一视图的预排：页面几何、选择与瓦片同步换号。
        PdfCanvas side(PdfCanvas::View::Thumbnails);side.request_tile=[](TileRequest){};
        std::vector<PageInfo> mixed(4,{595,842,0,0});mixed[3]={1190,842,0,0};
        side.DocumentPages(mixed,72);side.Arrange({0,0,200,700});side.SelectedPages({3});
        side.PreviewOrder({3,0,1,2});
        Check(side.pages_[0].width==1190&&side.SelectedPages()==std::vector<int>{0},"preview order remaps geometry and selection");
        Check(side.grid_columns_==1,"sidebar is a single column");
        side.PreviewOrder({0,0,1,2});Check(side.pages_[0].width==1190,"invalid permutations are ignored");
    }
    // 侧栏缩略图：单击可见的缩略图不滚动；不在视口内时只滚最短距离。
    {
        PdfCanvas side(PdfCanvas::View::Thumbnails);side.request_tile=[](TileRequest){};
        side.DocumentPages(std::vector<PageInfo>(40,{595,842,0,0}),73);side.Arrange({0,0,200,700});
        side.GoTo(1);Check(side.target_scroll_==0,"visible thumbnail does not scroll");
        side.GoTo(5);const float need=side.layout_[5].rect.Bottom()+36-700;
        Check(std::abs(side.target_scroll_-need)<.5f,"minimal scroll brings the thumbnail into view");
        for(int i=0;i<120;++i)side.OnAnimate(1.0f/60);Check(std::abs(side.scroll_-need)<.5f,"sidebar scroll eases into place");
        side.GoTo(39);Check(side.scroll_==side.target_scroll_&&side.scroll_>need,"far jumps land immediately");
    }
    if(GetEnvironmentVariableW(L"LPDF_CANVAS_BENCH",nullptr,0)){
        PdfCanvas side(PdfCanvas::View::Thumbnails);side.request_tile=[](TileRequest){};
        side.DocumentPages(std::vector<PageInfo>(10000,{595,842,0,0}),76);side.Arrange({0,0,220,700});
        std::vector<double> samples;uint64_t checksum=0;
        for(int round=0;round<11;++round){
            side.GoTo(5000);
            const auto start=std::chrono::steady_clock::now();
            for(int i=0;i<500;++i){
                side.target_scroll_=side.scroll_+100.f;side.OnAnimate(1.f/60);
                checksum+=side.visible_.front();
            }
            samples.push_back(std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count()/500);
        }
        std::sort(samples.begin(),samples.end());
        std::cout<<"thumbnail_10k_scroll_step_median_us="<<samples[5]<<" checksum="<<checksum<<std::endl;
    }
    // 长文档中，按行定位仍须保留每一张与预取带相交的纸，包含同一行内高度不同的页面。
    for(auto view:{PdfCanvas::View::Thumbnails,PdfCanvas::View::Pages}){
        PdfCanvas grid(view);grid.request_tile=[](TileRequest){};
        std::vector<PageInfo> pages(10003,{595,842,0,0});
        for(size_t i=0;i<pages.size();i+=3)pages[i].height=220;
        grid.DocumentPages(std::move(pages),74);
        grid.Arrange({0,0,view==PdfCanvas::View::Thumbnails?220.f:900.f,700});
        const auto& mid=grid.layout_[5010].rect;
        for(float y:{0.f,mid.y+180.f,mid.Bottom()+185.f,grid.content_height_-700.f}){
            grid.scroll_=grid.target_scroll_=y;grid.RequestVisible();
            std::vector<int> expected;
            for(int i=0;i<static_cast<int>(grid.layout_.size());++i){
                const auto& cell=grid.layout_[i].rect;
                if(cell.Bottom()>=y-180.f&&cell.y<=y+700.f+180.f)expected.push_back(i);
            }
            Check(grid.visible_==expected,"grid prefetch range differs from a full scan");
        }
        // 动画中实际位置可能远离目标行，不可漏掉仍在屏内或浮起的页。
        grid.motion_=true;grid.shown_[0].y=grid.scroll_;grid.lifted_={1};grid.RequestVisible();
        Check(grid.visible_.size()>2&&grid.visible_[0]==0&&grid.visible_[1]==1,"lost moving or lifted page");
    }
    {
        lg::rt::Tree tree;tree.SetClientSize({220,700});
        auto& side=tree.EmplaceRoot<PdfCanvas>(PdfCanvas::View::Thumbnails);side.request_tile=[](TileRequest){};
        side.DocumentPages(std::vector<PageInfo>(1000,{595,842,0,0}),75);tree.Layout();
        side.OnMouseMove({110,80},0);side.OnAnimate(1.f/60);tree.TakeDirty();
        side.OnMouseMove({111,81},0);
        Check(!tree.HasDirty()&&side.hover_mix_.size()==1,"same thumbnail hover invalidated the grid");
        side.OnMouseLeave();for(int i=0;i<60;++i)side.OnAnimate(1.f/60);
        Check(side.hover_mix_.empty(),"faded thumbnail hover did not retire");
    }
    // 阅读位置：记录页码 + 页内偏移 + 缩放方式；未布局时暂存，布局后恢复。
    {
        PdfCanvas va;va.request_tile=[](TileRequest){};
        va.DocumentPages(std::vector<PageInfo>(30,{595,842,0,0}),31);va.Arrange({0,0,900,700});
        va.FitWidth();va.GoToPoint(12,300);const auto saved=va.CurrentView();
        Check(saved.page==12&&saved.fit==PdfCanvas::Fit::Width&&std::abs(saved.offset-(300-8/va.layout_[12].scale))<1,"current view offset");
        PdfCanvas b;b.request_tile=[](TileRequest){};
        b.DocumentPages(std::vector<PageInfo>(30,{595,842,0,0}),32);b.RestoreView(saved);
        Check(b.CurrentView().page==12,"pending view must be reported before layout");
        b.Arrange({0,0,900,700});
        const auto restored=b.CurrentView();
        Check(restored.page==12&&restored.fit==PdfCanvas::Fit::Width&&std::abs(restored.offset-saved.offset)<1,"view not restored after layout");
        PdfCanvas::ViewState custom{7,120,PdfCanvas::Fit::None,1.5f};b.RestoreView(custom);
        Check(std::abs(b.ActualZoom()-1.5f)<.01f&&b.current_page_==7&&std::abs(b.CurrentView().offset-120)<1,"custom zoom view");
        PdfCanvas::ViewState bogus{999,-5,PdfCanvas::Fit::Page,NAN};b.RestoreView(bogus);
        Check(b.current_page_==29,"out-of-range page must clamp");
    }

    // 表单字段：单击触发 activate_field 且优先于同位置的链接；拖动不触发；只读字段不可点；新文档版本清除字段缓存。
    {
        PdfCanvas f;f.request_tile=[](TileRequest){};
        f.DocumentPages({{595,842,0,0}},50);f.Arrange({0,0,900,700});f.GoTo(0);f.EditingTool(Tool::Select);
        auto at=[&](Point p){auto r=f.ScreenRect(0,{p.x,p.y,0,0});return lg::Point{r.x,r.y};};
        FormField fill;fill.id=31;fill.page=0;fill.type=FieldType::Text;fill.name=L"name";fill.bounds={100,300,200,20};
        FormField locked=fill;locked.id=32;locked.readOnly=true;locked.bounds={100,340,200,20};
        FormField sig;sig.id=33;sig.page=0;sig.type=FieldType::Signature;sig.bounds={100,400,200,40};
        Link link;link.bounds={100,300,200,60};link.page=0;
        int activated=-1,followed=0;
        f.activate_field=[&](int page,FormField field){if(page==0)activated=field.id;};
        f.activate_link=[&](Link){++followed;};
        f.AcceptLinks(0,50,{link},{fill,locked,sig});
        f.OnMouseMove(at({150,310}),0);
        Check(f.hover_field_==31,"hovering a fillable field");
        f.OnMouseDown(at({150,310}),1);f.OnMouseUp(at({150,310}),0);
        Check(activated==31&&followed==0,"click must fill the field, not follow the overlapping link");
        activated=-1;f.OnMouseDown(at({150,310}),1);f.OnMouseMove(at({260,500}),1);f.OnMouseUp(at({260,500}),0);
        Check(activated==-1,"a drag must not activate the field");
        f.OnMouseMove(at({150,350}),0);Check(f.hover_field_<0,"read-only field is not clickable");
        f.OnMouseDown(at({150,350}),1);f.OnMouseUp(at({150,350}),0);
        Check(activated==-1&&followed==1,"read-only field falls through to the link");
        f.OnMouseDown(at({150,420}),1);f.OnMouseUp(at({150,420}),0);
        Check(activated==33,"unsigned signature field is clickable");
        const auto box=f.FieldScreenRect(0,fill.bounds);
        Check(box.w>100&&box.h>5,"field screen rectangle");
        f.DocumentPages({{595,842,0,0}},51);
        f.OnMouseMove(at({150,310}),0);activated=-1;
        Check(f.hover_field_<0,"stale fields must not survive a new document generation");
        f.OnMouseDown(at({150,310}),1);f.OnMouseUp(at({150,310}),0);
        Check(activated==-1,"stale field must not be activated");
        f.HighlightFields(false);Check(!f.HighlightFields(),"highlight toggle");
    }
    // 涂黑模式：拖动新增标记、单击标记删除、Delete 删除悬停标记、Esc 先取消拖动再退出；涂黑模式下不触发表单字段。
    {
        PdfCanvas g;g.request_tile=[](TileRequest){};
        g.DocumentPages({{595,842,0,0}},60);g.Arrange({0,0,900,700});g.GoTo(0);g.EditingTool(Tool::Select);
        auto at=[&](Point p){auto r=g.ScreenRect(0,{p.x,p.y,0,0});return lg::Point{r.x,r.y};};
        std::vector<std::pair<int,Rect>> added;std::vector<size_t> removed;int escapes=0,fields=0;
        g.redact_add=[&](int page,Rect r){added.push_back({page,r});};
        g.redact_remove=[&](size_t i){removed.push_back(i);};
        g.redact_escape=[&]{++escapes;};
        g.activate_field=[&](int,FormField){++fields;};
        FormField fill;fill.id=41;fill.page=0;fill.type=FieldType::Text;fill.bounds={100,100,200,40};
        g.AcceptLinks(0,60,{},{fill});
        g.RedactMode(true);Check(g.RedactMode(),"redaction mode on");
        g.OnMouseDown(at({110,110}),1);g.OnMouseMove(at({250,130}),1);g.OnMouseUp(at({250,130}),0);
        Check(added.size()==1&&added[0].first==0,"drag adds a redaction mark");
        Check(std::abs(added[0].second.x-110)<2&&std::abs(added[0].second.w-140)<2&&std::abs(added[0].second.h-20)<2,"mark rectangle follows the drag");
        Check(fields==0,"redaction mode must not fill form fields");
        g.OnMouseDown(at({250,130}),1);g.OnMouseMove(at({110,110}),1);g.OnMouseUp(at({110,110}),0);
        Check(added.size()==2&&std::abs(added[1].second.x-110)<2,"reverse drag is normalized");
        g.OnMouseDown(at({100,300}),1);g.OnMouseMove(at({180,5000}),1);g.OnMouseUp(at({180,5000}),0);
        Check(added.size()==3&&added[2].second.y+added[2].second.h<=842.5f,"drag is clamped to the page");
        g.RedactMarks({{0,{300,300,100,50}},{0,{320,320,20,20}}});
        g.OnMouseMove(at({330,330}),0);Check(g.redact_hover_==1,"topmost mark is hovered");
        g.OnMouseDown(at({330,330}),1);g.OnMouseUp(at({330,330}),0);
        Check(removed.size()==1&&removed[0]==1,"click removes the hovered mark");
        g.OnMouseMove(at({305,340}),0);Check(g.redact_hover_==0,"hover the remaining mark");
        g.OnKey(VK_DELETE);Check(removed.size()==2&&removed[1]==0,"Delete removes the hovered mark");
        g.OnMouseDown(at({50,50}),1);g.OnMouseMove(at({90,90}),1);g.OnKey(VK_ESCAPE);
        Check(!g.redact_drag_&&escapes==0,"Esc cancels the drag first");
        g.OnMouseUp(at({90,90}),0);Check(added.size()==3,"cancelled drag adds nothing");
        g.OnKey(VK_ESCAPE);Check(escapes==1,"second Esc asks to leave redaction mode");
        g.RedactMode(false);
        g.OnMouseMove(at({150,120}),0);g.OnMouseDown(at({150,120}),1);g.OnMouseUp(at({150,120}),0);
        Check(fields==1&&added.size()==3,"normal clicks resume after redaction mode");
    }
    RunRotation();
    RunZoomTools();
    RunSpeechHighlight();
    RunFileInsert();
}
// 临时视图旋转：布局尺寸、坐标往返、瓦片覆盖、控制点方向、拖动 / 缩放在页面坐标中正确、文字编辑被拦截、视图状态。
// 拖入文件的插入点：连续阅读（页上 / 下半、缝隙、首尾、滚动偏移）、双页对开（封面、页对中缝）、页面网格（行首 / 行尾 / 中缝）；
// 以及回调分流：没有光标位置时退回“打开”，侧栏缩略图不接管。
static void RunFileInsert(){
    {
        PdfCanvas c;c.request_tile=[](TileRequest){};
        c.DocumentPages(std::vector<PageInfo>(5,{600,800,0,0}),31);c.Arrange({0,0,900,700});c.FitWidth();
        const auto at=[&](float y,lg::Rect* line=nullptr){return c.FileInsertPoint({450,y-c.scroll_},line);};
        const auto r1=c.layout_[1].rect;
        Check(c.FileInsertPoint({450,1})==0,"insert point: above the first page");
        Check(at(r1.y+r1.h*.25f)==1,"insert point: top half of page 2 inserts before it");
        Check(at(r1.y+r1.h*.75f)==2,"insert point: bottom half of page 2 inserts after it");
        Check(at(c.layout_[4].rect.Bottom()+500)==5,"insert point: below the last page appends");
        lg::Rect line;at(r1.y+r1.h*.25f,&line);
        Check(line.w>line.h&&line.y<r1.y&&line.Bottom()<=r1.y,"insert line: horizontal, in the gap above the page");
        c.scroll_=c.target_scroll_=r1.y;
        Check(c.FileInsertPoint({450,50})==1,"insert point honours the scroll offset");
        c.scroll_=c.target_scroll_=0;
        c.Spread(true);
        const auto p1=c.layout_[1].rect,p2=c.layout_[2].rect;const float mid=p1.y+p1.h*.5f-c.scroll_;
        Check(c.FileInsertPoint({c.layout_[0].rect.x+10,c.layout_[0].rect.y+10-c.scroll_})==0,"spread: left of the cover inserts at the start");
        Check(c.FileInsertPoint({p1.x+10,mid})==1,"spread: left half of a page inserts before it");
        lg::Rect gap;Check(c.FileInsertPoint({p1.Right()-10,mid},&gap)==2,"spread: right half of the left page lands between the pair");
        Check(gap.h>gap.w&&std::abs(gap.x+gap.w*.5f-(p1.Right()+p2.x)*.5f)<.1f,"spread: vertical line in the middle of the pair");
        Check(c.FileInsertPoint({p2.Right()-10,mid})==3,"spread: right half of the right page lands after the pair");
    }
    {
        PdfCanvas g(PdfCanvas::View::Pages);g.request_tile=[](TileRequest){};
        g.DocumentPages(std::vector<PageInfo>(7,{600,800,0,0}),32);g.Arrange({0,0,700,700});
        Check(g.grid_columns_==3,"grid test needs three columns");
        const auto p2=g.layout_[2].rect,p3=g.layout_[3].rect,p4=g.layout_[4].rect,p6=g.layout_[6].rect;
        lg::Rect line;
        Check(g.FileInsertPoint({p4.x+10,p4.y+20})==4,"grid: left half inserts before the page");
        Check(g.FileInsertPoint({p4.Right()-10,p4.y+20},&line)==5,"grid: right half inserts after the page");
        Check(line.h>line.w&&std::abs(line.x+line.w*.5f-(p4.Right()+g.layout_[5].rect.x)*.5f)<.1f,"grid: vertical line between the two pages");
        Check(g.FileInsertPoint({p2.Right()-10,p2.y+20},&line)==3&&std::abs(line.x+line.w*.5f-(p2.Right()+10))<.1f,"grid: row end draws the line to the right of the last page");
        Check(g.FileInsertPoint({p3.x+10,p3.y+20},&line)==3&&std::abs(line.x+line.w*.5f-(p3.x-10))<.1f,"grid: row start draws the line to the left of the first page");
        Check(g.FileInsertPoint({p6.Right()-10,p6.y+20})==7,"grid: right half of the last page appends");
    }
    {
        PdfCanvas c;c.request_tile=[](TileRequest){};c.DocumentPages(std::vector<PageInfo>(3,{600,800,0,0}),33);c.Arrange({0,0,900,700});
        int opened=0,inserted=-2;
        c.files_dropped=[&](std::vector<fs::path>){++opened;};
        c.files_insert=[&](std::vector<fs::path>,int before){inserted=before;};
        c.OnFileDrop({L"a.pdf"});
        Check(opened==1&&inserted==-2,"without a cursor position a drop falls back to opening");
        c.OnFileDrag(true);Check(c.file_drag_,"entering the reading view arms the insert line");
        c.file_insert_=2;c.OnFileDrag(false);Check(!c.file_drag_,"leaving disarms the insert line");
        c.OnFileDrop({L"a.pdf"});
        Check(inserted==2&&opened==1,"drop inserts at the last hovered position");
        PdfCanvas thumbs(PdfCanvas::View::Thumbnails);thumbs.request_tile=[](TileRequest){};
        thumbs.DocumentPages(std::vector<PageInfo>(3,{600,800,0,0}),34);thumbs.Arrange({0,0,200,700});
        thumbs.files_insert=[&](std::vector<fs::path>,int){inserted=-9;};
        thumbs.OnFileDrag(true);Check(!thumbs.file_drag_,"sidebar thumbnails never take over file drops");
    }
}
// 朗读跟读高亮：保存 / 清除、不在视口时滚过去、已可见时不动、换文档清除。
static void RunSpeechHighlight(){
    PdfCanvas c;c.request_tile=[](TileRequest){};int changed=-1;c.page_changed=[&](int p){changed=p;};
    c.DocumentPages({{600,800,0,0},{600,800,0,0},{600,800,0,0}},21);c.Arrange({0,0,900,700});c.FitWidth();
    const float top=c.scroll_;
    c.SpeechHighlight(0,{{72,90,300,14}},true);
    Check(c.SpeechPage()==0&&c.speech_boxes_.size()==1&&std::abs(c.scroll_-top)<.5f,"visible sentence: highlighted without scrolling");
    c.SpeechHighlight(1,{{72,600,300,14},{72,616,200,14}},false);
    Check(c.SpeechPage()==1&&std::abs(c.scroll_-top)<.5f,"follow off: no scrolling");
    c.SpeechHighlight(2,{{72,500,300,14},{72,516,200,14}},true);
    {float y0=1e9f,y1=-1e9f;for(const auto& b:c.speech_boxes_){const auto r=c.ScreenRect(2,b);y0=std::min(y0,r.y);y1=std::max(y1,r.Bottom());}
     Check(y0>=c.absolute_.y&&y1<=c.absolute_.Bottom(),"follow: off-screen sentence scrolled into view");}
    Check(changed==2&&c.current_page_==2,"follow updates the current page");
    c.SpeechHighlight(-1,{},true);Check(c.SpeechPage()<0&&c.speech_boxes_.empty(),"cleared");
    c.SpeechHighlight(1,{},true);Check(c.SpeechPage()<0,"no boxes means no highlight");
    c.SpeechHighlight(9,{{0,0,10,10}},true);Check(c.SpeechPage()<0,"out-of-range page ignored");
    c.SpeechHighlight(1,{{72,90,300,14}},false);c.DocumentPages({{600,800,0,0}},22);
    Check(c.SpeechPage()<0,"a different document clears the highlight");
}
// 框选放大与放大镜：拖框放大到铺满并居中、单击放大 2 倍、Esc 取消、返回之前的缩放、旋转视图、上限；放大镜的高分辨率局部图请求与复用。
static void RunZoomTools(){
    PdfCanvas c;std::vector<TileRequest> tiles;c.request_tile=[&](TileRequest t){tiles.push_back(t);};
    c.DocumentPages({{600,800,0,0},{600,800,0,0}},11);c.Arrange({0,0,900,700});c.FitPage();c.EditingTool(Tool::Select);
    std::vector<bool> boxEvents;std::vector<float> zoomed;c.zoom_box_changed=[&](bool on){boxEvents.push_back(on);};c.box_zoomed=[&](float z){zoomed.push_back(z);};
    const float start=c.ActualZoom();const float startScroll=c.scroll_;
    c.ZoomBox(true);
    Check(c.ZoomBoxActive()&&boxEvents.size()==1&&boxEvents[0],"Z enters zoom-box mode");
    Check(!c.CanPan()&&c.PrefersDragOverPan(),"zoom-box drags are not touch pans");
    Check(c.CursorAt({450,350})==lg::CursorShape::Cross,"zoom-box cursor is a crosshair");
    const Point anchor=c.PagePoint(0,{360,245});
    c.OnMouseDown({300,200},1);c.OnMouseMove({420,290},1);
    Check(c.zoom_drag_&&std::abs(c.zoom_drag_->w-120)<.01f&&std::abs(c.zoom_drag_->h-90)<.01f,"drag draws the zoom box");
    c.OnMouseUp({420,290},0);
    Check(!c.ZoomBoxActive()&&boxEvents.size()==2&&!boxEvents[1],"zoom box is one-shot");
    const float expected=std::min(start*std::min(860.0f/120,660.0f/90),8.0f);
    Check(std::abs(c.ActualZoom()-expected)<.01f&&zoomed.size()==1&&std::abs(zoomed[0]-c.ActualZoom())<.001f,"box zoom fills the viewport");
    {const auto at=c.ScreenRect(0,{anchor.x,anchor.y,0,0});Check(std::abs(at.x-450)<2&&std::abs(at.y-350)<2,"box centre ends up at the viewport centre");}
    Check(c.CanZoomBack(),"box zoom can be undone");
    Check(c.ZoomBack()&&std::abs(c.ActualZoom()-start)<.001f&&std::abs(c.scroll_-startScroll)<.5f&&c.fit_==PdfCanvas::Fit::Page&&!c.CanZoomBack(),"Shift+Z returns to the previous zoom and position");
    Check(!c.ZoomBack(),"nothing more to return to");
    // 单击（不拖动）= 以该点放大 2 倍
    c.ZoomBox(true);const Point clickAt=c.PagePoint(0,{460,380});c.OnMouseDown({460,380},1);c.OnMouseUp({461,381},0);
    Check(std::abs(c.ActualZoom()-start*2)<.01f,"click in zoom-box mode zooms 2x");
    {const auto at=c.ScreenRect(0,{clickAt.x,clickAt.y,0,0});Check(std::abs(at.x-450)<2&&std::abs(at.y-350)<2,"clicked point is centred");}
    c.ZoomBack();
    // Esc 取消，不改变缩放
    c.ZoomBox(true);c.OnMouseDown({300,200},1);c.OnMouseMove({400,300},1);
    Check(c.OnKey(VK_ESCAPE)&&!c.ZoomBoxActive()&&!c.zoom_drag_,"Esc cancels the zoom box");
    c.OnMouseUp({400,300},0);Check(std::abs(c.ActualZoom()-start)<.001f,"cancelled box does not zoom");
    // 上限 800%
    c.ZoomToRect({440,340,10,10});Check(std::abs(c.ActualZoom()-8.0f)<.001f,"box zoom clamps at 800%");c.ZoomBack();
    // 旋转视图中同样居中
    c.ViewRotation(90);c.FitPage();
    {const Point a=c.PagePoint(0,{420,300});c.ZoomToRect({380,260,80,80});const auto at=c.ScreenRect(0,{a.x,a.y,0,0});
     Check(std::abs(at.x-450)<2&&std::abs(at.y-350)<2&&c.ViewRotation()==90,"box zoom centres correctly in a rotated view");
     c.ZoomBack();Check(c.ViewRotation()==90,"returning keeps the view rotation");}
    c.ViewRotation(0);c.FitPage();
    // 页面视图不进入框选
    c.Display(PdfCanvas::View::Pages);c.ZoomBox(true);Check(!c.ZoomBoxActive(),"no zoom box in the Pages grid");
    c.Display(PdfCanvas::View::Reading);c.DocumentPages({{600,800,0,0},{600,800,0,0}},11);c.FitPage();
    // —— 放大镜 ——
    std::vector<bool> lensEvents;c.magnifier_changed=[&](bool on){lensEvents.push_back(on);};
    tiles.clear();c.Magnifier(true);Check(c.MagnifierActive()&&lensEvents.size()==1&&lensEvents[0],"L turns the magnifier on");
    Check(tiles.empty(),"no lens render before the pointer is over a page");
    const Point under=c.PagePoint(0,{450,350});
    c.MagnifierAt({450,350});
    std::vector<TileRequest> lens;for(const auto& t:tiles)if(t.key.x<0)lens.push_back(t);
    Check(lens.size()==1,"lens requests one high-resolution render");
    Check(lens.size()==1&&std::abs(lens[0].scale-c.TileScale(0)*2.5f)<.02f,"lens render at 2.5x the tile scale");
    Check(lens.size()==1&&lens[0].clip.x<=under.x&&lens[0].clip.y<=under.y&&lens[0].clip.x+lens[0].clip.w>=under.x&&lens[0].clip.y+lens[0].clip.h>=under.y,"lens render covers the point under the pointer");
    {const float pageW=300/2.5f/c.layout_[0].scale;Check(lens.size()==1&&lens[0].clip.w>=pageW-.5f,"lens render covers the whole lens area");}
    tiles.clear();c.MagnifierAt({456,352});Check(tiles.empty(),"small moves reuse the lens render");
    tiles.clear();c.MagnifierAt({300,120});
    Check(tiles.size()==1&&tiles[0].key.x<0&&lens[0].cancelled->load(),"a far move cancels the old lens render and requests a new one");
    Bitmap pixels;pixels.width=2;pixels.height=2;pixels.stride=8;pixels.bgra.assign(16,255);
    c.AcceptTile(lens[0],pixels);Check(!c.lens_tile_,"stale lens render is ignored");
    const size_t normal=c.tiles_.size();c.AcceptTile(tiles[0],pixels);
    Check(c.lens_tile_&&c.tiles_.size()==normal&&!c.lens_pending_,"lens render is kept apart from the page tiles");
    tiles.clear();c.MagnifierFactor(4);Check(c.MagnifierFactor()==4&&tiles.size()==1&&std::abs(tiles[0].scale-c.TileScale(0)*4)<.02f,"changing the magnification re-renders the lens");
    c.MagnifierFactor(20);Check(c.MagnifierFactor()==6,"magnification capped at 6x");
    c.MagnifierFactor(1);Check(c.MagnifierFactor()==1.5f,"magnification at least 1.5x");
    c.OnMouseLeave();tiles.clear();c.RequestVisible();
    bool lensAgain=false;for(const auto& t:tiles)if(t.key.x<0)lensAgain=true;
    Check(!lensAgain,"no lens render while the pointer is outside");
    for(const auto& t:tiles)if(t.key.x<0)Check(false,"page tiles never use the lens key");
    c.MagnifierAt({450,350});const auto pending=c.lens_pending_;
    Check(c.OnKey(VK_ESCAPE)&&!c.MagnifierActive()&&lensEvents.back()==false,"Esc turns the magnifier off");
    Check(!c.lens_tile_&&!c.lens_pending_&&(!pending||pending->cancelled->load()),"turning off drops the lens render");
}
static void RunRotation(){
    PdfCanvas c;std::vector<TileRequest> tiles;c.request_tile=[&](TileRequest t){tiles.push_back(t);};
    c.DocumentPages({{600,800,0,0},{600,800,0,0}},7);c.Arrange({0,0,900,700});c.FitPage();c.EditingTool(Tool::Select);
    const auto before=c.layout_[0].rect;
    c.ViewRotation(90);
    Check(c.ViewRotation()==90&&c.layout_[0].rect.w>c.layout_[0].rect.h,"90 deg: portrait page displayed landscape");
    Check(std::abs(c.layout_[0].rect.w/c.layout_[0].rect.h-800.0f/600)<.01f,"90 deg: aspect ratio swapped exactly");
    for(int rot:{0,90,180,270}){
        c.ViewRotation(rot);
        for(Point p:{Point{10,20},Point{590,40},Point{300,780},Point{123.5f,456.25f}}){
            const auto r=c.ScreenRect(0,{p.x,p.y,0,0});const auto back=c.PagePoint(0,{r.x,r.y});
            Check(PointDistance(back,p)<.05f,"rotation round trip page -> screen -> page");
        }
        const auto box=c.ScreenRect(0,{0,0,600,800});const auto frame=c.layout_[0].rect;
        Check(std::abs(box.x-frame.x)<.05f&&std::abs(box.y-(frame.y-c.scroll_))<.05f&&std::abs(box.w-frame.w)<.05f&&std::abs(box.h-frame.h)<.05f,"whole page maps onto its display frame");
    }
    c.ViewRotation(90);
    {   // 页面左上角显示在右上角（顺时针 90°）
        const auto frame=c.layout_[0].rect;const auto tl=c.ScreenRect(0,{0,0,0,0});
        Check(std::abs(tl.x-frame.Right())<.05f&&std::abs(tl.y-(frame.y-c.scroll_))<.05f,"90 deg is clockwise: page top-left at display top-right");
    }
    c.ViewRotation(-90);Check(c.ViewRotation()==270,"negative rotation normalised");
    c.ViewRotation(450);Check(c.ViewRotation()==90,"rotation beyond 360 normalised");
    // 瓦片：旋转后请求的瓦片覆盖整个可见页面（按页面坐标）。
    tiles.clear();c.ViewRotation(180);c.ViewRotation(90);c.RequestVisible();
    float area=0;for(const auto& t:tiles)if(t.key.page==0)area+=t.clip.w*t.clip.h;
    Check(area>=600.0f*800-1,"rotated view requests tiles for the whole visible page");
    // 控制点：旋转 90° 时，屏幕左上角的控制点是页面左下角（序号 5）。
    Annotation shape;shape.id=31;shape.type=Tool::Rectangle;shape.bounds={100,100,200,100};c.Selection(0,{shape},31);
    const auto sr=c.ScreenRect(0,shape.bounds).Inset(-6,-6);
    Check(c.HandleAt(shape,{sr.x,sr.y})==5,"90 deg: screen top-left handle is page bottom-left");
    Check(c.HandleAt(shape,{sr.Right(),sr.Bottom()})==2,"90 deg: screen bottom-right handle is page top-right");
    Check(c.CursorAt({sr.x+sr.w/2,sr.y})==lg::CursorShape::SizeNS,"90 deg: handle on the screen top edge shows a vertical cursor");
    // 拖动：屏幕向右 30 → 页面向上 30（90° 下屏幕 x 对应页面 -y）。
    Annotation moved;c.update_annotation=[&](int,Annotation a){moved=a;};
    const auto edge=c.ScreenRect(0,{shape.bounds.x+1,shape.bounds.y+50,0,0});
    c.OnMouseDown({edge.x,edge.y},1);Check(c.moving_.has_value(),"rectangle outline grabbed in rotated view");
    const float k=c.layout_[0].scale;
    c.OnMouseMove({edge.x+30*k,edge.y},1);c.OnMouseUp({edge.x+30*k,edge.y},0);
    Check(std::abs(moved.bounds.y-(shape.bounds.y-30))<.2f&&std::abs(moved.bounds.x-shape.bounds.x)<.2f,"drag in rotated view moves along page axes");
    // 缩放：拖屏幕左上角控制点（页面左下角）向左 20 → 页面高度增加 20，顶部不动。
    c.Selection(0,{shape},31);moved={};
    c.OnMouseDown({sr.x,sr.y},1);c.OnMouseMove({sr.x-20*k,sr.y},1);c.OnMouseUp({sr.x-20*k,sr.y},0);
    Check(std::abs(moved.bounds.h-120)<.3f&&std::abs(moved.bounds.y-100)<.3f&&std::abs(moved.bounds.w-200)<.3f,"resize in rotated view changes the matching page edge");
    // 旋转视图中文字工具：不开始编辑，给出提示。
    int blocked=0;c.rotated_edit_blocked=[&]{++blocked;};c.EditingTool(Tool::Text);
    const auto spot=c.ScreenRect(0,{400,600,0,0});c.OnMouseDown({spot.x,spot.y},1);c.OnMouseUp({spot.x,spot.y},0);
    Check(blocked==1&&!c.dragging_,"text tool blocked while rotated");c.EditingTool(Tool::Select);
    // 视图状态随标签页保存 / 恢复；页面视图不旋转。
    auto state=c.CurrentView();Check(state.rotation==90,"view state records rotation");
    c.ViewRotation(0);c.RestoreView(state);Check(c.ViewRotation()==90&&c.layout_[0].rect.w>c.layout_[0].rect.h,"view state restores rotation");
    c.Display(PdfCanvas::View::Pages);Check(c.layout_[0].rect.h>c.layout_[0].rect.w,"page grid shows true orientation");
    c.Display(PdfCanvas::View::Reading);Check(c.layout_[0].rect.w>c.layout_[0].rect.h,"reading view keeps rotation after grid");
    c.ViewRotation(0);Check(std::abs(c.layout_[0].rect.w-before.w)<.5f&&std::abs(c.layout_[0].rect.h-before.h)<.5f,"rotation back to 0 restores the original layout");
    // 秒开占位图：临时瓦片到齐不撤、转正或完整瓦片到齐才撤；完整画面已在时不再盖；空闲释放只保留需要的瓦片。
    {
        PdfCanvas pc;std::vector<TileRequest> asks;pc.request_tile=[&](TileRequest t){asks.push_back(t);};
        const std::vector<PageInfo> pages(3,{595,842,0,0});
        pc.DocumentPages(pages,71);pc.Arrange({0,0,900,700});pc.GoTo(0);
        Bitmap cover;cover.width=cover.height=2;cover.stride=8;cover.bgra.assign(16,200);
        Bitmap px;px.width=px.height=1;px.stride=4;px.bgra.assign(4,255);
        pc.Placeholder(0,cover);Check(pc.HasPlaceholder(0),"placeholder accepted");
        std::vector<TileRequest> first;for(const auto& t:asks)if(t.key.page==0)first.push_back(t);
        Check(!first.empty(),"page tiles requested");
        for(const auto& t:first)pc.AcceptTile(t,px,true);
        Check(pc.HasPlaceholder(0),"provisional tiles keep the placeholder");
        pc.ConfirmTiles(0);Check(!pc.HasPlaceholder(0),"confirmed tiles release the placeholder");
        pc.Placeholder(0,cover);Check(!pc.HasPlaceholder(0),"a complete page needs no placeholder");
        asks.clear();pc.DocumentPages(pages,72);
        std::vector<TileRequest> second;for(const auto& t:asks)if(t.key.page==0)second.push_back(t);
        Check(!second.empty(),"new version re-requests tiles");
        pc.Placeholder(0,cover);Check(pc.HasPlaceholder(0),"new version without tiles takes a placeholder");
        for(const auto& t:second)pc.AcceptTile(t,px);
        Check(!pc.HasPlaceholder(0),"complete tiles release the placeholder");
        const auto tilesBefore=pc.tiles_.size();
        pc.ReleaseHiddenTiles();
        Check(!pc.tiles_.empty()&&pc.tiles_.size()<tilesBefore,"idle release drops stale tiles and keeps visible ones");
        for(const auto& [key,tile]:pc.tiles_){(void)tile;Check(pc.wanted_.contains(key),"only wanted tiles survive idle release");}
        pc.Placeholder(2,cover);pc.DropPlaceholders();Check(!pc.HasPlaceholder(2),"placeholders dropped on request");
    }
    // 未排版（宽高为 0）的画布上缩放 / 适合宽度不能访问空布局（document_workspace 偶发崩溃的根因）。
    PdfCanvas hidden;hidden.request_tile=[](TileRequest){};hidden.DocumentPages({{600,800,0,0}},9);hidden.Arrange({0,0,0,0});
    Check(hidden.layout_.empty(),"zero-size canvas has no layout");
    hidden.ZoomTo(1.5f);hidden.Zoom(1.2f);hidden.FitWidth();Check(hidden.fit_==PdfCanvas::Fit::Width,"zoom on an unlaid canvas is deferred, not a crash");
    hidden.Arrange({0,0,900,700});Check(!hidden.layout_.empty(),"layout appears once the canvas has a size");
}
};
}
int main(){
    try{lg::App app;lpdf::CanvasTestAccess::Run();std::cout<<"PASS canvas scroll, tools, direct editing, eight-way resize, view rotation, zoom box, magnifier, read-along highlight and drag-insert positions: "<<lpdf::canvasAssertions<<" assertions\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

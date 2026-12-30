#include "application.h"
#include "ui.h"
#include "app_log.h"
#include "menu_spec.h"
#include "dialog_spec.h"
#include <algorithm>
#include <fstream>
#include <cstring>
namespace lpdf {
using namespace lg;
namespace {
uint64_t TabId(std::wstring_view value){try{return std::stoull(std::wstring(value));}catch(...){return 0;}}
std::vector<RECT> DisplayWorkAreas(HWND main){
    // Use physical coordinates, including negative origins. The main window might be on a secondary display.
    std::vector<RECT> areas;
    EnumDisplayMonitors(nullptr,nullptr,[](HMONITOR monitor,HDC,LPRECT,LPARAM data)->BOOL{
        MONITORINFO info{sizeof(info)};
        if(GetMonitorInfoW(monitor,&info))reinterpret_cast<std::vector<RECT>*>(data)->push_back(info.rcWork);
        return TRUE;
    },reinterpret_cast<LPARAM>(&areas));
    MONITORINFO current{sizeof(current)};
    if(!GetMonitorInfoW(MonitorFromWindow(main,MONITOR_DEFAULTTONEAREST),&current))return {};
    std::erase_if(areas,[&](const RECT& r){return EqualRect(&r,&current.rcWork);});
    std::sort(areas.begin(),areas.end(),[](const RECT& a,const RECT& b){return a.left!=b.left?a.left<b.left:a.top<b.top;});
    areas.insert(areas.begin(),current.rcWork);
    return areas;
}
bool PlaceReader(lg::Window& window,const RECT& work,bool fill,size_t index){
    auto hwnd=static_cast<HWND>(window.NativeHandle());
    if(!hwnd)return false;
    if(IsZoomed(hwnd)||IsIconic(hwnd))ShowWindow(hwnd,SW_RESTORE);
    const LONG width=work.right-work.left,height=work.bottom-work.top;
    constexpr UINT flags=SWP_NOZORDER|SWP_NOACTIVATE;
    // Move before sizing: WM_DPICHANGED may apply a suggested rectangle on mixed-DPI desktops.
    if(!SetWindowPos(hwnd,nullptr,work.left+width/8,work.top+height/8,width/2,height/2,flags))return false;
    const LONG w=fill?width:std::min<LONG>(width,MulDiv(900,GetDpiForWindow(hwnd),96));
    const LONG h=fill?height:std::min<LONG>(height,MulDiv(760,GetDpiForWindow(hwnd),96));
    const LONG offset=static_cast<LONG>(index%5)*28;
    return SetWindowPos(hwnd,nullptr,work.left+std::max(0L,(width-w)/2-offset),work.top+std::max(0L,(height-h)/2-offset),w,h,flags)!=FALSE;
}
void CopyText(HWND owner,const std::wstring& text){
    if(!OpenClipboard(owner))throw std::runtime_error("Clipboard is busy");
    const size_t bytes=(text.size()+1)*sizeof(wchar_t);HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,bytes);
    if(!data){CloseClipboard();throw std::bad_alloc();}
    auto* memory=GlobalLock(data);if(!memory){GlobalFree(data);CloseClipboard();throw std::runtime_error("Clipboard allocation failed");}
    memcpy(memory,text.c_str(),bytes);GlobalUnlock(data);
    EmptyClipboard();if(!SetClipboardData(CF_UNICODETEXT,data))GlobalFree(data);CloseClipboard();
}
}
std::shared_ptr<Application::DocumentSession> Application::FindDocument(uint64_t id)const{
    for(const auto& doc:documents_)if(doc->id==id)return doc;return {};
}
// Shed only evictable MuPDF resources. The document, display lists, undo journal and
// worker remain on their owning thread. Deep idle release is managed by CheckIdle().
void Application::TrimColdStores(){
    if(documents_.size()<12)return;
    std::vector<DocumentSession*> candidates;
    for(const auto& d:documents_){
        if(d==activeDocument_||IsReference(d->id)||!d->worker||d->idleJob||d->memoryReleased)continue;
        if(d->info.dirty||d->info.canUndo||d->info.canRedo||d->backupPending->load())continue;
        candidates.push_back(d.get());
    }
    std::sort(candidates.begin(),candidates.end(),[](auto* a,auto* b){return a->idleSince>b->idleSince;});
    const auto now=std::chrono::steady_clock::now();
    for(size_t i=6;i<candidates.size();++i){
        auto& d=*candidates[i];
        if(d.trimJob||now<d.protectUntil)continue;
        auto token=d.trimJob=std::make_shared<std::atomic_bool>(false);
        d.worker->SubmitBackground([token](Engine& e){
            if(e.open&&!token->load()&&!e.document.Dirty())e.document.TrimStore();
        });
    }
}
void Application::CaptureDocument(){
    canvas_->DropPlaceholders();   // 占位图属于当前文档的画面，切走即丢弃
    if(!activeDocument_)return;auto& s=*activeDocument_;
    s.worker=worker_;s.info=info_;s.annotations=annotations_;s.source=source_;s.recovery=recoveryFile_;s.restored=restoredFile_;
    s.preview=preview_;s.previewFiles=previewFiles_;s.title=name_->Text();s.view=canvas_->CurrentView();s.page=page_;s.annotation=annotation_;
    s.mode=mode_==3?0:mode_;s.side=sidePanel_;s.layout=canvas_->Spread()?(canvas_->SpreadCover()?1:2):0;
    s.hand=canvas_->HandTool();s.hideAnnotations=canvas_->AnnotationsHidden();s.query=search_->Text();s.lastQuery=lastQuery_;s.hits=hits_;s.hit=hit_;s.searchOptions=searchOptions_;
    s.back=back_;s.forward=forward_;
}
bool Application::BeginDocument(){
    if(busy_||DialogActive()||textEditor_.Active())return false;
    if(activeDocument_&&!loaded_)return true;
    if(documents_.size()>=64){Fail(L"最多同时打开 64 个标签页，请先关闭部分文件。");return false;}
    SavePosition();CaptureDocument();SaveReferencePosition(reference_);
    if(activeDocument_)activeDocument_->idleSince=std::chrono::steady_clock::now();
    if(searchCancel_)searchCancel_->store(true);autoScroll_=false;++*generation_;
    switchingDocuments_=true;canvas_->DocumentPages({},generation_->load());thumbs_->DocumentPages({},generation_->load());
    auto s=std::make_shared<DocumentSession>();s->id=nextDocumentId_++;s->returnTo=activeDocument_?activeDocument_->id:0;s->worker=activeDocument_?std::make_shared<Worker>():worker_;s->title=L"新标签页";
    if(!recoveryRoot_.empty())s->recovery=UniquePath(recoveryRoot_,L".pdf");
    documents_.push_back(s);activeDocument_=s;worker_=s->worker;
    TrimColdStores();
    info_={};annotations_.clear();source_.clear();recoveryFile_=s->recovery;restoredFile_.clear();preview_.reset();previewFiles_=0;
    page_=0;annotation_=-1;hit_=-1;loaded_=false;home_=false;pendingSelect_.reset();back_.clear();forward_.clear();hits_.clear();lastQuery_.clear();search_->Text(L"");
    annotRows_.clear();allAnnotRows_.clear();annotList_->ItemCount(0,false);annotRowsGeneration_=~uint64_t{};annotRowsLoading_=false;
    searchResults_->ItemCount(0,false);name_->Text(s->title);canvas_->HideAnnotations(false);thumbs_->HideAnnotations(false);canvas_->HandTool(true);   // 新标签页回到默认抓手
    syncingTabs_=true;documentTabs_->AddTab({.id=std::to_wstring(s->id),.title=s->title});documentTabs_->SelectedId(std::to_wstring(s->id));syncingTabs_=false;
    switchingDocuments_=false;Refresh({}, {},0);Mode(0);SetBusy(false);return true;
}
void Application::NewDocument(){
    if(textEditor_.Active()){FinishText(true,[this]{NewDocument();});return;}
    if(!BeginDocument())return;
    Task(L"创建文档",[](Engine& e,const Cancel&){e.document.New();e.open=true;},[this]{name_->Text(L"未命名.pdf");home_=false;Mode(0);canvas_->FitPage();UpdateTitle();});
}
void Application::ActivateDocument(uint64_t id){
    if(busy_||DialogActive())return;
    auto target=FindDocument(id);if(!target)return;
    if(activeDocument_==target){home_=false;Mode(mode_==3?0:mode_);return;}
    EndOpening();
    StopReading(true);   // 朗读跟随文档：切换标签即停止
    if(textEditor_.Active()){FinishText(true,[this,id]{ActivateDocument(id);});return;}
    SavePosition();CaptureDocument();SaveReferencePosition(reference_);
    const uint64_t previous=activeDocument_?activeDocument_->id:0;
    const auto nextReference=reference_.id==id?previous:reference_.id;
    if(searchCancel_)searchCancel_->store(true);autoScroll_=false;++*generation_;
    switchingDocuments_=true;
    // Never reuse even identical-size page tiles/text across different documents.
    canvas_->DocumentPages({},generation_->load());thumbs_->DocumentPages({},generation_->load());
    const auto activated=std::chrono::steady_clock::now();
    if(target->lastActivation!=std::chrono::steady_clock::time_point{}&&activated-target->lastActivation<std::chrono::seconds(10))
        target->protectUntil=activated+std::chrono::seconds(20);
    target->lastActivation=activated;
    if(activeDocument_)activeDocument_->idleSince=activated;
    target->Wake();
    activeDocument_=target;worker_=target->worker;auto s=*target;
    if(previous)TrimColdStores();
    // Do not start rendering an intermediate zoom/layout while restoring this tab.
    std::optional<HoldTiles> batch;
    if(!holdTiles_&&!splitMode_)batch.emplace(*this);
    source_=s.source;recoveryFile_=s.recovery;restoredFile_=s.restored;preview_=s.preview;previewFiles_=s.previewFiles;
    annotation_=s.annotation;page_=s.page;name_->Text(s.title);back_=std::move(s.back);forward_=std::move(s.forward);pendingSelect_.reset();linkStatus_.clear();
    annotRows_.clear();allAnnotRows_.clear();annotList_->ItemCount(0,false);annotRowsGeneration_=~uint64_t{};annotRowsLoading_=false;
    home_=false;Refresh(std::move(s.info),std::move(s.annotations),s.page);Mode(s.mode);ApplyLayout(s.layout,false);canvas_->HideAnnotations(s.hideAnnotations);thumbs_->HideAnnotations(s.hideAnnotations);canvas_->HandTool(s.hand);
    search_->Text(s.query);lastQuery_=s.lastQuery;hits_=std::move(s.hits);hit_=s.hit;searchOptions_=s.searchOptions;searchResults_->ItemCount(hits_.size(),false);canvas_->SearchResults(hits_,hit_,false);SyncSearchButtons();
    hitLabel_->Text(hits_.empty()?L"":std::to_wstring(hits_.size())+L" 处");
    sideTabs_->SelectedIndex(s.side);SidePanel(s.side);canvas_->RestoreView(s.view);thumbs_->GoTo(s.page);ShowPageNumber(s.page);
    syncingTabs_=true;documentTabs_->SelectedId(std::to_wstring(id));syncingTabs_=false;
    batch.reset();
    switchingDocuments_=false;Page(s.page,false);SetBusy(false,ContextHint());UpdateTitle();ShowPlaceholder(true);
    if(splitMode_&&reference_.id!=nextReference)LoadReference(reference_,nextReference);
}
void Application::CycleDocument(int direction){
    if(busy_||DialogActive()||!documentTabs_->TabCount())return;
    const int count=static_cast<int>(documentTabs_->TabCount());const int next=(documentTabs_->SelectedIndex()+direction+count)%count;
    ActivateDocument(TabId(documentTabs_->Tab(static_cast<size_t>(next)).id));
}
void Application::SyncDocumentTabs(){
    if(!documentTabs_)return;
    if(activeDocument_){activeDocument_->title=name_->Text();activeDocument_->source=source_;activeDocument_->info=info_;activeDocument_->preview=preview_;activeDocument_->previewFiles=previewFiles_;}
    for(const auto& doc:documents_)documentTabs_->Title(std::to_wstring(doc->id),(doc->info.dirty?L"● ":L"")+doc->title);
    documentBar_->Visible(!documents_.empty()&&!presenting_);frameSpacer_->Visible(!documentBar_->Visible());documentTabs_->Enabled(!busy_);splitButton_->Enabled(!busy_&&loaded_);
    // v3：标签显示在标题栏里时，标题栏不再重复文件名（只留一个空格：空标题会画出 LUMEN 占位字）；任务栏 / Alt+Tab 仍用完整窗口标题。
    if(frame_){std::wstring want=documentBar_->Visible()?std::wstring(L"LumenPDF"):windowTitle_;if(want!=frameTitle_){frameTitle_=want;frame_->Title(want);}}
    primaryCaption_->Text(L"正在编辑："+(loaded_?name_->Text():std::wstring{}));primaryCaption_->Visible(splitMode_!=0);
    if(reference_.tools)reference_.tools->Enabled(!busy_);
}
void Application::CloseDocument(uint64_t id){
    if(busy_||DialogActive())return;if(!FindDocument(id))return;
    if(textEditor_.Active()){FinishText(true,[this,id]{CloseDocument(id);});return;}
    ActivateDocument(id);if(!activeDocument_||activeDocument_->id!=id)return;
    if(aloud_.active&&aloud_.document==id)StopReading(true);
    Guard([this,id]{DropDocument(id);});
}
void Application::DropDocument(uint64_t id){
    auto doc=FindDocument(id);if(!doc||busy_)return;
    const bool active=activeDocument_==doc;
    uint64_t next=0;for(size_t i=0;i<documentTabs_->TabCount();++i)if(TabId(documentTabs_->Tab(i).id)==id){
        if(i+1<documentTabs_->TabCount())next=TabId(documentTabs_->Tab(i+1).id);else if(i)next=TabId(documentTabs_->Tab(i-1).id);break;
    }
    if(active&&doc->info.pages.empty()&&FindDocument(doc->returnTo))next=doc->returnTo;
    if(active)EndOpening();
    if(active){SavePosition();CaptureDocument();if(searchCancel_)searchCancel_->store(true);++*generation_;switchingDocuments_=true;canvas_->DocumentPages({},generation_->load());thumbs_->DocumentPages({},generation_->load());switchingDocuments_=false;activeDocument_.reset();}
    if(reference_.id==id)LoadReference(reference_,0);
    for(auto& reader:readers_)if(reader->id==id)reader->window->Close();
    doc->Wake();cacheIds_.erase(id);formHinted_.erase(id);
    doc->worker->Stop();retiredWorkers_.push_back({doc->worker,doc->recovery});
    documents_.erase(std::remove(documents_.begin(),documents_.end(),doc),documents_.end());
    syncingTabs_=true;documentTabs_->CloseTab(std::to_wstring(id));syncingTabs_=false;
    if(active){
        info_={};annotations_.clear();source_.clear();recoveryFile_.clear();restoredFile_.clear();preview_.reset();previewFiles_=0;loaded_=false;name_->Text(L"");hits_.clear();lastQuery_.clear();back_.clear();forward_.clear();
        if(next&&FindDocument(next))ActivateDocument(next);
        else{worker_=std::make_shared<Worker>();SetSplit(0);Refresh({}, {},0);Mode(0);Home(true);}
    }
    if(documents_.size()<2)SetSplit(0);else if(splitMode_&&!reference_.id)SetSplit(splitMode_);
    SyncDocumentTabs();
}
void Application::ConfirmWorkspaceExit(){
    if(busy_||DialogActive())return;CaptureDocument();std::vector<uint64_t> ids;for(const auto& doc:documents_)ids.push_back(doc->id);ConfirmWorkspaceExitAt(std::move(ids),0);
}
void Application::ConfirmWorkspaceExitAt(std::vector<uint64_t> ids,size_t index){
    if(index>=ids.size()){closing_=true;window_.Close();return;}
    auto doc=FindDocument(ids[index]);if(!doc||!doc->info.dirty){ConfirmWorkspaceExitAt(std::move(ids),index+1);return;}
    ActivateDocument(doc->id);
    Guard([this,ids=std::move(ids),index]{window_.Dispatcher().Post([this,ids,index]{ConfirmWorkspaceExitAt(ids,index+1);});});
}
void Application::OpenFiles(std::vector<fs::path> files){
    for(auto& file:files)pendingOpen_.push_back(std::move(file));DrainOpenFiles();
}
void Application::DrainOpenFiles(){
    if(openDrainScheduled_||pendingOpen_.empty()||closing_)return;
    openDrainScheduled_=true;window_.SetTimeout(.12f,[this]{
        openDrainScheduled_=false;if(pendingOpen_.empty()||closing_)return;
        if(!busy_&&!DialogActive()&&!textEditor_.Active()){auto path=std::move(pendingOpen_.front());pendingOpen_.pop_front();Open(path);}
        DrainOpenFiles();
    });
}
bool Application::IsReference(uint64_t id)const{
    return reference_.id==id||std::any_of(readers_.begin(),readers_.end(),[id](const auto& r){return r->id==id;});
}
void Application::SaveReferencePosition(ReferenceView& view){
    if(!view.id||!view.pageCount)return;
    if(auto doc=FindDocument(view.id);doc&&doc!=activeDocument_){
        doc->view=view.canvas->CurrentView();
        if(doc->page!=doc->view.page){doc->annotations.clear();doc->annotation=-1;}
        doc->page=doc->view.page;
        if(!doc->source.empty()){ReadingPosition p;p.path=doc->source;p.page=doc->view.page;p.offset=doc->view.offset;p.fit=static_cast<int>(doc->view.fit);p.zoom=doc->view.zoom;p.saved=UnixNow();positions_.Remember(std::move(p));}
    }
}
void Application::SetSplit(int mode,uint64_t reference){
    if(busy_||DialogActive())return;
    if(textEditor_.Active()){FinishText(true,[this,mode,reference]{SetSplit(mode,reference);});return;}
    SaveReferencePosition(reference_);mode=std::clamp(mode,0,2);
    if(mode&&documents_.size()<2){auto files=Pick(false);if(files.empty())return;pendingSplitMode_=mode;OpenFiles(std::move(files));return;}
    if(mode){
        if(!reference)reference=reference_.id;
        if(!FindDocument(reference)||(activeDocument_&&reference==activeDocument_->id)){
            reference=0;for(const auto& doc:documents_)if(doc!=activeDocument_&&!doc->info.pages.empty()){reference=doc->id;break;}
        }
        if(!reference)return;
    }
    // Switching between horizontal and vertical split must not replace the original preference.
    if(!splitMode_&&mode)sidebarBeforeSplit_=sidebar_->Visible();
    if(splitMode_&&!mode&&!readingMode_&&!presenting_)sidebar_->Visible(sidebarBeforeSplit_);
    splitMode_=mode;splitBody_->LayoutMode(mode);referencePane_->Visible(mode!=0);primaryCaption_->Visible(mode!=0);
    if(mode){sidebar_->Visible(false);home_=false;if(mode_==3)Mode(0);}
    LoadReference(reference_,mode?reference:0);
    SyncDocumentTabs();
}
void Application::ShowSplitMenu(){
    const auto displays=DisplayWorkAreas(static_cast<HWND>(window_.NativeHandle()));
    Menu menu;menu.AddItem(L"不分屏",[this]{SetSplit(0);CloseReaders();}).Checked(splitMode_==0&&readers_.empty());
    menu.AddItem(L"左右分屏",[this]{SetSplit(1);}).Checked(splitMode_==1);
    menu.AddItem(L"上下分屏",[this]{SetSplit(2);}).Checked(splitMode_==2);
    menu.AddItem(L"恢复均分",[this]{splitBody_->Equalize();}).Disabled(!splitMode_);
    menu.AddItem(L"选择对照文件…",[this]{ChooseReference(reference_);}).Disabled(!splitMode_);
    menu.AddSeparator();
    const auto label=displays.size()>1?L"跨屏分屏（"+std::to_wstring(displays.size())+L" 个显示器）":std::wstring(L"跨屏分屏（需扩展显示器）");
    menu.AddItem(label,[this]{OpenReaders(true);}).Disabled(displays.size()<2);
    menu.AddItem(L"新建独立对照窗口",[this]{OpenReaders(false);});
    if(!readers_.empty())menu.AddItem(L"关闭所有对照窗口",[this]{CloseReaders();});
    menus_.Open(menu,*splitButton_);
}
void Application::ChooseReference(ReferenceView& view){
    if(busy_||DialogActive())return;
    Menu menu;
    for(const auto& doc:documents_)if((view.window||doc!=activeDocument_)&&!doc->info.pages.empty()){
        menu.AddItem((doc->info.dirty?L"● ":L"")+doc->title,[this,&view,id=doc->id]{
            if(view.id==id||busy_||!FindDocument(id))return;
            SaveReferencePosition(view);LoadReference(view,id);
        }).Checked(doc->id==view.id);
    }
    menu.AddSeparator();
    menu.AddItem(view.window?L"在主窗口打开另一文件…":L"打开另一文件…",[this,detached=static_cast<bool>(view.window)]{
        auto paths=Pick(false);if(paths.empty())return;
        if(!detached)pendingSplitMode_=splitMode_?splitMode_:1;
        OpenFiles(std::move(paths));
    });
    (view.window?view.menus:menus_).Open(menu,*view.title);
}
void Application::SwapReference(ReferenceView& view){
    if(busy_||DialogActive()||!activeDocument_||!FindDocument(view.id))return;
    if(!view.window){ActivateDocument(view.id);return;}
    if(textEditor_.Active()){
        FinishText(true,[this,token=view.generation]{
            for(auto& r:readers_)if(r->generation==token){SwapReference(*r);break;}
        });return;
    }
    const auto previous=activeDocument_->id;
    const auto primary=canvas_->CurrentView(),other=view.canvas->CurrentView();
    if(previous!=view.id){
        SaveReferencePosition(view);ActivateDocument(view.id);
        if(!activeDocument_||activeDocument_->id!=view.id)return;
        LoadReference(view,previous);
    }
    canvas_->RestoreView(other);Page(canvas_->CurrentPage(),false);
    view.canvas->RestoreView(primary);view.page->Text(std::to_wstring(primary.page+1));
    SetForegroundWindow(static_cast<HWND>(window_.NativeHandle()));canvas_->Focus();
}
void Application::LoadReference(ReferenceView& view,uint64_t id,bool preserve){
    const auto gen=++*view.generation;
    auto* c=view.canvas;
    const auto state=c->CurrentView();
    if(view.id!=id||!id)c->DocumentPages({},gen);
    view.id=id;view.pageCount=0;
    auto doc=FindDocument(id);if(!doc)return;
    doc->Wake();
    const bool active=doc==activeDocument_;
    const auto target=preserve?state:active?canvas_->CurrentView():doc->view;
    view.pageCount=static_cast<int>(doc->info.pages.size());
    c->DocumentPages(doc->info.pages,gen);
    c->Spread(active?canvas_->Spread():doc->layout!=0,active?canvas_->SpreadCover():doc->layout==1);
    c->HideAnnotations(active?canvas_->AnnotationsHidden():doc->hideAnnotations);
    c->RestoreView(target);
    view.title->Text(L"对照："+doc->title);view.title->ToolTip(doc->source.wstring());
    view.page->Text(std::to_wstring(c->CurrentPage()+1));view.count->Text(L"/ "+std::to_wstring(view.pageCount));
    if(view.window)view.window->Title(doc->title+L" — 对照 · LumenPDF");
}
void Application::ApplyReaderTheme(ReferenceView& view){
    view.window->Root().Background(ui::BaseColor(dark_));
    view.host->Scheme(dark_?lg::Scheme::Dark:lg::Scheme::Light);
    view.host->BackdropShader(ui::Backdrop(dark_));
    view.canvas->Dark(dark_);
    view.window->Invalidate();
}
bool Application::CreateReader(const RECT& work,bool fill,uint64_t id){
    auto reader=std::make_unique<ReferenceView>();auto& view=*reader;
    view.window=std::make_unique<lg::Window>(WindowSpec{.title=L"对照 · LumenPDF",.size={900,760},.backdrop=Backdrop::None,.titleBar=false});
    auto& win=*view.window;
    if(!PlaceReader(win,work,fill,readers_.size()))return false;
    win.Icon(1);win.MinSize({460,280});win.GlowIntensity(ui::GlowIntensity);
    auto& host=win.Root().Add<lg::GlassHost>();view.host=&host;host.Grow();host.Padding(0,0);host.Spacing(0);
    auto& area=host.Add<lg::ContextArea>();area.Grow();
    view.menus.Attach(area,[post=win.Dispatcher()](std::function<void()> fn){post.Post(std::move(fn));});
    auto& chrome=area.Add<Column>();chrome.Spacing(0);
    auto& frame=chrome.Add<lg::WindowFrame>(win);
    frame.Title(L"LumenPDF · 对照").Icon(lg::Icon::Pdf02);
    if(!ui::AppIconImage().Empty())frame.Icon(ui::AppIconImage());
    chrome.Add<lg::Tooltip>().Track(win);
    auto& pane=chrome.Add<Column>();pane.Grow();pane.Padding(8,4);
    BuildReference(view,pane);ApplyReaderTheme(view);
    auto* c=view.canvas;
    c->Tone(tone_);c->RightMouseNav(settings_.rightMouseNav);c->DisplayScale(win.Scale());c->Paged(settings_.paged);
    win.OnNativeMessage([c](uint32_t msg,std::uintptr_t w,std::intptr_t){
        if(msg==WM_DPICHANGED)c->DisplayScale(HIWORD(w)/96.f);
    });
    win.BindShortcut(L"Ctrl+0",[c]{c->FitPage();});
    win.BindShortcut(L"Ctrl+1",[c]{c->ActualSize();});
    win.BindShortcut(L"Ctrl+2",[c]{c->FitWidth();});
    win.BindShortcut(L"Ctrl+Plus",[c]{c->Zoom(1.2f);});
    win.BindShortcut(L"Ctrl+Minus",[c]{c->Zoom(1/1.2f);});
    win.BindShortcut(L"Ctrl+C",[this,&view]{if(view.window->Focused()!=view.page)CopyReference(view.id,view.canvas->Selected());});
    win.BindShortcut(L"Ctrl+W",[&win]{win.Close();});
    win.BindShortcut(L"Escape",[&view]{if(view.menus.IsOpen())view.menus.Close();else view.window->Close();});
    win.OnClosing([this,&view]{
        SaveReferencePosition(view);LoadReference(view,0);
        // The native close handler still holds the window until WM_DESTROY returns.
        window_.Dispatcher().Post([this]{std::erase_if(readers_,[](const auto& r){return !r->window->NativeHandle();});});
        return true;
    });
    LoadReference(view,id);
    readers_.push_back(std::move(reader));
    win.Show(!fill);c->Focus();
    return true;
}
void Application::OpenReaders(bool acrossDisplays){
    if(!loaded_||!activeDocument_||busy_||DialogActive()||presenting_)return;
    if(textEditor_.Active()){FinishText(true,[this,acrossDisplays]{OpenReaders(acrossDisplays);});return;}
    const auto areas=DisplayWorkAreas(static_cast<HWND>(window_.NativeHandle()));
    if(areas.empty()||(acrossDisplays&&areas.size()<2)){status_->Text(L"未找到扩展显示器，请在 Windows 中选择扩展桌面");return;}
    if(home_)Home(false);
    if(mode_==3)Mode(0);
    if(splitMode_)SaveReferencePosition(reference_);
    const size_t count=acrossDisplays?areas.size()-1:1;
    for(size_t i=0;i<count;++i){
        const auto& work=areas[acrossDisplays?i+1:0];
        if(acrossDisplays&&i<readers_.size()){
            if(!PlaceReader(*readers_[i]->window,work,true,i)){status_->Text(L"无法移动对照窗口，请检查显示器连接");return;}
            continue;
        }
        // Prefer the embedded reference, then other open tabs. Spare screens can compare different pages of the same PDF.
        uint64_t id=0;
        if(reference_.id&&i==0)id=reference_.id;
        else for(const auto& doc:documents_)if(doc!=activeDocument_&&!doc->info.pages.empty()&&!IsReference(doc->id)){id=doc->id;break;}
        if(!id)id=activeDocument_->id;
        if(!CreateReader(work,acrossDisplays,id)){status_->Text(L"无法建立对照窗口，请检查显示器连接");return;}
    }
    if(splitMode_)SetSplit(0);
}
void Application::CloseReaders(){
    // Run WM_DESTROY before discarding the C++ windows so the runtime releases drop targets and UIA.
    for(auto& reader:readers_){
        SaveReferencePosition(*reader);LoadReference(*reader,0);
        if(auto hwnd=static_cast<HWND>(reader->window->NativeHandle()))DestroyWindow(hwnd);
    }
    readers_.clear();
}
void Application::WireReference(ReferenceView& view){
    auto alive=alive_;auto post=(view.window?*view.window:window_).Dispatcher();auto generation=view.generation;auto* c=view.canvas;
    c->request_tile=[this,&view,c,alive,post,generation](TileRequest request){
        auto doc=FindDocument(view.id);if(!doc)return;const bool hidden=c->AnnotationsHidden();
        doc->worker->Submit([c,alive,post,generation,request,hidden](Engine& e){
            if(!alive->load()||generation->load()!=request.generation||!e.open||(request.cancelled&&request.cancelled->load()))return;
            try{auto bitmap=e.document.Render(request.key.page,request.scale,request.clip,-1,false,hidden,nullptr,false,request.cancelled);
                if(request.cancelled&&request.cancelled->load())return;
                ApplyTone(request.tone,bitmap.bgra,bitmap.width,bitmap.height,bitmap.stride);
                post.Post([c,alive,generation,request,bitmap=std::move(bitmap)]()mutable{if(alive->load()&&generation->load()==request.generation)c->AcceptTile(request,std::move(bitmap));});
            }catch(const Cancelled&){}catch(...){post.Post([c,alive,generation,request]{if(alive->load()&&generation->load()==request.generation)c->FailTile(request.key);});}
        },false);
    };
    c->page_changed=[&view](int page){view.page->Text(std::to_wstring(page+1));};
    c->request_highlight=[this,&view,c,alive,post,generation](HighlightRequest request){
        auto doc=FindDocument(view.id);if(!doc)return;doc->worker->Submit([c,alive,post,generation,request](Engine& e){
            if(!alive->load()||generation->load()!=request.generation||request.cancelled->load()||!e.open)return;
            try{auto resolved=request;auto quads=ResolveHighlight(e.document,resolved);post.Post([c,alive,generation,resolved,quads=std::move(quads)]()mutable{if(alive->load()&&generation->load()==resolved.generation)c->AcceptHighlight(resolved,std::move(quads));});}catch(...){}
        },false);
    };
    c->copy_selection=[this,&view](auto selection){CopyReference(view.id,selection);};
    c->context_menu=[this,&view,c](lg::Point point){
        Menu menu;
        menu.AddItem(L"复制对照窗格所选文字",[this,&view,c]{CopyReference(view.id,c->Selected());}).Disabled(!c->HasTextSelection());
        menu.AddItem(L"交换窗格，编辑此文档",[this,&view]{SwapReference(view);}).Disabled(busy_);
        (view.window?view.menus:menus_).Open(menu,point);
    };
    c->files_dropped=[this,&view](std::vector<fs::path> paths){
        if(!view.window)pendingSplitMode_=splitMode_?splitMode_:1;
        OpenFiles(std::move(paths));
    };
    c->request_links=[this,&view,c,alive,post,generation](int page,uint64_t gen){auto doc=FindDocument(view.id);if(!doc)return;doc->worker->Submit([c,alive,post,generation,page,gen](Engine& e){if(!alive->load()||generation->load()!=gen||!e.open)return;try{auto links=e.document.Links(page);post.Post([c,alive,generation,page,gen,links=std::move(links)]()mutable{if(alive->load()&&generation->load()==gen)c->AcceptLinks(page,gen,std::move(links));});}catch(...){}},false);};
    c->activate_link=[this,&view,c](const Link& link){
        if(link.External())FollowLink(link);
        else{c->GoToPoint(link.page,link.targetY);view.page->Text(std::to_wstring(c->CurrentPage()+1));}
    };
}
void Application::CopyReference(uint64_t id,PdfCanvas::TextSelection selection){
    auto doc=FindDocument(id);if(!doc||selection.page<0)return;auto alive=alive_;auto post=window_.Dispatcher();
    doc->worker->Submit([this,alive,post,selection](Engine& e){try{const auto text=SelectedText(e.document,selection);post.Post([this,alive,text]{if(alive->load())try{CopyText(static_cast<HWND>(window_.NativeHandle()),text);status_->Text(L"已复制对照窗格的文字");}catch(const std::exception& ex){Fail(Wide(ex.what()));}});}catch(...){} });
}
} // namespace lpdf

namespace lpdf {
// Automated workspace regression, only reachable with --smoke + LPDF_WORKSPACE_TEST.
// Uses test copies for all writes. No keyboard/mouse injection or registry changes.
void Application::WorkspaceSmokeTick(){
    if(workspaceSmokeStage_>=100)return;
    static fs::path fixtures,out;
    static std::vector<unsigned char> originalA,originalB;
    static std::ofstream report;
    auto check=[](bool ok,const char* message){if(!ok)throw std::runtime_error(message);};
    try{
        if(++workspaceSmokeTicks_>650)throw std::runtime_error("workspace test timed out");
        if(workspaceSmokeStage_==16)report<<"tick16 busy="<<busy_<<" closing="<<closing_<<" dialog="<<DialogActive()<<" status="<<Utf8(status_->Text())<<"\n"<<std::flush;
        if(busy_)return;
        // 对话框关闭动画期间 DialogActive() 仍为真；关闭对话框后的阶段先等动画结束（最多约 1.8 s）再判定。
        static int settleTicks=0;static int settleStage=-1;
        if(settleStage!=workspaceSmokeStage_){settleStage=workspaceSmokeStage_;settleTicks=0;}
        const bool afterDialogClose=workspaceSmokeStage_==11||workspaceSmokeStage_==17||workspaceSmokeStage_==19||workspaceSmokeStage_==21||workspaceSmokeStage_==26;
        if(afterDialogClose&&DialogActive()&&++settleTicks<12)return;
        if(DialogActive()&&workspaceSmokeStage_!=10&&workspaceSmokeStage_!=16&&workspaceSmokeStage_!=18&&workspaceSmokeStage_!=20&&workspaceSmokeStage_!=25)throw std::runtime_error("unexpected dialog / task failure");
        switch(workspaceSmokeStage_){
        case 0:
            if(!loaded_)return;
            fixtures=source_.parent_path();out=fs::absolute(L"workspace-test-output");fs::create_directories(out);report.open(out/L"workspace.log");
            originalA=ReadBytes(fixtures/L"links.pdf");originalB=ReadBytes(fixtures/L"forms-mixed.pdf");
            check(documents_.size()==1&&activeDocument_,"initial document tab");smokeDocumentA_=activeDocument_->id;
            canvas_->ActualSize();canvas_->GoToPoint(1,80);search_->Text(L"Links");
            Task(L"测试 A 修改",[](Engine& e,const Cancel&){e.document.AddAnnotation(0,Tool::Note,{30,40,24,24},L"workspace-A");});break;
        case 1:
            // 前提：A 停在第 2 页、100%。刚加载完的首帧里画布尚未布局，跳页可能被初始定位覆盖，这里补跳并等待。
            if(canvas_->CurrentPage()!=1||std::abs(canvas_->ActualZoom()-1)>=.01f){if(++settleTicks<20){canvas_->ActualSize();canvas_->GoToPoint(1,80);return;}}
            check(canvas_->CurrentPage()==1&&std::abs(canvas_->ActualZoom()-1)<.01f,"A view precondition (page 2, 100%)");
            check(info_.dirty&&info_.canUndo,"A edit/undo state");Open(fixtures/L"forms-mixed.pdf");break;
        case 2:
            check(documents_.size()==2&&FindDocument(smokeDocumentA_)->info.dirty,"opening B preserved unsaved A");
            smokeDocumentB_=activeDocument_->id;check(smokeDocumentB_!=smokeDocumentA_&&FindDocument(smokeDocumentA_)->worker!=worker_,"independent engine workers");
            check(search_->Text().empty(),"new tab does not inherit search");
            Task(L"测试 B 修改",[](Engine& e,const Cancel&){e.document.AddAnnotation(0,Tool::Note,{60,70,24,24},L"workspace-B");});break;
        case 3:Open(fixtures/L"links.pdf");break;
        case 4:
            check(documents_.size()==2&&activeDocument_&&activeDocument_->id==smokeDocumentA_,"same file selects existing tab");
            // 切回标签后视图在下一次布局时恢复：给几帧时间再判定。
            if(!(canvas_->CurrentPage()==1&&std::abs(canvas_->ActualZoom()-1)<.01f)&&++settleTicks<12)return;
            check(canvas_->CurrentPage()==1&&std::abs(canvas_->ActualZoom()-1)<.01f,"tab view/zoom restored");
            check(search_->Text()==L"Links","tab query restored");
            Task(L"测试 A 独立撤销",[](Engine& e,const Cancel&){
                const auto a=e.document.Annotations(0);bool own=false;for(const auto& value:a){if(value.text==L"workspace-A")own=true;if(value.text==L"workspace-B")throw std::runtime_error("B leaked into A");}if(!own)throw std::runtime_error("A edit lost");e.document.Undo();
            });break;
        case 5:
            check(info_.canRedo,"A undo history survived tab switching");ActivateDocument(smokeDocumentB_);
            Task(L"测试 B 保留修改",[](Engine& e,const Cancel&){bool own=false;for(const auto& a:e.document.Annotations(0))if(a.text==L"workspace-B")own=true;if(!own||!e.document.Info().canUndo)throw std::runtime_error("A undo changed B");});break;
        case 6:
            SetSplit(1,smokeDocumentA_);check(splitMode_==1&&reference_.pageCount==3&&info_.pages.size()==2,"different document split binding");
            reference_.canvas->GoTo(2);SetSplit(2);check(reference_.canvas->CurrentPage()==2&&splitBody_->LayoutMode()==2,"orientation preserves reference position");Backup();break;
        case 7:
            if(FindDocument(smokeDocumentA_)->backupPending->load()||FindDocument(smokeDocumentB_)->backupPending->load())return;
            check(fs::exists(FindDocument(smokeDocumentA_)->recovery)&&fs::exists(FindDocument(smokeDocumentB_)->recovery),"all dirty tabs backed up independently");
            ActivateDocument(smokeDocumentA_);check(reference_.id==smokeDocumentB_&&reference_.pageCount==2&&info_.pages.size()==3,"swap panes uses correct engines");
            check(canvas_->CurrentPage()==2,"reference reading position follows document on swap");documentTabs_->MoveTab(0,1);break;
        case 8:check(activeDocument_->id==smokeDocumentA_,"reorder keeps active identity");CycleDocument(1);break;
        case 9:check(activeDocument_->id==smokeDocumentB_,"cycle follows visual tab order");CloseDocument(smokeDocumentB_);break;
        case 10:
            check(DialogActive()&&documents_.size()==2,"dirty close asks before removing tab");CloseDialog();break;
        case 11:
            check(!DialogActive()&&documents_.size()==2&&info_.dirty,"cancel close preserves dirty document");
            source_=out/L"B.pdf";Save(false);break;
        case 12:
            check(fs::exists(out/L"B.pdf")&&!info_.dirty,"save belongs to active tab");CloseDocument(smokeDocumentB_);break;
        case 13:
            check(documents_.size()==1&&activeDocument_->id==smokeDocumentA_&&!splitMode_,"close releases correct tab and exits split");
            check(info_.canRedo,"closing B did not reset A history");NewDocument();break;
        case 14:
            check(documents_.size()==2&&source_.empty()&&info_.pages.size()==1,"new blank document is separate tab");
            Task(L"测试空白标签",[](Engine& e,const Cancel&){e.document.AddAnnotation(0,Tool::Note,{20,20,24,24},L"workspace-C");});break;
        case 15:
            report<<"exit-before active="<<activeDocument_->id<<" dirty="<<info_.dirty<<" busy="<<busy_<<" dialog="<<DialogActive()<<" docs="<<documents_.size()<<"\n"<<std::flush;
            for(const auto& doc:documents_)report<<"session "<<doc->id<<" dirty="<<doc->info.dirty<<" pages="<<doc->info.pages.size()<<"\n"<<std::flush;
            ConfirmWorkspaceExit();
            report<<"exit-after active="<<activeDocument_->id<<" dirty="<<info_.dirty<<" closing="<<closing_<<" dialog="<<DialogActive()<<" docs="<<documents_.size()<<"\n"<<std::flush;break;
        case 16:
            report<<"exit-check dirty="<<info_.dirty<<" closing="<<closing_<<" dialog="<<DialogActive()<<" docs="<<documents_.size()<<"\n"<<std::flush;
            check(DialogActive()&&!closing_&&documents_.size()==2,"window exit guards inactive dirty tabs");CloseDialog();break;
        case 17:
            check(!closing_&&documents_.size()==2,"cancel exit leaves every tab open");Open(fixtures/L"workspace-does-not-exist.pdf");break;
        case 18:
            check(DialogActive()&&documents_.size()==2&&activeDocument_&&activeDocument_->id==smokeDocumentA_,"failed open returns to original tab");CloseDialog();break;
        case 19:Open(fixtures/L"password.pdf");break;
        case 20:
            check(DialogActive()&&documents_.size()==3,"password prompt isolates new document");CloseDialog();break;
        case 21:
            check(documents_.size()==2&&activeDocument_&&activeDocument_->id==smokeDocumentA_,"password cancel preserves other tabs");
            check(ReadBytes(fixtures/L"links.pdf")==originalA&&ReadBytes(fixtures/L"forms-mixed.pdf")==originalB,"input PDFs unchanged");
            SetSplit(1);break;
        case 22:{
            const auto a=primaryPane_->AbsoluteBounds(),b=referencePane_->AbsoluteBounds();
            check(a.w>100&&b.w>100&&b.x>=a.Right()&&std::abs(a.y-b.y)<1,"left/right non-overlapping pane geometry");SetSplit(2);break;
        }
        case 23:{
            const auto a=primaryPane_->AbsoluteBounds(),b=referencePane_->AbsoluteBounds();
            // The dispatcher can deliver this tick before the split relayout has run.
            const bool vertical=a.h>100&&b.h>100&&b.y>=a.Bottom()&&std::abs(a.x-b.x)<1;
            if(!vertical&&++settleTicks<12)return;
            check(vertical,"top/bottom non-overlapping pane geometry");
            for(const auto& doc:documents_)if(doc->id!=smokeDocumentA_){ActivateDocument(doc->id);break;}break;
        }
        case 24:
            check(info_.dirty&&info_.canUndo,"new tab retains edits before failed save");fs::create_directories(out/L"blocked.pdf");source_=out/L"blocked.pdf";Save(false);break;
        case 25:
            check(DialogActive()&&info_.dirty&&info_.canUndo&&documents_.size()==2,"failed save preserves dirty state and history");CloseDialog();source_.clear();break;
        case 26:{
            check(ReadBytes(fixtures/L"links.pdf")==originalA&&ReadBytes(fixtures/L"forms-mixed.pdf")==originalB,"input PDFs unchanged after failure tests");
            const auto areas=DisplayWorkAreas(static_cast<HWND>(window_.NativeHandle()));
            check(!areas.empty(),"desktop work area unavailable");
            report<<"display count="<<areas.size()<<"\n";
            OpenReaders(areas.size()>1);
            check(!splitMode_&&!readers_.empty()&&readers_.front()->id==smokeDocumentA_,"detach existing comparison");
            if(areas.size()>1){
                check(readers_.size()==areas.size()-1,"one reader per additional monitor");
                for(size_t i=0;i<readers_.size();++i){
                    const auto hwnd=static_cast<HWND>(readers_[i]->window->NativeHandle());
                    check(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONULL)==MonitorFromRect(&areas[i+1],MONITOR_DEFAULTTONULL),"reader target monitor");
                }
            }
            if(readers_.size()<2)OpenReaders(false);
            break;
        }
        case 27:{
            check(readers_.size()>=2&&readers_[0]->window->NativeHandle()!=readers_[1]->window->NativeHandle(),"two independent comparison HWNDs");
            for(auto& r:readers_){
                if(!r->window->FramesPresented()||r->canvas->AbsoluteBounds().h<100){if(++settleTicks<20)return;check(false,"detached reader not laid out");}
            }
            LoadReference(*readers_[1],smokeDocumentA_);
            readers_[0]->canvas->GoTo(0);readers_[1]->canvas->GoTo(2);
            check(readers_[0]->canvas->CurrentPage()==0&&readers_[1]->canvas->CurrentPage()==2&&info_.dirty,"independent reading positions and unsaved primary");
            SetPaged(true,false);
            auto& reader=*readers_.front();reader.canvas->FitPage();reader.canvas->GoTo(0);
            const auto bounds=reader.canvas->AbsoluteBounds();const float scale=reader.window->Scale();
            auto hwnd=static_cast<HWND>(reader.window->NativeHandle());
            POINT pt{LONG((bounds.x+bounds.w*.5f)*scale),LONG((bounds.y+bounds.h*.5f)*scale)};
            check(ClientToScreen(hwnd,&pt)!=FALSE,"reader wheel screen coordinates");
            for(int delta:{-WHEEL_DELTA,-WHEEL_DELTA,WHEEL_DELTA})
                check(PostMessageW(hwnd,WM_MOUSEWHEEL,MAKEWPARAM(0,delta),MAKELPARAM(pt.x,pt.y))!=FALSE,"post wheel to comparison");
            break;
        }
        case 28:{
            if(readers_[0]->canvas->CurrentPage()!=1&&++settleTicks<12)return;
            check(readers_[0]->canvas->CurrentPage()==1&&readers_[1]->canvas->CurrentPage()==2&&canvas_->CurrentPage()==0,
                  "native paged wheel isolated to first reader");
            SetPaged(false,false);
            SwapReference(*readers_[1]);
            check(activeDocument_->id==smokeDocumentA_&&canvas_->CurrentPage()==2&&readers_[1]->pageCount==1,"detached reader swaps with main");
            readers_[0]->window->Close();break;
        }
        case 29:{
            const auto areas=DisplayWorkAreas(static_cast<HWND>(window_.NativeHandle()));
            if(readers_.size()!=std::max<size_t>(2,areas.size()-1)-1&&++settleTicks<20)return;
            check(readers_.size()==std::max<size_t>(2,areas.size()-1)-1&&documents_.size()==2,"close reader without closing tabs");
            check(FindDocument(readers_.front()->id)->info.dirty,"dirty session preserved after detached swap");
            CloseReaders();check(readers_.empty()&&documents_.size()==2,"exit detached comparison");
            OpenReaders(false);break;
        }
        case 30:
            check(readers_.size()==1&&readers_[0]->window->Visible(),"reopen reader before workspace exit");
            report<<"PASS: independent documents, dirty state, undo/redo, view/query, reorder, close/cancel/save, both split orientations/geometry, detached readers, failed save, pane swap, per-tab backups, exit cancel, failed/password open.\n";report.flush();
            workspaceSmokeStage_=100;closing_=true;window_.Close();return;
        default:throw std::runtime_error("invalid workspace test stage");
        }
        if(report)report<<"stage "<<workspaceSmokeStage_<<" OK\n"<<std::flush;
        ++workspaceSmokeStage_;
    }catch(const std::exception& error){
        if(report){report<<"FAIL stage "<<workspaceSmokeStage_<<": "<<error.what()<<"\n";report.flush();}
        // Keep the last failure across subsequent successful smoke runs.
        try{
            auto folder=fs::absolute(L"workspace-test-output");fs::create_directories(folder);
            std::ofstream failure(folder/L"last-failure.log");
            failure<<"stage="<<workspaceSmokeStage_<<" ticks="<<workspaceSmokeTicks_<<" busy="<<busy_
                <<" opening="<<opening_<<" closing="<<closing_<<" docs="<<documents_.size()
                <<" active="<<(activeDocument_?activeDocument_->id:0)<<" error="<<error.what()<<"\n";
            if(report.is_open()){std::ifstream input(folder/L"workspace.log");failure<<input.rdbuf();}
        }catch(...){/* Diagnostics must not mask the original failure. */}
        workspaceSmokeExit_=1;workspaceSmokeStage_=101;closing_=true;window_.Close();
    }
}
}

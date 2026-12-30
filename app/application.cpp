#include "application.h"
#include "startup_probe.h"
#include "speech.h"
#include "shell_integration.h"
#include "app_log.h"
#include "ui.h"
#include "text_layout.h"
#include "thumbnail_cache.h"
#include "backgrounds.h"
#include "dialog_spec.h"
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <psapi.h>
#include <malloc.h>
#include <algorithm>
#include <numeric>
#include <sstream>
#include <fstream>
#include <cmath>
#include <ctime>
#include <chrono>
namespace lpdf {
void BeginTabProbe(const PdfCanvas*,int);
using namespace lg;
namespace {
// 磁盘缓存身份：只给 PDF 源文件（转换所得的文档与转换器版本有关，不缓存）。
std::wstring PdfIdentity(const fs::path& path){
    return !path.empty()&&_wcsicmp(path.extension().c_str(),L".pdf")==0?thumbcache::FileIdentity(path):std::wstring{};
}
// 在引擎线程上载入源文件，前后各取一次身份，一致才认为内存文档就是这一版文件（读取期间被改写则本次不用缓存）。
// 保存后不重新绑定（另存时可能加了密码），该文件下次打开时再绑定。
template<class Load> void BindCache(Engine& e,const fs::path& path,Load&& load){
    e.cacheIdentity.clear();const auto before=PdfIdentity(path);
    load();
    // 用密码打开的文档：页面画面不以明文落盘。
    if(!before.empty()&&!e.document.OpenedWithPassword()&&PdfIdentity(path)==before)e.cacheIdentity=before;
}
// 主页“最近打开”缩略图的比例：夹在 360×300 以内。
float RecentThumbScale(const PageInfo& first){
    return std::clamp(std::min(360.0f/std::max(1.0f,first.width),300.0f/std::max(1.0f,first.height)),.05f,2.0f);
}
constexpr float PreviewLongSide=1536.0f;   // 秒开占位图的长边像素
// 空闲释放内存的等待时间：{窗口最小化, 后台标签页}；LPDF_IDLE_RELEASE_SECONDS 统一覆盖（测试 / 诊断用）。
std::pair<std::chrono::seconds,std::chrono::seconds> IdleThresholds(){
    wchar_t text[16]{};
    if(GetEnvironmentVariableW(L"LPDF_IDLE_RELEASE_SECONDS",text,16)){const auto v=std::chrono::seconds(std::max(1,_wtoi(text)));return {v,v};}
    return {std::chrono::seconds(60),std::chrono::seconds(180)};
}
struct MemoryUse {double privateMb{},workingMb{};};
MemoryUse ProcessMemory(){
    PROCESS_MEMORY_COUNTERS_EX c{};c.cb=sizeof c;
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),sizeof c))return {};
    return {static_cast<double>(c.PrivateUsage)/1048576.0,static_cast<double>(c.WorkingSetSize)/1048576.0};
}
std::wstring Mb(double value){wchar_t text[32]{};swprintf_s(text,L"%.0f",value);return text;}
// 侧栏缩略图的缓存用途：页码、比例与裁剪区完全决定画面（上色调在缓存之后做）。
std::wstring ThumbPurpose(const TileRequest& r){
    wchar_t text[160]{};
    swprintf_s(text,L"thumb:%d:%.4f:%.2f,%.2f,%.2f,%.2f:%d",r.key.page,r.scale,r.clip.x,r.clip.y,r.clip.w,r.clip.h,r.key.textLayer?1:0);
    return text;
}
class DropColumn final:public Column{
public:std::function<void(std::vector<fs::path>)> dropped;
protected:
    bool AcceptsFileDrop()const noexcept override{return true;}
    std::vector<std::wstring> FilterFileDrop(std::vector<std::wstring> p)const override{return p;}
    void OnFileDrop(std::vector<std::wstring> p)override{std::vector<fs::path> files;for(auto&s:p)files.emplace_back(s);if(dropped)dropped(std::move(files));}
};
ui::PdfButton& Btn(Panel& parent,std::wstring_view text,std::function<void()> fn,ButtonKind kind=ButtonKind::Subtle){
    auto& button=parent.Add<ui::PdfButton>(text,kind);button.Glyph(ui::Glyph(text));button.ToolTip(text).AccessibleName(text);button.OnClick(std::move(fn));
    if(text==L"−"||text==L"＋"||text==L"上一处"||text==L"下一处"||text==L"撤销"||text==L"重做"||text==L"查找")button.Text(L"");
    return button;
}
void Width(Control& c,float w){c.MinSize({w,0});c.MaxSize({w,100000});}
// v3 悬浮工具坞按钮：只显示图标（36×36 圆形玻璃），名称与快捷键放在悬停提示里。
// 工具坞按钮：只显示图标的安静玻璃钮（40×40），选中的工具常驻一滴实色玻璃；名称与快捷键放在悬停提示里。
ui::PdfButton& DockBtn(Panel& parent,std::wstring_view glyph,std::wstring_view tip,std::function<void()> fn){
    auto& button=parent.Add<ui::PdfButton>(L"",ButtonKind::Subtle);button.Glyph(glyph).Height(40);button.ToolTip(tip).AccessibleName(tip);button.OnClick(std::move(fn));
    return button;
}
bool IsShapeTool(Tool tool){return tool==Tool::Rectangle||tool==Tool::Ellipse||tool==Tool::Arrow||tool==Tool::Line;}
// 阅读布局图标键（库图标 File01 / BookOpen02 / LayoutGrid，映射见 LgIcon）：单页 / 双页 / 网格。
constexpr wchar_t kSinglePageIcon[]=L"\uF8B1";
constexpr wchar_t kTwoPageIcon[]=L"\uF8B2";
constexpr wchar_t kPageGridIcon[]=L"\uF8B3";
constexpr wchar_t AllFilter[]=L"支持的文件\0*.pdf;*.doc;*.docx;*.docm;*.rtf;*.odt;*.xls;*.xlsx;*.xlsm;*.xlsb;*.ods;*.ppt;*.pptx;*.pptm;*.pps;*.ppsx;*.odp;*.txt;*.png;*.jpg;*.jpeg\0PDF 文档\0*.pdf\0Office 文档\0*.doc;*.docx;*.docm;*.rtf;*.odt;*.xls;*.xlsx;*.xlsm;*.xlsb;*.ods;*.ppt;*.pptx;*.pptm;*.pps;*.ppsx;*.odp\0所有文件\0*.*\0";
constexpr wchar_t PdfFilter[]=L"PDF 文档\0*.pdf\0";
void Clipboard(HWND owner,const std::wstring& text){
    if(text.empty())return;
    const SIZE_T bytes=(text.size()+1)*sizeof(wchar_t);
    HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE,bytes);if(!data)throw std::runtime_error("Clipboard allocation failed");
    void* p=GlobalLock(data);if(!p){GlobalFree(data);throw std::runtime_error("Clipboard unavailable");}
    memcpy(p,text.c_str(),bytes);GlobalUnlock(data);
    if(!OpenClipboard(owner)){GlobalFree(data);throw std::runtime_error("Clipboard is busy");}
    EmptyClipboard();if(!SetClipboardData(CF_UNICODETEXT,data))GlobalFree(data);CloseClipboard();
}
std::wstring ErrorText(const std::exception& e){try{return Wide(e.what());}catch(...){return L"文件操作失败，请检查文件路径、权限和可用空间。";}}

}
Application::Application():window_(WindowSpec{.title=L"LumenPDF",.size={1320,860},.backdrop=Backdrop::None,.titleBar=false}),worker_(std::make_shared<Worker>()){
    startup::Mark("members");
    for(size_t i=0;i<toolStyles_.size();++i)toolStyles_[i]=DefaultAnnotationStyle(static_cast<Tool>(i));
    window_.GlowIntensity(ui::GlowIntensity);window_.MinSize({1050,720});Build();
    startup::Mark("controls");
    PWSTR local=nullptr;if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local))){
        recoveryRoot_=fs::path(local)/L"LumenPDF/Recovery";CoTaskMemFree(local);
        std::error_code error;fs::create_directories(recoveryRoot_,error);
        if(!error)recoveryFile_=UniquePath(recoveryRoot_,L".pdf");
    }
    window_.SetInterval(60,[this]{Backup();SavePosition();positions_.Save();});
    window_.SetInterval(1.5f,[this]{CheckExternalChange();});
    window_.SetInterval(5,[this]{CheckIdle();});
    window_.SetInterval(1,[this]{
        for(auto it=retiredWorkers_.begin();it!=retiredWorkers_.end();){if(it->first->Finished()){std::error_code error;if(!it->second.empty())fs::remove(it->second,error);it=retiredWorkers_.erase(it);}else ++it;}
    });
    window_.OnClosing([this]{
        if(closing_){CloseReaders();return true;}
        if(DialogActive())return false;
        if(textEditor_.Active()){FinishText(true,[this]{window_.Close();});return false;}
        if(busy_){Alert(L"任务仍在进行",L"请等待当前任务完成，或先点击取消。完成后将逐份确认未保存的文档，不会丢弃其他标签页。");return false;}
        window_.Dispatcher().Post([this]{ConfirmWorkspaceExit();});return false;
    });
    window_.BindShortcut(L"Ctrl+O",[this]{ChooseOpen();});
    window_.BindShortcut(L"Ctrl+S",[this]{Save(false);});
    window_.BindShortcut(L"Ctrl+Shift+S",[this]{Save(true);});
    window_.BindShortcut(L"Ctrl+F",[this]{if(home_&&loaded_){recentFilter_->Focus();return;}Mode(0);search_->Focus();});
    window_.BindShortcut(L"Ctrl+Z",[this]{if(textEditor_.Active()){textEditor_.UndoText();return;}if(loaded_&&info_.canUndo&&!dynamic_cast<lg::TextBox*>(window_.Focused()))Task(L"撤销",[](Engine&e,const Cancel&){e.document.Undo();});});
    window_.BindShortcut(L"Ctrl+Shift+Z",[this]{if(textEditor_.Active()){textEditor_.RedoText();return;}if(loaded_&&info_.canRedo&&!dynamic_cast<lg::TextBox*>(window_.Focused()))Task(L"重做",[](Engine&e,const Cancel&){e.document.Redo();});});
    window_.BindShortcut(L"Ctrl+Y",[this]{if(textEditor_.Active()){textEditor_.RedoText();return;}if(loaded_&&info_.canRedo&&!dynamic_cast<lg::TextBox*>(window_.Focused()))Task(L"重做",[](Engine&e,const Cancel&){e.document.Redo();});});
    // 阅读快捷键：只在阅读/批注/页面视图且没有文字编辑时生效。
    auto reading=[this]{return loaded_&&mode_!=3&&!busy_&&!textEditor_.Active()&&!DialogActive();};
    auto focusedCanvas=[this]{return splitMode_&&window_.Focused()==reference_.canvas?reference_.canvas:canvas_;};
    window_.BindShortcut(L"Ctrl+0",[this,reading,focusedCanvas]{if(reading())focusedCanvas()->FitPage();});
    window_.BindShortcut(L"Ctrl+1",[this,reading,focusedCanvas]{if(reading())focusedCanvas()->ActualSize();});
    window_.BindShortcut(L"Ctrl+2",[this,reading,focusedCanvas]{if(reading())focusedCanvas()->FitWidth();});
    window_.BindShortcut(L"Ctrl+Plus",[this,reading,focusedCanvas]{if(reading())focusedCanvas()->Zoom(1.2f);});
    window_.BindShortcut(L"Ctrl+Minus",[this,reading,focusedCanvas]{if(reading())focusedCanvas()->Zoom(1/1.2f);});
    // 跳页沿用 Acrobat 的 Ctrl+Shift+N；Ctrl+G 在有搜索结果时与 Acrobat 一样跳到下一处，否则仍是跳页。
    auto goToPage=[this,reading,focusedCanvas]{if(reading()){pageBox_->Focus();pageBox_->Select(0,pageBox_->Text().size());}};
    window_.BindShortcut(L"Ctrl+Shift+N",goToPage);
    window_.BindShortcut(L"Ctrl+G",[this,goToPage]{if(loaded_&&!busy_&&!hits_.empty()&&mode_!=3)Hit(1);else goToPage();});
    window_.BindShortcut(L"Ctrl+Shift+G",[this]{if(loaded_&&!busy_&&!hits_.empty()&&mode_!=3)Hit(-1);});
    window_.BindShortcut(L"Ctrl+C",[this]{
        if(splitMode_&&window_.Focused()==reference_.canvas){CopyReference(reference_.id,reference_.canvas->Selected());return;}
        // 文本框有焦点时交给文本框；否则复制页面上选中的文字。
        if(dynamic_cast<lg::TextBox*>(window_.Focused())||textEditor_.Active())return;
        if(loaded_&&mode_==0&&canvas_->HasTextSelection())CopySelection(canvas_->Selected());
    });
    window_.BindShortcut(L"Ctrl+Alt+N",[this,reading]{if(reading())SetTone(tone_==PageTone::Night?PageTone::Normal:PageTone::Night);});
    // Ctrl+Shift+D：页面视图里与 Acrobat 一样是“删除页面”（有确认、可撤销）；阅读视图仍切换单/双页。
    window_.BindShortcut(L"Ctrl+Shift+D",[this,reading]{if(!reading())return;if(mode_==2)DeleteSelectedPages();else ApplyLayout(settings_.layout==0?1:0);});
    window_.BindShortcut(L"Ctrl+Shift+T",[this,reading]{if(reading()&&!home_){int p=page_;Task(L"插入页面",[p](Engine&e,const Cancel&){e.document.InsertBlank(p);});}});
    window_.BindShortcut(L"Enter",[this]{if(sheet_&&sheet_->IsOpen()&&!window_.PopupActive())sheet_->Accept();});
    window_.BindShortcut(L"Ctrl+D",[this]{if(loaded_&&!busy_&&!DialogActive())DocumentProperties();});
    window_.BindShortcut(L"Ctrl+K",[this]{if(!DialogActive())ShowSettings();});
    window_.BindShortcut(L"F11",[this]{FullScreen();});
    window_.BindShortcut(L"Ctrl+H",[this]{ReadingMode();});
    window_.BindShortcut(L"F5",[this,reading]{if(presenting_){Present(false);return;}if(reading()&&!home_)Present(true);});
    window_.BindShortcut(L"F4",[this,reading]{if(reading()&&!home_&&sidebar_)sidebar_->Visible(!sidebar_->Visible());});
    // #7 / #12：界面各块可单独收起，把空间让给页面（与 Acrobat 一致：F8 工具栏、Shift+F4 右侧窗格）。
    window_.BindShortcut(L"F8",[this]{ToggleHeader();});
    window_.BindShortcut(L"Shift+F4",[this]{ToggleProps();});
    // Acrobat 单键工具：焦点在页面或按钮上时生效，输入框、列表里照常打字。
    auto singleKey=[this,reading]{
        if(!reading()||home_||mode_==2||presenting_||window_.PopupActive())return false;
        Control* focused=window_.Focused();
        return !focused||focused==canvas_||dynamic_cast<Button*>(focused)!=nullptr||dynamic_cast<lg::Button*>(focused)!=nullptr;
    };
    window_.BindShortcut(L"H",[this,singleKey]{if(singleKey())SetHand(true);});
    window_.BindShortcut(L"V",[this,singleKey]{if(singleKey()){SetHand(false);if(mode_==1)ChooseTool(Tool::Select);}});
    window_.BindShortcut(L"S",[this,singleKey]{if(singleKey())ToolKey(Tool::Note);});
    window_.BindShortcut(L"X",[this,singleKey]{if(singleKey())ToolKey(Tool::Text);});
    window_.BindShortcut(L"K",[this,singleKey]{if(singleKey())ToolKey(Tool::Stamp);});
    window_.BindShortcut(L"U",[this,singleKey]{if(singleKey())ToolKey(lastMarkup_);});
    window_.BindShortcut(L"D",[this,singleKey]{if(singleKey())ToolKey(lastDrawing_);});
    window_.BindShortcut(L"Shift+U",[this,singleKey]{if(singleKey())CycleTool({Tool::Highlight,Tool::Underline,Tool::StrikeOut},lastMarkup_);});
    window_.BindShortcut(L"Shift+D",[this,singleKey]{if(singleKey())CycleTool({Tool::Rectangle,Tool::Ellipse,Tool::Line,Tool::Arrow,Tool::Ink},lastDrawing_);});
    window_.BindShortcut(L"Ctrl+Shift+W",[this]{if(!LaunchNewWindow())Fail(L"无法启动新窗口。");});
    window_.BindShortcut(L"Ctrl+Tab",[this]{CycleDocument(1);});
    window_.BindShortcut(L"Ctrl+Shift+Tab",[this]{CycleDocument(-1);});
    window_.BindShortcut(L"Ctrl+W",[this]{if(activeDocument_)CloseDocument(activeDocument_->id);});
    window_.BindShortcut(L"Ctrl+N",[this]{NewDocument();});
    // Ctrl+V：截图 / 复制的图片 → 新建 PDF、图片批注或新页（文本框有焦点时照常粘贴文字）。
    window_.BindShortcut(L"Ctrl+V",[this]{PasteShortcut();});
    // 临时视图旋转（与常见阅读器一致）：Ctrl+Shift+= 顺时针，Ctrl+Shift+- 逆时针；只影响显示。
    window_.BindShortcut(L"Ctrl+Shift+Plus",[this]{RotateView(90);});
    window_.BindShortcut(L"Z",[this,singleKey]{if(singleKey())ToggleZoomBox();});
    window_.BindShortcut(L"Shift+Z",[this,singleKey]{if(singleKey())ZoomBackKey();});
    window_.BindShortcut(L"L",[this,singleKey]{if(singleKey())ToggleMagnifier();});
    // 朗读（与 Acrobat 相同）：Ctrl+Shift+V 本页、Ctrl+Shift+B 到文末、Ctrl+Shift+C 暂停 / 继续、Ctrl+Shift+E 停止。
    window_.BindShortcut(L"Ctrl+Shift+V",[this]{if(!dynamic_cast<lg::TextBox*>(window_.Focused()))ReadAloud(false);});
    window_.BindShortcut(L"Ctrl+Shift+B",[this]{if(!dynamic_cast<lg::TextBox*>(window_.Focused()))ReadAloud(true);});
    window_.BindShortcut(L"Ctrl+Shift+C",[this]{ReadPause();});
    window_.BindShortcut(L"Ctrl+Shift+E",[this]{StopReading();});
    window_.BindShortcut(L"Ctrl+Shift+Minus",[this]{RotateView(-90);});
    window_.BindShortcut(L"Ctrl+Comma",[this]{ShowSettings();});
    window_.BindShortcut(L"Ctrl+P",[this,reading]{if(reading())Print();});
    window_.BindShortcut(L"Alt+Left",[this,reading]{if(reading())Navigate(-1);});
    window_.BindShortcut(L"Alt+Right",[this,reading]{if(reading())Navigate(1);});
    window_.BindShortcut(L"Delete",[this]{if(mode_==3&&!busy_&&window_.Focused()==queueList_&&!DialogActive())RemoveQueueItem();});
    window_.BindShortcut(L"F3",[this]{if(loaded_&&!busy_&&!hits_.empty())Hit(1);});
    window_.BindShortcut(L"Shift+F3",[this]{if(loaded_&&!busy_&&!hits_.empty())Hit(-1);});
    window_.OnNativeMessage([this](uint32_t msg,std::uintptr_t w,std::intptr_t l){
        // 滚动期间只推迟整窗背景追光，指针命中和输入照常分发。等最后一格滚轮的缓动结束再恢复。
        if((msg==WM_MOUSEWHEEL||msg==WM_MOUSEHWHEEL)&&!(w&MK_CONTROL)&&
           !presenting_&&!DialogActive()&&glassHost_&&glassHost_->Spotlight()){
            window_.ClearTimer(spotlightResume_);
            spotlightResume_=window_.SetTimeout(.42f,[this]{
                spotlightResume_=0;
                if(glassHost_)glassHost_->DeferSpotlight(false);
            });
            glassHost_->DeferSpotlight(spotlightResume_!=0);
        }
        if(msg==WM_SIZE&&w!=SIZE_MINIMIZED&&activeDocument_&&!home_)activeDocument_->Wake();
        if((msg==WM_MOVE||msg==WM_SIZE)&&canvas_&&textEditor_.Active())canvas_->RepositionEditor();
        // 空格按住/松开：控件树只有按下事件，松开从原生消息得知。按下先于分发，可把焦点从按钮移到页面。
        if(canvas_&&w==VK_SPACE&&(msg==WM_KEYDOWN||msg==WM_KEYUP))SpaceKey(msg==WM_KEYDOWN,(l&(1<<30))!=0);
        if(canvas_&&(msg==WM_KILLFOCUS||(msg==WM_ACTIVATE&&LOWORD(w)==WA_INACTIVE)))canvas_->SpaceHeld(false);
    });
    window_.BindShortcut(L"Escape",[this]{
        if(menus_.IsOpen()){menus_.Close();return;}
        if(sheet_&&sheet_->IsOpen()){if(!window_.PopupActive())sheet_->Cancel();return;}
        if(colorOpen_&&!DialogActive()&&!window_.PopupActive()){ShowColorPalette(false);return;}
        if(presenting_&&!DialogActive()&&!window_.PopupActive()){Present(false);return;}
        if(aloud_.active&&!DialogActive()&&!window_.PopupActive()){StopReading();return;}
        if(!DialogActive()&&!window_.PopupActive()){if(fullScreen_){FullScreen();return;}if(readingMode_){ReadingMode();return;}if(autoScroll_){autoScroll_=false;status_->Text(L"已停止自动滚动");return;}}
        // 拖动页面时 Esc 只取消拖动（页面平滑退回），不再落到切换工具等其它处理。
        if(canvas_->PageDragging()){canvas_->CancelPageDrag();return;}
        if(thumbs_->PageDragging()){thumbs_->CancelPageDrag();return;}
        if(mode_==2&&!DialogActive()&&!window_.PopupActive()&&canvas_->SelectedPages().size()>1){canvas_->SelectedPages({page_});PageSelectionHint(1);return;}
        if(textEditor_.Active()){FinishText(false);return;}if(canvas_->HasTextSelection()){canvas_->ClearTextSelection();status_->Text(L"已取消文字选择");return;}if(redacting_&&!DialogActive()&&!window_.PopupActive()){ExitRedaction(false);return;}if(InPreview()&&mode_==0&&!home_&&!DialogActive()&&!window_.PopupActive()&&annotation_<0){ClosePreview(true);return;}if(home_&&loaded_&&mode_!=3){Home(false);return;}ChooseTool(Tool::Select);});
}
Application::~Application(){
    speech_.reset();   // 先停语音线程，之后不再有回调投递
    try{SavePosition();CaptureDocument();SaveReferencePosition(reference_);positions_.Save();}catch(...){}
    alive_->store(false);if(cancel_)cancel_->store(true);if(searchCancel_)searchCancel_->store(true);++*generation_;++*reference_.generation;
    for(auto& doc:documents_)doc->worker->Stop();if(worker_)worker_->Stop();worker_.reset();activeDocument_.reset();
    // 最近打开缩略图可能正在渲染大图纸（单页数秒）。先中止它，最多等 250 ms；若仍停在 MuPDF 不可中断的
    // 阶段（例如 pdf_load_page 解析数万个批注），就不再等待：该线程只使用自己的预览 Document 和 Dispatcher
    // （窗口关闭后 Post 直接返回 Closed，回调不会执行），不访问本对象；Worker 有意保留到进程结束，
    // 由进程退出统一回收。否则主实例会在窗口消失后继续占用单实例锁，此时双击的 PDF 要等它退出。
    if(cacheWorker_){cacheWorker_->Stop();cacheWorker_.reset();}   // 只做文件读取与 PNG 解码，等待很短
    if(thumbWorker_){
        thumbWorker_->Stop();
        {std::lock_guard lock(previewAbort_->mutex);previewAbort_->stopped=true;if(previewAbort_->current)previewAbort_->current->Abort();}
        if(thumbWorker_->WaitFinished(std::chrono::milliseconds(250)))thumbWorker_.reset();
        else static_cast<void>(new std::shared_ptr<Worker>(std::move(thumbWorker_)));   // 有意不释放，见上
    }
    for(auto& doc:documents_){doc->worker.reset();std::error_code error;if(!doc->recovery.empty())fs::remove(doc->recovery,error);}documents_.clear();
    for(auto& retired:retiredWorkers_){retired.first.reset();std::error_code error;if(!retired.second.empty())fs::remove(retired.second,error);}retiredWorkers_.clear();
}
void Application::ApplyIcon(){
    // 任务栏 / Alt+Tab：从 ICON 资源按当前 DPI 取最合适的尺寸（资源内含 16–256 px）。
    // 句柄在 Show() 后才存在；图标随进程存活，不需释放。
    auto hwnd=static_cast<HWND>(window_.NativeHandle());if(!hwnd)return;
    const HINSTANCE module=GetModuleHandleW(nullptr);const UINT dpi=GetDpiForWindow(hwnd);
    auto load=[&](int metric){const int size=GetSystemMetricsForDpi(metric,dpi);
        return static_cast<HICON>(LoadImageW(module,MAKEINTRESOURCEW(1),IMAGE_ICON,size,size,LR_DEFAULTCOLOR|LR_SHARED));};
    if(HICON big=load(SM_CXICON))SendMessageW(hwnd,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(big));
    if(HICON little=load(SM_CXSMICON))SendMessageW(hwnd,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(little));
}
int Application::Run(const fs::path& initial,bool smoke,const fs::path& mergeFile){
    std::jthread workspaceClock;
    if(smoke&&GetEnvironmentVariableW(L"LPDF_WORKSPACE_TEST",nullptr,0)){
        recoveryRoot_=fs::absolute(L"workspace-test-output/recovery");fs::create_directories(recoveryRoot_);recoveryFile_.clear();
    }
    smoke_=smoke;if(smoke)thumbcache::SetRoot({});   // 冒烟测试不读写用户的缩略图缓存
    LoadRecent();log::InstallCrashHandler();log::Info(L"启动 LumenPDF " LPDF_VERSION_W);
    startup::Mark("settings");
    if(mergeFile.empty()&&!initial.empty()){ShowOpening(initial,false);SetBusy(false);}   // 双击 PDF 启动：首帧就是加载页，不先闪主页
    window_.Show();ApplyIcon();
    startup::Mark("shown");
    if(!smoke_)RepairShell();
    ScheduleUpdateCheck();
    if(!mergeFile.empty())AcceptMerge(mergeFile);
    else if(!initial.empty())window_.Dispatcher().Post([this,initial]{Open(initial);});   // 不再等 0.1 s 计时器：消息循环一启动就开始打开
    else if(!smoke_&&!recoveryRoot_.empty()){
        std::error_code error;std::vector<std::pair<fs::file_time_type,fs::path>> backups;
        for(const auto& entry:fs::directory_iterator(recoveryRoot_,error))if(entry.path().extension()==L".pdf"){
            auto modified=entry.last_write_time(error);if(!error)backups.push_back({modified,entry.path()});
        }
        std::sort(backups.begin(),backups.end(),[](const auto& a,const auto& b){return a.first>b.first;});
        std::vector<fs::path> recover;for(size_t i=0;i<std::min<size_t>(64,backups.size());++i)recover.push_back(backups[i].second);
        if(!recover.empty())window_.SetTimeout(.2f,[this,recover]{Confirm(L"发现未完成的编辑备份",L"将最近的 "+std::to_wstring(recover.size())+L" 份自动备份恢复为独立标签页？恢复后请逐份另存为。",[this,recover](bool yes){if(yes)OpenFiles(recover);},L"恢复全部",L"暂不恢复");});
    }
    // 只主动询问一次：不是默认阅读器时，启动后提示设为默认。
    // LPDF_NO_DEFAULT_PROMPT：自动化测试以正常模式启动时不弹出、也不记为已询问。
    if(!smoke_&&!settings_.askedDefault&&!GetEnvironmentVariableW(L"LPDF_NO_DEFAULT_PROMPT",nullptr,0)&&!IsDefaultPdfHandler()&&!settingsFile_.empty()){
        settings_.askedDefault=true;SaveSettings();
        window_.SetTimeout(1.2f,[this]{
            if(DialogActive()||busy_)return;
            Confirm(L"将 LumenPDF 设为默认 PDF 阅读器？",L"之后双击 PDF 文件会直接用 LumenPDF 打开。Windows 会打开系统“默认应用”设置，在 “.pdf” 一项中选择 LumenPDF 即可。也可以稍后在“更多”菜单中设置。",
                [this](bool yes){if(yes)window_.Dispatcher().Post([this]{MakeDefault();});},L"设为默认",L"以后再说");
        });
    }
    if(smoke_){
        if(GetEnvironmentVariableW(L"LPDF_WORKSPACE_TEST",nullptr,0)){
            // WM_TIMER can be postponed by continuous dialog animation; drive only
            // the test harness with ordinary dispatcher messages, like worker completions.
            auto post=window_.Dispatcher();auto alive=alive_;
            workspaceClock=std::jthread([this,post,alive](std::stop_token stop){
                while(!stop.stop_requested()){
                    std::this_thread::sleep_for(std::chrono::milliseconds(150));
                    if(!stop.stop_requested())post.Post([this,alive]{if(alive->load())WorkspaceSmokeTick();});
                }
            });
        }
        if(GetEnvironmentVariableW(L"LPDF_TAB_TRACE",nullptr,0)){
            int count=0;auto args=CommandLineToArgvW(GetCommandLineW(),&count);
            std::vector<fs::path> extra;
            if(args){for(int i=3;i<count;++i)extra.emplace_back(args[i]);LocalFree(args);}
            // Opt-in smoke test. Only operate on the synthetic files in this run's directory.
            const auto sample=[](const fs::path& p){return p.parent_path()==fs::current_path()&&p.filename().wstring().starts_with(L"tab-sample-");};
            if(GetEnvironmentVariableW(L"LPDF_TAB_MEMORY",nullptr,0)&&extra.size()==29&&sample(initial)&&std::all_of(extra.begin(),extra.end(),sample)){
                wchar_t value[12]{};
                const auto len=GetEnvironmentVariableW(L"LPDF_TAB_ROUNDS",value,12);
                const int rounds=len&&len<12?std::clamp(_wtoi(value),1,5):1;
                if(GetEnvironmentVariableW(L"LPDF_TAB_HIDE_SIDE",nullptr,0))sidebar_->Visible(false);
                window_.SetInterval(rounds>1?.065f:.14f,[this,initial,rounds,round=1,files=std::move(extra),stage=0,step=0,due=0ull,ref=uint64_t{}]() mutable {
                    const auto now=GetTickCount64();
                    if(closing_||busy_||opening_||DialogActive()||now<due||!pendingOpen_.empty())return;
                    if(stage==6){closing_=true;window_.Close();return;}
                    if(stage!=5&&(!activeDocument_||!loaded_||info_.dirty||source_.parent_path()!=fs::current_path()||
                       !source_.filename().wstring().starts_with(L"tab-sample-")))return;
                    auto record=[&](const char* phase){
                        const auto m=ProcessMemory();DWORD handles=0;GetProcessHandleCount(GetCurrentProcess(),&handles);
                        const auto reference=FindDocument(ref);
                        std::ofstream("tab-memory.csv",std::ios::app)<<phase<<","<<documents_.size()<<","<<m.privateMb<<","<<m.workingMb
                            <<","<<handles<<","<<cacheIds_.size()<<","<<retiredWorkers_.size()<<","<<(reference&&reference->memoryReleased)
                            <<","<<std::count_if(documents_.begin(),documents_.end(),[](const auto& d){return d->memoryReleased;})<<","<<round
                            <<","<<sidebar_->Visible()<<","<<canvas_->AbsoluteBounds().w<<","<<canvas_->ActualZoom()<<"\n";
                    };
                    if(stage==0){
                        const size_t n=documents_.size();
                        if(n==1||n==10||n==20){
                            record("opening");const size_t end=n==1?9:n+9;
                            OpenFiles(std::vector<fs::path>(files.begin()+n-1,files.begin()+end));return;
                        }
                        if(n!=30)return;
                        record("opened");stage=1;return;
                    }
                    if(stage==1){
                        if(step<30){
                            const auto id=documents_[step]->id;
                            BeginTabProbe(canvas_,(round-1)*30+step+1);
                            const auto start=std::chrono::steady_clock::now();ActivateDocument(id);
                            if(activeDocument_&&activeDocument_->id==id){
                                const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
                                std::ofstream("tab-switch.txt",std::ios::app)<<us<<"\n";++step;
                            }
                            return;
                        }
                        record("cycled");ref=documents_.front()->id;SetSplit(1,ref);stage=2;due=now+(rounds>1?1000:12000);return;
                    }
                    if(stage==2){
                        if(!splitMode_||reference_.id!=ref||!reference_.pageCount)return;
                        record("splitIdle");SetSplit(0);stage=3;return;
                    }
                    if(stage==3){
                        if(documents_.size()>1){CloseDocument(activeDocument_->id);return;}
                        stage=4;due=now+(rounds>1?250:2000);return;
                    }
                    if(!retiredWorkers_.empty())return;
                    if(stage==4){
                        record("oneLeft");stage=5;due=now+2000;CloseDocument(activeDocument_->id);return;
                    }
                    if(!documents_.empty()||activeDocument_)return;
                    record("closed");
                    if(round<rounds){
                        ++round;stage=0;step=0;ref=0;due=now+400;
                        Open(initial);return;
                    }
                    // Keep the process alive long enough to sample the zero-tab thread count.
                    stage=6;due=now+450;
                });
            }else OpenFiles(std::move(extra));
            if(GetEnvironmentVariableW(L"LPDF_TAB_CYCLE",nullptr,0)){
                const bool stress=GetEnvironmentVariableW(L"LPDF_TAB_STRESS",nullptr,0)!=0;
                window_.SetInterval(stress?.06f:.18f,[this,stress,step=0]() mutable {
                    if(step>=(stress?500:100)||closing_||busy_||opening_||DialogActive()||documents_.size()!=(stress?20u:10u)||!activeDocument_)return;
                    const auto id=documents_[step%documents_.size()]->id;
                    if(id==activeDocument_->id&&step==0)return;
                    BeginTabProbe(canvas_,step+1);
                    const auto begin=std::chrono::steady_clock::now();ActivateDocument(id);
                    if(!activeDocument_||activeDocument_->id!=id)return;
                    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count();
                    auto m=ProcessMemory();++step;
                    std::ofstream("cycle.txt",std::ios::app)<<step<<" "<<id<<" "<<us<<" "<<m.privateMb<<" "<<m.workingMb<<" "<<GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<<" "<<GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<<"\n";
                });
            }
        }
        wchar_t dimensions[40]{};GetEnvironmentVariableW(L"LPDF_SMOKE_SIZE",dimensions,40);int width=0,height=0;
        if(swscanf_s(dimensions,L"%dx%d",&width,&height)==2&&width>=1050&&height>=720){
            auto hwnd=static_cast<HWND>(window_.NativeHandle());float scale=GetDpiForWindow(hwnd)/96.0f;
            SetWindowPos(hwnd,nullptr,0,0,static_cast<int>(width*scale),static_cast<int>(height*scale),SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        }
        if(GetEnvironmentVariableW(L"LPDF_SMOKE_PAGED",nullptr,0))SetPaged(true,false);
        // Optional reader benchmark: 12 distinct scales and a return to fit-page.
        if(GetEnvironmentVariableW(L"LPDF_SHADOW_STRESS",nullptr,0)){
            window_.SetTimeout(2.2f,[this]{
                window_.SetInterval(.18f,[this,step=0]() mutable {
                    if(step>12||!loaded_||busy_||closing_)return;
                    if(step<12)canvas_->Zoom((.60f+.08f*step)/canvas_->ZoomValue());
                    else{canvas_->FitPage();std::ofstream("zoom-finished.txt")<<step;}
                    ++step;
                });
            });
        }
        window_.SetTimeout(3,[this,initial]{
            wchar_t value[8]{};GetEnvironmentVariableW(L"LPDF_SMOKE_MODE",value,8);int mode=std::clamp(_wtoi(value),0,3);
            if(mode==3&&!initial.empty())Queue({initial,initial.parent_path()/L"Word转换.pdf"});else Mode(mode);
            if(mode==1&&!annotations_.empty()){Select(page_,annotations_.front().id);canvas_->Selection(page_,annotations_,annotation_);}
            wchar_t dialogName[16]{};if(GetEnvironmentVariableW(L"LPDF_SMOKE_DIALOG",dialogName,16)){const std::wstring d=dialogName;if(d==L"settings")ShowSettings();else if(d==L"background")ShowBackgroundPicker();else if(d==L"security")ShowSecurityDialog();else if(d==L"more")ShowMoreMenu();else if(d==L"field"){FormField f;f.name=L"notes";f.type=FieldType::Text;f.multiline=true;EditFieldText(page_,f,L"",L"");}else if(d==L"note"){Annotation a;a.id=-1;a.type=Tool::Note;EditNote(page_,a);}}
            wchar_t side[8]{};if(GetEnvironmentVariableW(L"LPDF_SMOKE_SIDE",side,8)){const int n=std::clamp(_wtoi(side),0,2);sideTabs_->SelectedIndex(n);SidePanel(n);}
        });
        // 签名冒烟：LPDF_SIGNATURE_SMOKE 指定输出文件时，走一遍签名 / 日期 / ✓ / ✗ 的放置链路后另存并退出。
        wchar_t signatureTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_SIGNATURE_SMOKE",signatureTest,MAX_PATH))window_.SetTimeout(3.5f,[this,output=fs::path(signatureTest)]{SignatureSmoke(output,0);});
        // 表单冒烟：LPDF_FORM_SMOKE 指定输出文件时，走一遍 复选 / 单选 / 下拉 / 文本 / 下一项 的填写链路后另存并退出。
        wchar_t formTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_FORM_SMOKE",formTest,MAX_PATH))window_.SetTimeout(3.5f,[this,output=fs::path(formTest)]{FormSmoke(output,0);});
        // 涂黑冒烟：LPDF_REDACT_SMOKE 指定输出文件时，搜索 → 标记 → 应用并另存后退出。
        wchar_t redactTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_REDACT_SMOKE",redactTest,MAX_PATH))window_.SetTimeout(3.5f,[this,output=fs::path(redactTest)]{RedactionSmoke(output,0);});
        // 打印预览冒烟：LPDF_PRINT_PREVIEW_SMOKE 指定输出目录，检查各种排版的预览后打印到 PDF 并退出。
        wchar_t previewTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_PRINT_PREVIEW_SMOKE",previewTest,MAX_PATH))window_.SetTimeout(3.5f,[this,dir=fs::path(previewTest)]{PrintPreviewSmoke(dir,0);});
        // 剪贴板冒烟：LPDF_CLIPBOARD_SMOKE 指定输出目录（测试程序事先把位图放到剪贴板）。
        wchar_t clipTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_CLIPBOARD_SMOKE",clipTest,MAX_PATH))window_.SetTimeout(3.5f,[this,dir=fs::path(clipTest)]{ClipboardSmoke(dir,0);});
        wchar_t rotateTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_ROTATE_SMOKE",rotateTest,MAX_PATH))window_.SetTimeout(3.5f,[this,dir=fs::path(rotateTest)]{RotationSmoke(dir,0);});
        wchar_t zoomTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_ZOOM_SMOKE",zoomTest,MAX_PATH))window_.SetTimeout(3.5f,[this,dir=fs::path(zoomTest)]{ZoomSmoke(dir,0);});
        wchar_t speechTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_SPEECH_SMOKE",speechTest,MAX_PATH))window_.SetTimeout(3.5f,[this,dir=fs::path(speechTest)]{SpeechSmoke(dir,0);});
        // 打印测试：LPDF_PRINT_TO 指定输出文件时，载入后自动打印全部页面到该文件。
        wchar_t printTest[MAX_PATH]{};
        if(GetEnvironmentVariableW(L"LPDF_PRINT_TO",printTest,MAX_PATH))window_.SetTimeout(4,[this]{if(loaded_&&!busy_)Print();});
        wchar_t closeTest[8]{};
        if(GetEnvironmentVariableW(L"LPDF_SMOKE_CLOSE",closeTest,8)){
            window_.SetTimeout(4,[this]{
                if(loaded_&&!busy_)Task(L"退出测试",[](Engine&e,const Cancel&){e.document.MarkDirty();},
                    [this]{window_.Close();});
            });
        }
        wchar_t timeoutText[16]{};float timeout=15;
        if(GetEnvironmentVariableW(L"LPDF_SMOKE_TIMEOUT",timeoutText,16))timeout=std::clamp(static_cast<float>(_wtof(timeoutText)),5.0f,120.0f);
        window_.SetTimeout(timeout,[this]{if(GetEnvironmentVariableW(L"LPDF_WORKSPACE_TEST",nullptr,0)&&workspaceSmokeStage_<100)workspaceSmokeExit_=2;closing_=true;window_.Close();});
    }
    const int result=app_.Run();workspaceClock.request_stop();
    RunPendingUpdate();   // 用户确认过的升级：窗口关闭（未保存文档已逐份确认）后才启动安装
    return workspaceSmokeExit_?workspaceSmokeExit_:result;
}
void Application::BuildReference(ReferenceView& view,Column& pane){
    pane.Spacing(4);pane.Clip(true);
    auto& header=pane.Add<Row>();header.Spacing(4);
    view.title=&Btn(header,L"对照文件",[this,&view]{ChooseReference(view);});view.title->Grow();
    Btn(header,L"编辑 / 交换",[this,&view]{SwapReference(view);}).ToolTip(L"将对照文档切到主窗格编辑，两边交换阅读位置");
    if(!view.window)Btn(header,L"×",[this]{SetSplit(0);}).ToolTip(L"关闭分屏（不关闭文件）");
    auto& tools=pane.Add<Row>();tools.Spacing(3);view.tools=&tools;
    Btn(tools,L"‹",[&view]{view.canvas->StepPage(-1);});
    view.page=&tools.Add<lg::Input>(L"",lg::InputSize::Small).Width(60).Text(L"1").OnSubmit([&view]{
        const int p=_wtoi(view.page->Text().c_str());
        if(p>0&&p<=view.pageCount)view.canvas->GoTo(p-1);
        view.page->Text(std::to_wstring(view.canvas->CurrentPage()+1));
    });Width(*view.page,44);
    view.count=&tools.Add<ui::TextLabel>(L"",TextRole::Caption);
    Btn(tools,L"›",[&view]{view.canvas->StepPage(1);});
    Btn(tools,L"−",[&view]{view.canvas->Zoom(1/1.2f);});
    Btn(tools,L"＋",[&view]{view.canvas->Zoom(1.2f);});
    Btn(tools,L"适页",[&view]{view.canvas->FitPage();});
    Btn(tools,L"适宽",[&view]{view.canvas->FitWidth();});
    view.canvas=&pane.Add<PdfCanvas>();view.canvas->Grow();WireReference(view);
}
void Application::Build(){
    // 液态玻璃：整个窗口（含标题栏）放进 lg::GlassHost，玻璃控件折射它流动的彩色背景；浅色 / 深色两套。
    auto& shell=window_.Root();shell.Padding(0,0);shell.Spacing(0);shell.Background(ui::BaseColor(true));
    auto& host=shell.Add<lg::GlassHost>();glassHost_=&host;host.Grow();
    host.Scheme(lg::Scheme::Dark);host.BackdropShader(ui::Backdrop(true));host.BackdropPointer(true);host.Material(lg::MaterialKind::Regular);
    host.Padding(0,0);host.Spacing(0);
    ThemeOverride compact{};compact.input_height=34;compact.radius_control=6;compact.list_row_height=44;host.Style(compact);
    // 玻璃标题栏：图标 + 名称、文档标签（一滴清透玻璃托着选中标签）、分屏 / 明暗切换、三颗玻璃窗口珠。
    // 两层：底下是标题栏 + 界面，上面是玻璃对话框层（打开时盖住整页）。
    auto& layers=host.Add<ZStack>();layers.Grow();layers.AlignH(CrossAlign::Stretch);layers.AlignV(CrossAlign::Stretch);
    auto& menuArea=layers.Add<lg::ContextArea>();
    menus_.Attach(menuArea,[this,alive=alive_](std::function<void()> fn){window_.Dispatcher().Post([alive,fn=std::move(fn)]{if(alive->load())fn();});});
    auto& chrome=menuArea.Add<Column>();chrome.Spacing(0);
    frame_=&chrome.Add<lg::WindowFrame>(window_);
    startup::Mark("frame-ready");
    frame_->Title(L"LumenPDF").Icon(lg::Icon::Pdf02);
    startup::Mark("caption");
    if(!ui::AppIconImage().Empty())frame_->Icon(ui::AppIconImage());
    // 全窗提示：所有控件的 .ToolTip(text) 都由这一枚接管，画成 Caption 12px 的玻璃胶囊（替代窗口原生的黑色大提示）。
    chrome.Add<lg::Tooltip>().Track(window_);
    documentBar_=&frame_->Content().Add<ui::PassRow>();documentBar_->Spacing(6);documentBar_->AlignCross(CrossAlign::Center);documentBar_->Grow();documentBar_->Visible(false);
    documentTabs_=&documentBar_->Add<ui::PdfTabs>();documentTabs_->Grow();
    documentTabs_->OnAdd([this]{ChooseOpen();});documentTabs_->ToolTip(L"打开文件到新标签页 · Ctrl+O");
    documentTabs_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t){if(syncingTabs_)return;const auto id=documentTabs_->SelectedId();uint64_t target=0;try{target=std::stoull(id);}catch(...){return;}if(activeDocument_&&target!=activeDocument_->id){syncingTabs_=true;documentTabs_->SelectedId(std::to_wstring(activeDocument_->id));syncingTabs_=false;ActivateDocument(target);}});
    documentTabs_->OnTabClosing([this](std::wstring_view id){if(syncingTabs_)return true;uint64_t target=0;try{target=std::stoull(std::wstring(id));}catch(...){return false;}window_.Dispatcher().Post([this,target]{CloseDocument(target);});return false;});
    splitButton_=&Btn(*documentBar_,L"分屏",[this]{ShowSplitMenu();});splitButton_->Glyph(glyph::kLayers).ToolTip(L"分屏对照：左右 / 上下 / 跨显示器");
    frameSpacer_=&frame_->Content().Add<ui::PassRow>();frameSpacer_->Grow();
    themeButton_=&frame_->Content().Add<ui::PdfButton>(L"");themeButton_->Glyph(glyph::kMoon);
    themeButton_->ToolTip(L"切换浅色 / 深色界面").AccessibleName(L"切换明暗");
    themeButton_->OnClick([this]{settings_.theme=dark_?1:2;ApplyTheme();SaveSettings();});
    auto& root=chrome.Add<Column>();body_=&root;root.Grow();root.Padding(16,4);root.Spacing(12);
    // 操作条：左侧文件名 + 保存状态，右侧常用操作（一块融合的玻璃胶囊）+ 打开 / 新建 / 更多 / 另存为。
    header_=&root.Add<Row>();header_->Spacing(8);header_->AlignCross(CrossAlign::Center);
    titleSep_=&header_->Add<ui::TextLabel>(L"",TextRole::Caption);titleSep_->Secondary(true);
    name_=&header_->Add<ui::TextLabel>(L"",TextRole::BodyStrong);name_->AccessibleName(L"当前文件");name_->Margin(4,0);
    dirtyMark_=&header_->Add<ui::TextLabel>(L"",TextRole::Caption);dirtyMark_->Tone(lg::LabelTone::Warning);dirtyMark_->Margin(6,0);
    header_->Add<ui::TextLabel>().Grow();
    auto& actions=ui::Floating(header_->Add<ui::GlassRow>(),20);actions.Padding(4,2);actions.Spacing(0);actions.AlignCross(CrossAlign::Center);
    homeButton_=&Btn(actions,L"主页",[this]{Home(!home_);});homeButton_->Glyph(glyph::kHome).Text(L"").ToolTip(L"主页 · 最近打开").AccessibleName(L"主页");
    undo_=&Btn(actions,L"撤销",[this]{if(info_.canUndo)Task(L"撤销",[](Engine&e,const Cancel&){e.document.Undo();});});
    redo_=&Btn(actions,L"重做",[this]{if(info_.canRedo)Task(L"重做",[](Engine&e,const Cancel&){e.document.Redo();});});
    copyPageButton_=&Btn(actions,L"复制本页",[this]{Copy(page_);});copyPageButton_->Text(L"").ToolTip(L"复制本页为图片").AccessibleName(L"复制本页");
    printButton_=&Btn(actions,L"打印",[this]{Print();});printButton_->Text(L"").ToolTip(L"打印预览与打印  ·  Ctrl+P").AccessibleName(L"打印");
    Btn(*header_,L"打开",[this]{ChooseOpen();},ButtonKind::Standard);
    Btn(*header_,L"新建",[this]{NewDocument();});
    moreButton_=&Btn(*header_,L"更多",[this]{ShowMoreMenu();});moreButton_->Glyph(glyph::kMore).Text(L"").ToolTip(L"更多：新窗口、导出、加密、设置").AccessibleName(L"更多");
    save_=&Btn(*header_,L"另存为",[this]{Save();},ButtonKind::Primary);
    // 左侧模式栏：阅读 / 批注 / 页面 / 合并。选中项常驻一滴模式色的实色玻璃，换模式时旧滴缩回、新滴凝出。
    auto& workspace=root.Add<Row>();workspace.Grow();workspace.Spacing(12);
    rail_=&workspace.Add<Column>();rail_->Spacing(6);
    const wchar_t* labels[]{L"阅读",L"批注",L"页面",L"合并"};
    const wchar_t* railTips[]{L"阅读：浏览、搜索、缩放",L"批注：高亮、文字、形状、签名",L"页面：旋转、插入、提取、删除、重排",L"合并：多个文件合并为一个 PDF"};
    for(int i=0;i<4;++i){
        auto& item=rail_->Add<ui::RailButton>(labels[i]);
        static const lg::Icon railIcons[]{lg::Icon::BookOpen01,lg::Icon::PenTool02,lg::Icon::Files01,lg::Icon::Combine};
        item.Look(railIcons[i],ui::ModeRgb[i]);
        item.ToolTip(railTips[i]).AccessibleName(labels[i]);item.OnClick([this,i]{home_=false;Mode(i);SetBusy(busy_);});
        modes_.push_back(&item);
    }
    rail_->Add<ui::TextLabel>().Grow();
    auto& settingsButton=rail_->Add<ui::PdfButton>(L"");settingsButton.Glyph(glyph::kSettings).Height(40);
    settingsButton.ToolTip(L"设置").AccessibleName(L"设置");settingsButton.OnClick([this]{ShowSettings();});settingsButton.Margin(12,8);
    // 工作区外包一层 ZStack：主页 / 合并模式下的状态 toast 叠在工作区底部。
    auto& workShell=workspace.Add<ZStack>();workShell.Grow();
    auto& workArea=workShell.Add<Column>();workArea.Grow();workArea.Spacing(12);
    // 主页：左侧为主要操作（品牌只在标题栏出现一次），右侧为最近打开（继续阅读卡片 + 按时间分组的列表）。
    auto& welcome=workArea.Add<DropColumn>();welcomePane_=&welcome;welcome.Grow();welcome.Spacing(0);
    welcome.dropped=[this](std::vector<fs::path> files){OpenFiles(std::move(files));};
    auto& home=welcome.Add<Row>();home.Grow();home.Spacing(28);home.Padding(8,4);
    auto& hero=home.Add<ui::GlassColumn>();hero.Radius(26).Coverage(.62f);Width(hero,300);hero.Spacing(12);hero.Padding(24,28);
    // 标题栏已有图标与“LumenPDF”，这里不再重复品牌：与右侧“最近打开”对称，直接给出开始操作。
    hero.Add<ui::TextLabel>(L"开始",TextRole::Title).MinSize({0,32});
    hero.Add<ui::TextLabel>(L"打开、合并或新建 PDF",TextRole::Caption).Secondary(true).Wrap(true).MinSize({0,18});
    auto& heroActions=hero.Add<Column>();heroActions.Spacing(8);heroActions.Margin(0,6);
    Btn(heroActions,L"打开文档",[this]{ChooseOpen();},ButtonKind::Primary).Height(42).Role(TextRole::BodyStrong).ToolTip(L"打开文档  ·  Ctrl+O");
    Btn(heroActions,L"合并文件",[this]{Mode(3);},ButtonKind::Standard).Glyph(ui::Merge).Height(40).Role(TextRole::Body);
    Btn(heroActions,L"新建空白 PDF",[this]{NewDocument();}).Glyph(glyph::kAdd).Height(40).Role(TextRole::Body);
    Btn(heroActions,L"从剪贴板新建",[this]{PasteFromClipboard(PasteIntent::NewDocument);}).Glyph(glyph::kImage).Height(40).Role(TextRole::Body).ToolTip(L"用截图或复制的图片新建 PDF  ·  Ctrl+V");
    hero.Add<ui::TextLabel>().Grow();
    defaultApp_=&Btn(hero,L"设为默认 PDF 阅读器",[this]{MakeDefault();});
    defaultApp_->Glyph(glyph::kPin).ToolTip(L"双击 PDF 时用 LumenPDF 打开。Windows 需要你在“默认应用”中确认").Margin(0,4);
    auto& dropHint=hero.Add<ui::GlassColumn>();dropHint.Radius(16).Coverage(.35f);dropHint.Spacing(4);dropHint.Padding(14,12);
    auto& dropRow=dropHint.Add<Row>();dropRow.Spacing(8);dropRow.AlignCross(CrossAlign::Center);
    dropRow.Add<ui::IconBox>(glyph::kUpload).Box(20).IconSize(13);
    dropRow.Add<ui::TextLabel>(L"拖入文件即可打开",TextRole::CaptionStrong);
    dropHint.Add<ui::TextLabel>(L"多个文件在同一窗口的标签页中打开",TextRole::Caption).Secondary(true);
    // 隐私说明原在品牌简介里，保留为底部一行小字。
    // 左栏内容宽约 252 px：文字占满剩余宽度并自动换行，不能超出卡片。
    auto& footnote=hero.Add<Row>();footnote.Spacing(6);footnote.AlignCross(CrossAlign::Start);footnote.Margin(0,4);
    footnote.Add<ui::IconBox>(glyph::kShield).Box(16).IconSize(11);
    auto& footnoteText=footnote.Add<ui::TextLabel>(L"文件只在本机处理 · 支持 PDF、Word、Excel、PPT、TXT、图片",TextRole::Caption);
    footnoteText.Tone(lg::LabelTone::Tertiary);footnoteText.Wrap(true);footnoteText.Grow();
    auto& recentColumn=home.Add<Column>();recentColumn.Grow();recentColumn.Spacing(14);recentColumn.Padding(0,8);
    auto& recentHeader=recentColumn.Add<Row>();recentHeader.Spacing(10);recentHeader.AlignCross(CrossAlign::Center);
    auto& titles=recentHeader.Add<Column>();titles.Grow();titles.Spacing(2);
    titles.Add<ui::TextLabel>(L"最近打开",TextRole::Title).MinSize({0,32});
    recentCount_=&titles.Add<ui::TextLabel>(L"",TextRole::Caption);recentCount_->Secondary(true).MinSize({0,18});
    recentFilter_=&recentHeader.Add<lg::Input>(L"筛选文件名或文件夹",lg::InputSize::Small).StartIcon(lg::Icon::Search01).AccessibleName(L"筛选最近打开的文件");Width(*recentFilter_,240);
    recentFilter_->OnTextChanged([this](std::wstring_view value){recentView_->Filter(std::wstring(value));});
    clearRecent_=&Btn(recentHeader,L"清除历史",[this]{
        Confirm(L"清除最近打开记录？",L"已固定的文件会保留，文件本身不受影响。",[this](bool yes){if(yes){recent_.Clear(true);recent_.Save();RefreshRecent();}},L"清除",L"取消");
    });
    recentView_=&recentColumn.Add<RecentView>();recentView_->Grow();
    recentView_->popup_menu=[this](const lpdf::Menu& menu,lg::Point at){return menus_.Open(menu,at);};
    recentView_->open=[this](const fs::path& path){
        if(loaded_&&!source_.empty()&&RecentFiles::SamePath(path,source_)){Home(false);return;}
        std::error_code error;if(!fs::exists(path,error)){ForgetRecent(path);return;}
        Open(path);
    };
    recentView_->browse=[this]{ChooseOpen();};
    recentView_->remove=[this](const fs::path& path){recent_.Remove(path);recent_.Save();RefreshRecent();};
    recentView_->pin=[this](const fs::path& path,bool pinned){recent_.Pin(path,pinned);recent_.Save();RefreshRecent();};
    recentView_->reveal=[](const fs::path& path){
        if(PIDLIST_ABSOLUTE item=ILCreateFromPathW(path.c_str())){SHOpenFolderAndSelectItems(item,0,nullptr,0);ILFree(item);}
    };
    recentView_->copy_path=[this](const fs::path& path){try{Clipboard(static_cast<HWND>(window_.NativeHandle()),path.wstring());status_->Text(L"已复制路径");}catch(const std::exception& e){Fail(ErrorText(e));}};
    recentView_->request_info=[this](const fs::path& path,int64_t opened){
        auto post=window_.Dispatcher();auto alive=alive_;
        // 低优先级：只做存在性、大小与首页缩略图；用独立的 Document 和独立线程，不影响、不阻塞当前打开的文档。
        if(!alive->load())return;
        if(!thumbWorker_)thumbWorker_=std::make_shared<Worker>();
        thumbWorker_->Submit([this,post,alive,path,opened,previews=previewAbort_](Engine&){
            if(!alive->load())return;
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
            RecentInfo info;std::error_code error;
            const auto status=fs::status(path,error);
            if(error||!fs::is_regular_file(status)){info.state=RecentInfo::State::Missing;}
            else{
                info.state=RecentInfo::State::Present;info.bytes=fs::file_size(path,error);
                // 磁盘缓存按“路径 + 大小 + 修改时间”命中：命中时不再打开文档（大图纸首页渲染要数秒 CPU）。
                const auto identity=FileKind(path)==InputFileKind::Pdf?thumbcache::FileIdentity(path):std::wstring{};
                const auto cacheKey=thumbcache::Key(identity,L"recent");
                std::optional<thumbcache::Entry> cached;if(!cacheKey.empty())cached=thumbcache::Load(cacheKey);
                if(cached){info.pages=cached->pages;info.locked=cached->locked;info.thumb=std::move(cached->bitmap);}
                else if(FileKind(path)==InputFileKind::Pdf&&info.bytes<256ull*1024*1024){
                    // 读取前后身份一致才写缓存（读取期间文件被改写则本次不存）；需要密码的只记标志，损坏的不存。
                    const auto store=[&](const thumbcache::Entry& entry){if(!cacheKey.empty()&&thumbcache::FileIdentity(path)==identity)thumbcache::Store(cacheKey,entry);};
                    try{
                        Document preview;
                        {std::lock_guard lock(previews->mutex);if(previews->stopped)return;previews->current=&preview;}
                        // 声明在 preview 之后：先注销再销毁预览文档。
                        struct Unregister{PreviewAbort& slot;~Unregister(){std::lock_guard lock(slot.mutex);slot.current=nullptr;}} unregister{*previews};
                        preview.OpenForPreview(path);
                        info.pages=preview.PageCountForPreview();
                        if(info.pages>0){
                            const auto first=preview.PreviewGeometry(0);
                            info.thumb=preview.Render(0,RecentThumbScale(first));
                        }
                        store({info.thumb,info.pages,false});
                    }catch(const PasswordRequired&){info.locked=true;store({{},0,true});}
                    catch(const Cancelled&){return;}   // 退出时被中止：不再投递结果
                    catch(...){/* 损坏或暂不支持的文件：仅显示图标与大小。 */}
                }
            }
            if(!alive->load())return;
            post.Post([this,alive,path,opened,info=std::move(info)]()mutable{if(alive->load())recentView_->AcceptInfo(path,opened,std::move(info));});
        },false);
    };
    // 打开中：文档还在后台解析/转换时占据阅读区，不再露出主页。
    openingPane_=&workArea.Add<Column>();openingPane_->Grow();openingPane_->Spacing(14);
    openingPane_->AlignMain(MainAlign::Center);openingPane_->AlignCross(CrossAlign::Center);openingPane_->Visible(false);
    openingRing_=&openingPane_->Add<ui::Spin>();openingRing_->Box(44);
    openingTitle_=&openingPane_->Add<ui::TextLabel>(L"",TextRole::BodyStrong);openingTitle_->MinSize({0,22});
    openingBar_=&openingPane_->Add<ui::Bar>();openingBar_->AccessibleName(L"打开进度");Width(*openingBar_,320);openingBar_->Visible(false);
    openingDetail_=&openingPane_->Add<ui::TextLabel>(L"",TextRole::Caption);openingDetail_->Secondary(true).MinSize({0,18});
    Btn(*openingPane_,L"取消打开",[this]{if(busy_)RequestCancel();}).Glyph(glyph::kClose).Margin(0,6);
    readPane_=&workArea.Add<Column>();readPane_->Grow();readPane_->Spacing(8);
    // 合并预览提示条：说明当前是临时预览，并提供保存与结束预览的入口。
    previewBar_=&ui::Floating(readPane_->Add<ui::GlassRow>(),18);previewBar_->Spacing(8);previewBar_->AlignCross(CrossAlign::Center);previewBar_->Padding(12,6);
    previewBar_->Visible(false);
    previewBar_->Add<ui::IconBox>(ui::Merge).Box(22).IconSize(14);
    previewText_=&previewBar_->Add<ui::TextLabel>(L"合并预览",TextRole::Caption);previewText_->Grow();
    Btn(*previewBar_,L"返回合并列表",[this]{ClosePreview(true);}).Glyph(glyph::kArrowLeft).ToolTip(L"结束预览并回到合并列表，可调整顺序后重新生成  ·  Esc");
    Btn(*previewBar_,L"关闭预览",[this]{ClosePreview(false);}).Glyph(glyph::kClose).ToolTip(L"结束预览并回到主页；合并列表保留");
    Btn(*previewBar_,L"保存合并结果…",[this]{Save(true);},ButtonKind::Primary).Glyph(glyph::kSave);
    auto& body=readPane_->Add<Row>();body.Grow();body.Spacing(2);
    // 侧栏外壳：内容列 + 右边缘拖动条（拖动调整宽度，松手后保存）。间距由拖动条补足，与原来一致。
    auto& sideHost=body.Add<Row>();sideHost.Spacing(0);sidebar_=&sideHost;
    auto& sidebar=sideHost.Add<ui::GlassColumn>();sidebar.Radius(22).Coverage(.5f);Width(sidebar,260);sidebar.Spacing(12);sidebar.Padding(10,10);sideColumn_=&sidebar;
    auto& grip=sideHost.Add<ui::SeamGrip>();grip.Thickness(8);
    grip.OnDrag([this](float dx){SetSidebarWidth(sidebarWidth_+dx,false);});
    grip.OnDragEnded([this]{SetSidebarWidth(sidebarWidth_,true);status_->Text(L"侧栏宽度 "+std::to_wstring(settings_.sidebarWidth)+L" 像素（已保存）");});
    // 侧栏：缩略图 / 目录（可折叠树）/ 批注列表，分段切换。
    sideTabs_=&sidebar.Add<ui::SideTabs>();sideTabs_->Role(TextRole::Caption);
    sideTabs_->AddItem(L"缩略图");sideTabs_->AddItem(L"目录");sideTabs_->AddItem(L"批注");sideTabs_->AddItem(L"搜索");sideTabs_->SelectedIndex(0);
    sideTabs_->AccessibleName(L"侧栏内容");
    sideTabs_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t now){
        SidePanel(static_cast<int>(now));
        // 记住上次选中的侧栏页，下次启动沿用。
        if(settings_.sidebarTab!=sidePanel_){settings_.sidebarTab=sidePanel_;SaveSettings();}
    });
    searchPanel_=&sidebar.Add<Column>();searchPanel_->Grow();searchPanel_->Visible(false);
    auto& searchActions=searchPanel_->Add<Row>();searchActions.Spacing(4);
    Btn(searchActions,L"选项",[this]{SearchSettings();});Btn(searchActions,L"停止",[this]{if(searchCancel_)searchCancel_->store(true);hitLabel_->Text(L"已停止");});
    searchResults_=&searchPanel_->Add<ui::VList>();searchResults_->Grow();searchResults_->ItemTextRole(TextRole::Caption);
    searchResults_->EmptyTitle(L"没有搜索结果").EmptyHint(L"输入关键字后回车；扫描件需要先 OCR");
    searchResults_->ItemText([this](size_t n,std::wstring& text){text=n<hits_.size()?L"第 "+std::to_wstring(hits_[n].page+1)+L" 页":L"";});
    searchResults_->ItemSecondaryText([this](size_t n,std::wstring& text){text=n<hits_.size()?hits_[n].context:L"";});
    searchResults_->OnActivate([this](size_t n){if(n>=hits_.size())return;hit_=static_cast<int>(n)-1;Hit(1);});
    thumbs_=&sidebar.Add<PdfCanvas>(PdfCanvas::View::Thumbnails);thumbs_->Grow();
    outline_=&sidebar.Add<ui::VList>();outline_->Grow();outline_->Visible(false);outline_->EmptyTitle(L"没有目录").EmptyHint(L"此文档未包含书签").EmptyGlyph(glyph::kBookmark);
    outlineTree_=&sidebar.Add<ui::VTree>();outlineTree_->Grow();outlineTree_->Visible(false);outlineTree_->Role(TextRole::Caption);outlineTree_->AccessibleName(L"文档目录");
    outlineTree_->ItemText([this](size_t n,std::wstring& s){s=n<info_.outline.size()?info_.outline[n].title:L"";});
    auto jump=[this](size_t n){if(outlineSync_||n>=info_.outline.size())return;PushHistory();Page(info_.outline[n].page,true);};
    outlineTree_->OnSelectionChanged(jump);outlineTree_->OnActivate(jump);
    // 整理模式：平铺列表按层级缩进，拖动行（连同其子书签）重排；层级用 ←/→ 调整。
    outlineEdit_=&sidebar.Add<ui::VList>();outlineEdit_->Grow();outlineEdit_->Visible(false);outlineEdit_->ItemTextRole(TextRole::Caption);
    outlineEdit_->AccessibleName(L"整理书签");outlineEdit_->CanReorder(true);
    outlineEdit_->ItemText([this](size_t n,std::wstring& s){
        s.clear();if(n>=info_.outline.size())return;
        s.assign(static_cast<size_t>(std::clamp(info_.outline[n].depth,0,12))*2,L'\u2003');s+=info_.outline[n].title;
    });
    outlineEdit_->ItemSecondaryText([this](size_t n,std::wstring& s){s=n<info_.outline.size()?L"第 "+std::to_wstring(info_.outline[n].page+1)+L" 页":L"";});
    outlineEdit_->OnActivate([this](size_t n){if(n<info_.outline.size()){PushHistory();Page(info_.outline[n].page,true);}});
    outlineEdit_->OnReordered([this](size_t from,size_t to){
        auto items=info_.outline;if(busy_||from>=items.size()||to>=items.size()||from==to){outlineEdit_->ItemCount(items.size(),false);return;}
        // 被拖动的是一整棵子树：先取出，再放到目标行的位置。
        size_t end=from+1;while(end<items.size()&&items[end].depth>items[from].depth)++end;
        if(to>from&&to<end){outlineEdit_->ItemCount(items.size(),false);return;}
        std::vector<OutlineItem> moved(items.begin()+static_cast<ptrdiff_t>(from),items.begin()+static_cast<ptrdiff_t>(end));
        items.erase(items.begin()+static_cast<ptrdiff_t>(from),items.begin()+static_cast<ptrdiff_t>(end));
        size_t at=to>from?to-(end-from)+1:to;
        if(to>from){while(at<items.size()&&at>0&&items[at].depth>moved.front().depth&&items[at-1].depth>=moved.front().depth)++at;}
        at=std::min(at,items.size());
        items.insert(items.begin()+static_cast<ptrdiff_t>(at),moved.begin(),moved.end());
        CommitOutline(std::move(items),L"移动书签",at);
    });
    outlineBar_=&sidebar.Add<Row>();outlineBar_->Spacing(0);outlineBar_->Visible(false);
    auto tool=[this](const wchar_t* glyph,const wchar_t* tip,std::function<void()> fn)->ui::PdfButton&{
        auto& b=outlineBar_->Add<ui::PdfButton>(L"",ButtonKind::Subtle);b.Glyph(glyph);b.ToolTip(tip).AccessibleName(tip);b.OnClick(std::move(fn));return b;
    };
    tool(glyph::kAdd,L"在当前页添加书签",[this]{AddBookmark();});
    tool(glyph::kEdit,L"重命名书签",[this]{RenameBookmark();});
    tool(glyph::kDelete,L"删除书签",[this]{DeleteBookmark();});
    tool(glyph::kArrowUp,L"上移书签",[this]{MoveBookmark(-1);});
    tool(glyph::kArrowDown,L"下移书签",[this]{MoveBookmark(1);});
    tool(glyph::kChevronLeft,L"提升一级",[this]{IndentBookmark(-1);});
    tool(glyph::kChevronRight,L"降低一级（成为上一项的子书签）",[this]{IndentBookmark(1);});
    outlineArrange_=&tool(glyph::kList,L"拖动整理书签",[this]{outlineArranging_=!outlineArranging_;outlineArrange_->Kind(outlineArranging_?ButtonKind::Standard:ButtonKind::Subtle);RebuildOutline();});
    annotationPanel_=&sidebar.Add<Column>();annotationPanel_->Grow();annotationPanel_->Visible(false);annotationPanel_->Spacing(6);
    annotationFilter_=&annotationPanel_->Add<lg::Input>(L"筛选作者、文字或类型",lg::InputSize::Small);annotationFilter_->OnTextChanged([this](std::wstring_view){FilterAnnotations();});
    annotationSort_=&annotationPanel_->Add<ui::Choice>().AddItems({L"按页码",L"按作者",L"按修改时间（新到旧）",L"按类型"}).SelectedIndex(0);
    annotationSort_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t){FilterAnnotations();});
    Btn(*annotationPanel_,L"导出批注摘要…",[this]{ExportAnnotationSummary();});
    annotList_=&annotationPanel_->Add<ui::VList>();annotList_->Grow();
    annotList_->EmptyTitle(L"还没有批注").EmptyHint(L"在“批注”工作区添加的批注会列在这里").EmptyGlyph(glyph::kChat).AccessibleName(L"批注列表");
    annotList_->ItemText([this](size_t n,std::wstring& s){
        if(n>=annotRows_.size()){s.clear();return;}
        const auto& a=annotRows_[n].annotation;
        s=std::wstring(a.type==Tool::Select?L"批注":ui::ToolName(a.type))+L" · 第 "+std::to_wstring(annotRows_[n].page+1)+L" 页";
    });
    annotList_->ItemSecondaryText([this](size_t n,std::wstring& s){
        s.clear();if(n>=annotRows_.size())return;
        s=annotRows_[n].annotation.text;for(auto& ch:s)if(ch==L'\r'||ch==L'\n'||ch==L'\t')ch=L' ';
        if(s.size()>40){s.resize(40);s+=L"…";}
        if(s.empty())s=annotRows_[n].annotation.readOnly?L"只读":L"（无文字）";
        const auto& a=annotRows_[n].annotation;if(!a.author.empty())s=a.author+L" · "+s;
        if(a.modified>0){time_t stamp=static_cast<time_t>(a.modified);tm date{};if(localtime_s(&date,&stamp)==0){wchar_t text[32]{};wcsftime(text,32,L"%Y-%m-%d",&date);s+=L" · "+std::wstring(text);}}
    });
    annotList_->ItemGlyph([this](size_t n,std::wstring& s){
        s.clear();if(n>=annotRows_.size())return;
        s=ui::ToolGlyph(annotRows_[n].annotation.type);
    });
    annotList_->OnActivate([this](size_t n){
        if(n>=annotRows_.size()||busy_)return;
        const auto row=annotRows_[n];
        PushHistory();canvas_->FocusText(row.page,row.annotation.bounds);
        pendingSelect_={row.page,row.annotation.id};
        if(page_==row.page&&!annotations_.empty()){Select(row.page,row.annotation.id);canvas_->Selection(row.page,annotations_,annotation_);pendingSelect_.reset();}
        else Page(row.page,false);
        thumbs_->GoTo(row.page);ShowPageNumber(row.page);
    });
    splitBody_=&body.Add<DocumentSplit>();splitBody_->Grow();splitBody_->Clip(true);
    primaryPane_=&splitBody_->Add<Column>();primaryPane_->Spacing(4);primaryPane_->Clip(true);
    primaryCaption_=&primaryPane_->Add<ui::TextLabel>(L"",TextRole::CaptionStrong);primaryCaption_->Visible(false);
    // v3：画布外包一层 ZStack，悬浮工具坞 / 搜索卡 / 属性卡 / 视图条叠在画布上。悬浮层都是穿透容器，空白处的点击和滚轮仍落到画布。
    auto& stage=primaryPane_->Add<ZStack>();stage.Grow();stage.Clip(true);
    canvas_=&stage.Add<PdfCanvas>();canvas_->Grow();
    canvas_->grid_top=[this]()->float{if(!pageTools_||!pageTools_->Visible())return 0;const auto& t=pageTools_->AbsoluteBounds();const auto& c=canvas_->AbsoluteBounds();return t.h>0?t.y+t.h-c.y:0;};
    canvas_->HandTool(true);   // 阅读默认抓手：拖动平移、原地单击仍跳链接 / 填表单；V 换选择
    auto& overlay=stage.Add<ui::PassStack>();overlay.Grow();tools_=&overlay;
    // 顶部居中卡片层与右上卡片层先于工具坞创建：坞（及展开的色板）绘制在卡片之上，不会被属性卡遮住。
    auto& topLayer=overlay.Add<ui::PassColumn>();topLayer_=&topLayer;topLayer.Grow();topLayer.AlignCross(CrossAlign::Center);topLayer.Padding(12,12);topLayer.Spacing(8);
    auto& rightLayer=overlay.Add<ui::PassColumn>();rightLayer_=&rightLayer;rightLayer.Grow();rightLayer.AlignCross(CrossAlign::End);rightLayer.Padding(22,12);rightLayer.Spacing(8);
    // 左侧竖排工具坞（垂直居中）：选择 / 手型 / 框选放大；批注模式下追加批注工具与签名。
    // 停靠边由 SetDockSide 决定（默认左侧竖排）；顶部手柄可拖到左 / 右 / 顶 / 底吸附，位置记入设置。
    auto& dockLayer=overlay.Add<ui::DockLayer>();dockLayer_=&dockLayer;dockLayer.Grow();dockLayer.Orientation(lg::StackPanel::Orient::Horizontal);
    dockLayer.AlignCross(CrossAlign::Center);dockLayer.Padding(12,12);
    // 坞与颜色色板同组：色板贴在坞的内侧（停左 / 顶时在后，停右 / 底时在前），交叉轴对齐坞末端的颜色点。
    auto& dockGroup=dockLayer.Add<ui::PassColumn>();dockGroup_=&dockGroup;dockGroup.Spacing(8);dockGroup.AlignCross(CrossAlign::End);
    auto palette=[this](lg::StackPanel& parent){
        auto& card=ui::Floating(parent.Add<ui::GlassColumn>());card.Padding(5,6);card.Spacing(2);card.AlignCross(CrossAlign::Center);card.Visible(false);
        for(uint32_t rgb:ui::AnnotationColors){
            auto& swatch=card.Add<ui::ColorSwatch>(rgb);
            swatch.ToolTip(L"设为此颜色").AccessibleName(L"快捷颜色");swatch.OnClick([this,rgb]{QuickColor(rgb);});
            paletteFocus_.push_back(swatch.BindFocused([this](bool on){if(!on)window_.SetTimeout(.01f,[this]{CheckPaletteFocus();});}));
        }
        return &card;
    };
    colorPalettes_[0]=palette(dockGroup);
    dock_=&ui::Floating(dockGroup.Add<ui::GlassColumn>());dock_->Padding(5,6);dock_->Spacing(3);dock_->AlignCross(CrossAlign::Center);
    colorPalettes_[1]=palette(dockGroup);
    dockGrip_=&dock_->Add<ui::DockGrip>();dockGrip_->ToolTip(L"拖动可吸附到左 / 右 / 顶部 / 底部");dockGrip_->AccessibleName(L"移动工具坞");
    dockGrip_->drag_start=[this](lg::Point at){ShowColorPalette(false);dockLayer_->BeginDrag(at);};
    dockGrip_->drag_move=[this](lg::Point at){dockLayer_->DragTo(at);};
    dockGrip_->drag_end=[this](lg::Point at){const int side=dockLayer_->SideAt(at);dockLayer_->EndDrag();SetDockSide(side,true);QuietTips(*dockGroup_);};
    dockGrip_->drag_cancel=[this]{dockLayer_->EndDrag();};
    selectButton_=&DockBtn(*dock_,ui::Cursor,L"选择  ·  V",[this]{if(canvas_->ZoomBoxActive())canvas_->ZoomBox(false);SetHand(false);if(mode_==1)ChooseTool(Tool::Select);SyncDock();canvas_->Focus();});
    selectButton_->AccessibleName(L"选择");
    handButton_=&DockBtn(*dock_,ui::Hand,L"手型工具：拖动平移页面  ·  H；按住空格临时使用，V 返回选择",[this]{SetHand(!canvas_->HandTool());SyncDock();});
    handButton_->AccessibleName(L"手型工具");
    zoomBoxButton_=&DockBtn(*dock_,ui::ZoomBox,L"框选放大：在页面上拖框放大该区域  ·  Z；Shift+Z 返回",[this]{ToggleZoomBox();SyncDock();});
    zoomBoxButton_->AccessibleName(L"框选放大");
    auto& annotationDock=dock_->Add<Column>();annotationDock.Spacing(3);annotationDock.AlignCross(CrossAlign::Center);annotationTools_=&annotationDock;
    dockSeparators_.push_back(&annotationDock.Add<ui::DockSeparator>());
    auto dockTool=[this,&annotationDock](Tool tool,const wchar_t* key){
        const std::wstring label=ui::ToolName(tool);
        auto& button=DockBtn(annotationDock,ui::ToolGlyph(tool),key?label+L"  ·  "+key:label,[this,tool]{SetHand(false);ChooseTool(tool);});
        button.AccessibleName(label);button.SelectTint(ui::ModeRgb[1]);toolButtons_.push_back({&button,tool});
    };
    dockTool(Tool::Text,L"X");dockTool(Tool::Note,L"S");
    // 标记 / 形状是分组按钮：显示组内上次使用的工具；已选中时再点一次弹出组内工具菜单。
    markupButton_=&DockBtn(annotationDock,ui::ToolGlyph(lastMarkup_),L"标记：高亮 / 下划线 / 删除线  ·  U，Shift+U 切换；选中后再点选择样式",[this]{
        if(mode_==1&&!canvas_->HandTool()&&IsMarkupTool(currentTool_))ToolGroupMenu(*markupButton_,{Tool::Highlight,Tool::Underline,Tool::StrikeOut});
        else{SetHand(false);ChooseTool(lastMarkup_);}
    });
    markupButton_->AccessibleName(L"标记工具");markupButton_->SelectTint(ui::ModeRgb[1]);
    shapeButton_=&DockBtn(annotationDock,ui::ToolGlyph(lastShape_),L"形状：矩形 / 椭圆 / 箭头 / 直线  ·  D / Shift+D 切换；选中后再点选择形状",[this]{
        if(mode_==1&&!canvas_->HandTool()&&IsShapeTool(currentTool_))ToolGroupMenu(*shapeButton_,{Tool::Rectangle,Tool::Ellipse,Tool::Arrow,Tool::Line});
        else{SetHand(false);ChooseTool(lastShape_);}
    });
    shapeButton_->AccessibleName(L"形状工具");shapeButton_->SelectTint(ui::ModeRgb[1]);
    dockTool(Tool::Ink,L"D / Shift+D 切换");dockTool(Tool::Image,nullptr);dockTool(Tool::Stamp,L"K");
    signButton_=&DockBtn(annotationDock,ui::Sign,L"填写与签名：签名库、日期、✓ / ✗",[this]{SetHand(false);SignatureMenu();});
    signButton_->AccessibleName(L"签名");signButton_->SelectTint(ui::ModeRgb[1]);
    // 颜色快捷点：显示当前工具 / 选中批注的颜色，点击在坞旁展开色板，选色立即生效（精细调整仍在属性卡）。
    dockSeparators_.push_back(&annotationDock.Add<ui::DockSeparator>());
    colorDot_=&annotationDock.Add<ui::ColorDot>();
    colorDot_->ToolTip(L"颜色：点击展开色板，立即应用到当前工具或选中的批注").AccessibleName(L"批注颜色");
    colorDot_->OnClick([this]{ShowColorPalette(!colorOpen_);});
    // 点色板以外的地方（焦点离开颜色点与色块）收起色板；Esc 也收起（见 Escape 快捷键）。
    paletteFocus_.push_back(colorDot_->BindFocused([this](bool on){if(!on)window_.SetTimeout(.01f,[this]{CheckPaletteFocus();});}));
    // 顶部居中：页面模式的页面操作卡；页内编辑文字时的“完成 / 取消”卡。
    auto& pageCard=ui::Floating(topLayer.Add<ui::GlassRow>());pageCard.Padding(8,5);pageCard.Spacing(4);pageCard.AlignCross(CrossAlign::Center);pageTools_=&pageCard;
    Btn(*pageTools_,L"更多页面工具",[this]{PageToolsMenu();}).Glyph(glyph::kMore);
    Btn(*pageTools_,L"旋转 90°",[this]{auto pages=SelectedPages();Task(L"旋转页面",[pages](Engine&e,const Cancel&){e.document.RotatePages(pages,90);});});
    Btn(*pageTools_,L"插入空白页",[this]{int p=page_;Task(L"插入页面",[p](Engine&e,const Cancel&){e.document.InsertBlank(p);});});
    Btn(*pageTools_,L"插入 PDF",[this]{auto files=Pick(false,PdfFilter);if(files.empty())return;int p=page_;auto file=files[0];
        Confirm(L"插入 PDF 页面",L"将插入到当前页之后；来源批注和表单的可见外观会固化。",[this,p,file](bool yes){if(yes)Task(L"插入 PDF",[p,file](Engine&e,const Cancel&){e.document.InsertPdf(p,file);});},L"插入",L"取消");
    });
    Btn(*pageTools_,L"提取选中页",[this]{auto pages=SelectedPages();auto path=Destination(L"提取页面.pdf");if(!path.empty())Task(L"提取页面",[pages,path](Engine&e,const Cancel&){e.document.Extract(pages,path);});});
    Btn(*pageTools_,L"删除选中页",[this]{DeleteSelectedPages();}).ToolTip(L"删除选中页  ·  Delete（可撤销）");
    pageHint_=&pageTools_->Add<ui::TextLabel>(L"",TextRole::Caption);pageHint_->Secondary(true).Margin(12,0);PageSelectionHint(1);
    textBar_=&ui::Floating(topLayer.Add<ui::GlassRow>());textBar_->Padding(10,5);textBar_->Spacing(6);textBar_->AlignCross(CrossAlign::Center);textBar_->Visible(false);
    textBar_->Add<ui::TextLabel>(L"正在页内编辑文字",TextRole::Caption).Secondary(true).Margin(4,0);
    finishText_=&Btn(*textBar_,L"完成",[this]{FinishText(true);},ButtonKind::Primary);
    cancelText_=&Btn(*textBar_,L"取消",[this]{FinishText(false);});
    finishText_->Visible(false);cancelText_->Visible(false);
    // 右上：阅读模式的搜索卡；批注模式的属性卡（在下方 BuildAnnotationProperties 之前创建）。右侧留出画布滚动条的位置。
    auto& searchCard=ui::Floating(rightLayer.Add<ui::GlassRow>());searchCard.Padding(8,5);searchCard.Spacing(2);searchCard.AlignCross(CrossAlign::Center);readerTools_=&searchCard;
    search_=&readerTools_->Add<lg::Input>(L"搜索文档  ·  Ctrl+F",lg::InputSize::Small).StartIcon(lg::Icon::Search01).Width(220).OnSubmit([this]{Search();});Width(*search_,220);
    search_->ToolTip(L"回车搜索；再按回车跳到下一处，Shift+回车上一处");
    search_->OnTextChanged([this](std::wstring_view text){
        if(searchCancel_)searchCancel_->store(true);
        if(searchResults_)searchResults_->ItemCount(0,false);
        // 改了关键字：旧结果不再对应，清掉高亮与计数，提示重新回车。
        if(!hits_.empty()&&text!=lastQuery_){hits_.clear();hit_=-1;canvas_->SearchResults({},-1);SyncSearchButtons();}
        hitLabel_->Text(text.empty()||text==lastQuery_?hitLabel_->Text():L"回车搜索");if(text.empty())hitLabel_->Text(L"");
    });
    Btn(*readerTools_,L"搜索选项",[this]{SearchSettings();}).Text(L"").Glyph(glyph::kSettings);
    Btn(*readerTools_,L"查找",[this]{Search();}).ToolTip(L"查找  ·  Enter");
    prevHit_=&Btn(*readerTools_,L"上一处",[this]{Hit(-1);});prevHit_->ToolTip(L"上一处  ·  Shift+F3");
    nextHit_=&Btn(*readerTools_,L"下一处",[this]{Hit(1);});nextHit_->ToolTip(L"下一处  ·  F3");
    hitLabel_=&readerTools_->Add<ui::TextLabel>(L"",TextRole::Caption);hitLabel_->Secondary(true).AccessibleName(L"搜索结果位置");hitLabel_->MinSize({0,34});
    // 底部居中视图条：布局切换、适合页面 / 宽度、缩放、页码、页面配色。沉浸阅读时保留，演示时隐藏（不在 tools_ 悬浮层内）。
    // 闲置约 1.8 秒后淡到 35%（效果稿“闲置淡出”）；滚动、翻页、缩放或指针靠近底部时恢复。
    auto& viewLayer=stage.Add<ui::FadeColumn>();viewLayer_=&viewLayer;viewLayer.Grow();viewLayer.AlignMain(MainAlign::End);viewLayer.AlignCross(CrossAlign::Center);viewLayer.Padding(12,14);
    auto& viewGroup=ui::Floating(viewLayer.Add<ui::GlassRow>());viewGroup.Padding(6,4);viewGroup.Spacing(2);viewGroup.AlignCross(CrossAlign::Center);viewGroup_=&viewGroup;
    ViewSwitch(viewGroup,0);
    viewGroup.Add<ui::DockSeparator>(true);
    Btn(viewGroup,L"适合页面",[this]{canvas_->FitPage();}).Text(L"").ToolTip(L"适合页面  ·  Ctrl+0");
    Btn(viewGroup,L"适合宽度",[this]{canvas_->FitWidth();}).Text(L"").ToolTip(L"适合宽度  ·  Ctrl+2");
    viewGroup.Add<ui::DockSeparator>(true);
    Btn(viewGroup,L"−",[this]{canvas_->Zoom(1/1.2f);}).AccessibleName(L"缩小页面").ToolTip(L"缩小  ·  Ctrl+-");
    // 中间的百分比本身就是按钮：显示当前缩放，点击弹出适合页面 / 适合宽度 / 常用比例。
    zoomButton_=&Btn(viewGroup,L"适合页面",[this]{ShowZoomMenu();});zoomButton_->AccessibleName(L"页面缩放比例").ToolTip(L"缩放比例 · 点击选择适合页面、适合宽度或常用比例  ·  Ctrl+滚轮缩放");
    Btn(viewGroup,L"＋",[this]{canvas_->Zoom(1.2f);}).AccessibleName(L"放大页面");
    WireZoomTools();
    canvas_->rotated_edit_blocked=[this]{status_->Text(L"视图已旋转 "+std::to_wstring(canvas_->ViewRotation())+L"°：旋转状态下不能输入或编辑文字批注。右键 → 恢复视图方向 后再编辑。");};
    canvas_->zoom_changed=[this](float value){WakeViewBar();auto text=std::to_wstring(static_cast<int>(std::lround(value*100)))+L"%";
        if(const int r=canvas_->ViewRotation())text+=L" · ↻"+std::to_wstring(r)+L"°";if(zoomButton_->Text()!=text){zoomButton_->Text(text);zoomButton_->AccessibleName(L"页面缩放 "+text);}};
    pageBox_=&viewGroup.Add<lg::Input>(L"",lg::InputSize::Small).Width(60).Clearable(false).Width(56).MaxLength(6).AccessibleName(L"当前页码，输入后回车跳转");Width(*pageBox_,56);
    pageBox_->ToolTip(L"输入页码后回车跳转  ·  Ctrl+Shift+N");pageBox_->OnSubmit([this]{GoToPageText();});pageBox_->Visible(false);
    pageLabel_=&viewGroup.Add<ui::TextLabel>(L"",TextRole::Caption);pageLabel_->MinSize({0,34});
    pageSize_=&viewGroup.Add<ui::TextLabel>(L"",TextRole::Caption);pageSize_->Secondary(true).MinSize({0,34});pageSize_->Margin(4,0);
    viewGroup.Add<ui::DockSeparator>(true);
    toneButton_=&Btn(viewGroup,L"页面配色",[this]{ShowToneMenu();});toneButton_->Text(L"");
    toneButton_->ToolTip(L"页面配色：普通 / 护眼 / 夜间  ·  Ctrl+Alt+N 切换夜间");
    // 状态 toast（替代常驻底部状态栏）：切换工具、完成操作时在视图条上方弹出约 2.4 秒；任务进行中保持显示并带“取消任务”。
    auto makeToast=[this](Panel& host,float bottom)->StatusToast{
        StatusToast t;
        auto& layer=host.Add<ui::FadeColumn>();layer.Grow();layer.AlignMain(MainAlign::End);layer.AlignCross(CrossAlign::Center);layer.Padding(12,bottom);
        auto& card=ui::Floating(layer.Add<ui::GlassRow>(),20);card.Padding(14,4);card.Spacing(8);card.AlignCross(CrossAlign::Center);card.Visible(false);
        t.text=&card.Add<ui::TextLabel>(L"",TextRole::Caption);t.text->MinSize({0,28});
        t.cancel=&Btn(card,L"取消任务",[this]{RequestCancel();});t.cancel->Height(28);t.cancel->Visible(false);
        layer.Snap(0);
        t.layer=&layer;t.card=&card;
        layer.settled=[layer=&layer,card=&card]{if(layer->Target()<=0)card->Visible(false);};
        return t;
    };
    toasts_[0]=makeToast(stage,72);
    referencePane_=&splitBody_->Add<Column>();referencePane_->Visible(false);
    BuildReference(reference_,*referencePane_);
    textEditor_.Attach(*canvas_);textEditor_.changed=[this]{TextChanged();};
    // v3：批注属性改为右上悬浮卡片（内容少时贴合高度，多时卡片内滚动），不再占用画布右侧整列。
    auto& propCard=ui::Floating(rightLayer.Add<ui::Glass<ui::ClampColumn>>(),20);propViewport_=&propCard;Width(propCard,264);
    auto& propScroll=propCard.Add<lg::Scroll>();propScroll.Grow();
    properties_=&propScroll.Add<Column>();Width(*properties_,264);properties_->Padding(16,14);properties_->Spacing(12);
    BuildAnnotationProperties();
    auto& drop=workArea.Add<DropColumn>();drop.dropped=[this](std::vector<fs::path> files){Queue(std::move(files));};mergePane_=&drop;mergePane_->Grow();mergePane_->Spacing(16);mergePane_->Padding(4,8);
    auto& mergeHeader=mergePane_->Add<Row>();mergeHeader.Spacing(8);
    mergeHeader.Add<ui::TextLabel>(L"合并文件",TextRole::Title).Grow();
    addFiles_=&Btn(mergeHeader,L"添加文件",[this]{Queue(Pick(true));},ButtonKind::Primary);
    mergeProgressPanel_=&mergePane_->Add<ui::GlassColumn>();static_cast<ui::GlassColumn*>(mergeProgressPanel_)->Radius(20).Coverage(.6f);mergeProgressPanel_->Padding(14,12);mergeProgressPanel_->Spacing(6);
    mergeProgressPanel_->Visible(false);
    auto& progressHeader=mergeProgressPanel_->Add<Row>();progressHeader.Spacing(10);progressHeader.AlignCross(CrossAlign::Center);
    mergeTitle_=&progressHeader.Add<ui::TextLabel>(L"准备与转换文件",TextRole::BodyStrong);mergeTitle_->Grow();
    mergeElapsedLabel_=&progressHeader.Add<ui::TextLabel>(L"已用时 00:00",TextRole::Caption).Secondary(true);
    mergeCancel_=&Btn(progressHeader,L"取消任务",[this]{RequestCancel();},ButtonKind::Standard);
    mergeCancel_->AccessibleName(L"取消转换与合并");
    mergeFileLabel_=&mergeProgressPanel_->Add<ui::TextLabel>(L"",TextRole::Caption).MinSize({0,20});
    mergeProgressBar_=&mergeProgressPanel_->Add<ui::Bar>();mergeProgressBar_->AccessibleName(L"当前阶段进度");
    mergeDetailLabel_=&mergeProgressPanel_->Add<ui::TextLabel>(L"",TextRole::Caption).Secondary(true).Wrap(true).MinSize({0,20});
    auto& mergeBody=mergePane_->Add<Row>();mergeBody_=&mergeBody;mergeBody.Grow();mergeBody.Spacing(20);
    auto& left=mergeBody.Add<Column>();left.Grow();left.Spacing(8);
    left.Add<ui::TextLabel>(L"拖动调整顺序，选择文件设置页码范围",TextRole::Caption).Secondary(true).MinSize({0,24});
    queueList_=&left.Add<ui::VList>();queueList_->Grow();queueList_->EmptyTitle(L"将文件拖到这里").EmptyHint(L"支持 PDF、Word、Excel、PPT、TXT 和图片").EmptyGlyph(ui::Merge);
    queueList_->AccessibleName(L"合并文件队列");
    queueList_->ItemIconOf([this](size_t n){return n<queueRows_.size()?(queueRows_[n].failed?lg::Icon::Alert02:ui::LgIcon(ui::FileGlyph(queueRows_[n].kind))):lg::Icon::None;});
    queueList_->ItemImageOf([this](size_t n){return n<queueRows_.size()&&!queueRows_[n].failed&&queueRows_[n].kind==InputFileKind::Pdf?ui::PdfIconImage():lg::IconImage{};});
    queueList_->ItemText([this](size_t n,std::wstring& s){s=n<queueRows_.size()?queueRows_[n].title:L"";});
    queueList_->ItemSecondaryText([this](size_t n,std::wstring& s){s=n<queueRows_.size()?queueRows_[n].secondary:L"";});
    queueList_->CanReorder(true).OnReordered([this](size_t from,size_t to){if(busy_||from>=queue_.size()||to>=queue_.size())return;SyncQueueFields();auto item=queue_[from];queue_.erase(queue_.begin()+from);queue_.insert(queue_.begin()+to,std::move(item));QueueChanged();queueList_->SelectedIndex(static_cast<ptrdiff_t>(to));});
    queueList_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t now){
        if(queueUpdating_)return;SyncQueueFields();queueSelection_=now;QueueSelection();range_->Text(now>=0&&now<static_cast<ptrdiff_t>(queue_.size())?queue_[now].range:L"");
        password_->Text(now>=0&&now<static_cast<ptrdiff_t>(queue_.size())?queue_[now].password:L"");
    });
    auto& order=left.Add<Row>();order.Spacing(6);
    queueUp_=&Btn(order,L"上移",[this]{MoveQueue(-1);});queueDown_=&Btn(order,L"下移",[this]{MoveQueue(1);});
    queueUp_->ToolTip(L"上移选中文件（也可直接拖动）");queueDown_->ToolTip(L"下移选中文件（也可直接拖动）");
    queueRemove_=&Btn(order,L"移除",[this]{RemoveQueueItem();});queueRemove_->ToolTip(L"从列表移除，不删除文件  ·  Delete");
    mergeStatus_=&left.Add<ui::TextLabel>(L"添加文件后，预览转换结果再导出。");mergeStatus_->Role(TextRole::Caption).Wrap(true).MinSize({0,24}).Secondary(true);
    auto& optionsPane=mergeBody.Add<ui::GlassColumn>();optionsPane.Radius(22).Coverage(.55f);Width(optionsPane,280);
    auto& optionsScroll=optionsPane.Add<lg::Scroll>();optionsScroll.Grow();auto& options=optionsScroll.Add<Column>();Width(options,280);options.Padding(16,16);options.Spacing(12);
    options.Add<ui::TextLabel>(L"选中文件",TextRole::BodyStrong);
    range_=&options.Add<lg::Input>(L"",lg::InputSize::Small).Width(60).Placeholder(L"页码：全部或 1-3,5").AccessibleName(L"合并文件页码范围");
    range_->OnTextChanged([this](std::wstring_view value){auto n=queueSelection_;if(!busy_&&n>=0&&n<static_cast<ptrdiff_t>(queue_.size())){queue_[n].range=value;ResetMergeStatus();RefreshQueueRows();}});
    password_=&options.Add<lg::Input>(L"",lg::InputSize::Small).Width(60).Placeholder(L"加密 PDF 密码（如需要）").Password(true).AccessibleName(L"合并文件打开密码");
    password_->OnTextChanged([this](std::wstring_view value){auto n=queueSelection_;if(!busy_&&n>=0&&n<static_cast<ptrdiff_t>(queue_.size())){queue_[n].password=value;ResetMergeStatus();RefreshQueueRows();}});
    options.Add<ui::TextLabel>(L"TXT 编码",TextRole::Caption);
    encoding_=&options.Add<ui::Choice>().AddItems({L"自动（UTF-8 / BOM）",L"UTF-8",L"UTF-16 LE",L"UTF-16 BE",L"GB18030 / GBK"}).SelectedIndex(0);
    options.Add<ui::TextLabel>(L"Office 转换（Word / Excel / PPT）",TextRole::Caption);
    office_=&options.Add<ui::Choice>().AddItems({L"自动：Office 优先",L"Microsoft Office",L"LibreOffice"}).SelectedIndex(0);
    a4_=&options.Add<ui::Check>(L"图片适配 A4",true);
    bookmarks_=&options.Add<ui::Check>(L"按文件名生成目录",true);
    encoding_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t){if(!busy_){ResetMergeStatus();RefreshQueueRows();}});
    office_->OnSelectionChanged([this](ptrdiff_t,ptrdiff_t){if(!busy_){ResetMergeStatus();RefreshQueueRows();}});
    a4_->OnToggled([this](bool){if(!busy_){ResetMergeStatus();RefreshQueueRows();}});
    bookmarks_->OnToggled([this](bool){if(!busy_){ResetMergeStatus();RefreshQueueRows();}});
    options.Add<ui::TextLabel>(L"导出为阅读文件：来源批注和表单外观会固化；正文保留文字与矢量。原文件不变。",TextRole::Caption).Wrap(true).MinSize({0,52}).Secondary(true);
    auto& exportActions=optionsPane.Add<Column>();exportActions.Padding(16,12);exportActions.Spacing(10);
    previewButton_=&Btn(exportActions,L"生成预览",[this]{Merge(false);},ButtonKind::Standard);
    exportButton_=&Btn(exportActions,L"合并并导出",[this]{Merge(true);},ButtonKind::Primary);
    // v3：底部状态栏不再常驻（阅读区更高）。status_ 仍保存当前状态文字（测试与各功能沿用），显示改由 toast 负责。
    auto& footer=root.Add<Row>();footer.Spacing(8);footer_=&footer;footer.Visible(false);
    status_=&footer.Add<ui::StatusText>(L"文件仅在本机处理",TextRole::Caption);status_->Grow();status_->Secondary(true);
    toasts_[1]=makeToast(workShell,24);
    cancelButton_=toasts_[0].cancel;
    status_->changed=[this]{ShowStatusToast();};
    Wire(canvas_);Wire(thumbs_);
    canvas_->exit_presentation=[this]{Present(false);};
    thumbs_->page_changed=[this](int p){Page(p,true);};
    QueueSelection();Mode(0);SetBusy(false);
    SetDockSide(0,false);WakeViewBar();
    window_.SetInterval(.25f,[this]{PollViewBar();});
    sheet_=&layers.Add<ui::Sheet>();
    sheet_->post=[this,post=window_.Dispatcher(),alive=alive_](std::function<void()> fn){post.Post([alive,fn=std::move(fn)]{if(alive->load())fn();});};
    sheet_->open_changed=[this](bool open){
        // 对话框开着时底下的界面不接收焦点与点击（Tab 只在卡片里循环）；关上后焦点回到页面。
        body_->Enabled(!open);frame_->Content().Enabled(!open);
        if(open)window_.Dispatcher().Post([this,alive=alive_]{if(alive->load()&&sheet_)sheet_->FocusFirst();});
        else if(canvas_&&canvas_->Visible())canvas_->Focus();
    };
}
void Application::ChooseTool(Tool tool){
    if(tool!=Tool::Select){canvas_->HideAnnotations(false);thumbs_->HideAnnotations(false);}
    if(textEditor_.Active()){FinishText(true,[this,tool]{ChooseTool(tool);});return;}
    placement_={};   // 任何工具切换（含 Esc、点击工具按钮）都结束签名 / 标记放置
    // 选择其它批注工具时暂停涂黑模式（标记保留显示，“更多 → 涂黑”继续）。
    if(tool!=Tool::Select&&redacting_){redacting_=false;canvas_->RedactMode(false);status_->Text(L"已暂停涂黑模式，标记保留；“更多 → 继续涂黑”可继续");}
    currentTool_=tool;
    if(tool!=Tool::Select&&canvas_->HandTool())SetHand(false);
    if(IsMarkupTool(tool))lastMarkup_=tool;
    if(IsBoxShape(tool)||IsLineTool(tool)||tool==Tool::Ink)lastDrawing_=tool;
    if(IsShapeTool(tool))lastShape_=tool;
    if(tool!=Tool::Select){annotation_=-1;canvas_->Selection(page_,annotations_,-1);}
    canvas_->EditingTool(tool);canvas_->DrawingStyle(toolStyles_[static_cast<size_t>(tool)],toolOpacities_[static_cast<size_t>(tool)]);
    Select(page_,annotation_);
    const wchar_t* hints[]={L"选择 · 沿轮廓拖动批注，Delete 删除，Esc 取消操作",L"文字 · 单击选中，双击编辑；点击空白处新建，拖动确定换行宽度",L"便签 · 点击页面添加评论，双击图标编辑",L"高亮 · 沿文字拖动；Ctrl 拖动进行区域高亮",L"矩形 · 拖动绘制；Shift 保持正方形",L"箭头 · 拖动指向目标；Shift 约束 45°",L"手绘 · 连续绘制，圆润笔触；Esc 返回选择",L"图片 · 点击或拖框选择图片，角点等比缩放",
        L"下划线 · 沿文字拖动，逐行贴合",L"删除线 · 沿文字拖动，逐行贴合",L"椭圆 · 拖动绘制；Shift 保持正圆",L"直线 · 拖动绘制；Shift 约束 45°",
        L"印章 · 点击放置（或拖框定大小），选择“已批准”“机密”等或输入文字"};
    static_assert(std::size(hints)==ToolCount);
    status_->Text(mode_==1?std::wstring(hints[static_cast<size_t>(tool)]):ContextHint());
    SyncDock();
}
void Application::SetHand(bool on){
    if(!canvas_||canvas_->HandTool()==on)return;
    if(on&&textEditor_.Active()){FinishText(true,[this]{SetHand(true);});return;}
    if(on&&mode_==1&&currentTool_!=Tool::Select)ChooseTool(Tool::Select);
    canvas_->HandTool(on);
    SyncDock();
    if(loaded_&&!home_)status_->Text(on?std::wstring(L"手型工具 · 拖动平移页面，单击链接可跳转  ·  V 返回选择"):ContextHint());
}
void Application::SyncDock(){
    if(!selectButton_||!canvas_)return;
    // 选中态用白色实心（Primary），与工具坞深色底对比明显；其余为透明按钮。
    auto kind=[](bool on){return on?ButtonKind::Primary:ButtonKind::Subtle;};
    const bool hand=canvas_->HandTool(),box=canvas_->ZoomBoxActive(),annotating=mode_==1&&!hand&&!box;
    selectButton_->Kind(kind(!hand&&!box&&(mode_!=1||currentTool_==Tool::Select)));
    handButton_->Kind(kind(hand));
    zoomBoxButton_->Kind(kind(box&&!hand));
    for(auto [button,value]:toolButtons_)button->Kind(kind(annotating&&value==currentTool_));
    if(markupButton_->Glyph()!=ui::ToolGlyph(lastMarkup_))markupButton_->Glyph(ui::ToolGlyph(lastMarkup_));
    if(shapeButton_->Glyph()!=ui::ToolGlyph(lastShape_))shapeButton_->Glyph(ui::ToolGlyph(lastShape_));
    markupButton_->Kind(kind(annotating&&IsMarkupTool(currentTool_)));
    shapeButton_->Kind(kind(annotating&&IsShapeTool(currentTool_)));
    SyncColorDot();
}
void Application::SetDockSide(int side,bool save){
    if(!dockLayer_)return;
    side=std::clamp(side,0,3);dockSide_=side;
    using Orient=lg::StackPanel::Orient;
    const bool vertical=side==ui::DockLayer::Left||side==ui::DockLayer::Right;
    dockLayer_->Orientation(vertical?Orient::Horizontal:Orient::Vertical);
    dockLayer_->AlignMain(side==ui::DockLayer::Right||side==ui::DockLayer::Bottom?MainAlign::End:MainAlign::Start);
    dockLayer_->AlignCross(CrossAlign::Center);
    // 右侧让出画布滚动条；底部停在视图条上方。
    dock_->Margin(Thickness{0,0,side==ui::DockLayer::Right?10.0f:0.0f,side==ui::DockLayer::Bottom?60.0f:0.0f});
    const Orient inner=vertical?Orient::Vertical:Orient::Horizontal;
    dockGroup_->Orientation(vertical?Orient::Horizontal:Orient::Vertical);
    for(auto* card:colorPalettes_){card->Orientation(inner);card->Padding(vertical?5.0f:6.0f,vertical?6.0f:5.0f);}
    if(colorOpen_){colorOpen_=false;ShowColorPalette(true);}
    dock_->Orientation(inner);dock_->Padding(vertical?5.0f:6.0f,vertical?6.0f:5.0f);
    static_cast<lg::StackPanel*>(annotationTools_)->Orientation(inner);
    for(auto* separator:dockSeparators_)separator->Vertical(!vertical);
    dockGrip_->Vertical(vertical);
    // 停在右侧时搜索卡 / 属性卡左移让位；停在顶部时顶部居中卡片和右侧卡片下移让位；停在底部时 toast 上移。
    constexpr float dockExtent=56;
    rightLayer_->Padding(side==ui::DockLayer::Right?22.0f+dockExtent+8:22.0f,side==ui::DockLayer::Top?12.0f+dockExtent:12.0f);
    topLayer_->Padding(12,side==ui::DockLayer::Top?12.0f+dockExtent:12.0f);
    if(toasts_[0].layer)toasts_[0].layer->Padding(12,side==ui::DockLayer::Bottom?72.0f+dockExtent:72.0f);
    if(save&&settings_.dockSide!=side){settings_.dockSide=side;SaveSettings();}
}
void Application::WakeViewBar(){
    if(!viewLayer_)return;
    viewWoken_=std::chrono::steady_clock::now();
    viewLayer_->FadeTo(1,14);
}
void Application::PollViewBar(){
    if(!quietTips_.empty()){
        POINT pt{};
        if(!GetCursorPos(&pt)||std::abs(pt.x-quietTipsAt_[0])+std::abs(pt.y-quietTipsAt_[1])>6)RestoreTips();
    }
    // 闲置淡出：指针在视图条附近、页码框有焦点时保持完全不透明；否则距上次活动约 1.8 秒后淡到 35%（仍可点击）。
    if(!viewLayer_||!viewGroup_||!viewGroup_->Visible())return;
    bool keep=pageBox_&&pageBox_->HasFocus();
    HWND hwnd=static_cast<HWND>(window_.NativeHandle());POINT pt{};
    if(!keep&&hwnd&&GetForegroundWindow()==hwnd&&GetCursorPos(&pt)&&GetAncestor(WindowFromPoint(pt),GA_ROOT)==hwnd&&ScreenToClient(hwnd,&pt)){
        const UINT dpi=GetDpiForWindow(hwnd);const float scale=dpi?dpi/96.0f:1.0f;
        keep=viewGroup_->AbsoluteBounds().Inset(-24,-24).Contains(lg::Point{pt.x/scale,pt.y/scale});
    }
    if(keep){WakeViewBar();return;}
    if(viewLayer_->Target()>.5f&&std::chrono::steady_clock::now()-viewWoken_>std::chrono::milliseconds(1800))viewLayer_->FadeTo(.35f,6);
}
// 色板显示在坞的内侧：停左 / 顶时用坞后面那张，停右 / 底时用前面那张。
void Application::ShowColorPalette(bool open){
    if(!colorDot_||!colorPalettes_[0])return;
    colorOpen_=open;
    const bool before=dockSide_==ui::DockLayer::Right||dockSide_==ui::DockLayer::Bottom;
    colorPalettes_[0]->Visible(open&&before);colorPalettes_[1]->Visible(open&&!before);
    colorDot_->Open(open);
    if(open)QuietTips(*colorDot_);   // 展开时颜色点的提示不再盖住色板
}
void Application::CheckPaletteFocus(){
    if(!colorOpen_)return;
    const lg::Control* focused=window_.Focused();
    if(focused&&focused==colorDot_)return;
    for(auto* card:colorPalettes_)for(size_t i=0;i<card->ChildCount();++i)if(focused&&card->ChildAt(i)==focused)return;
    ShowColorPalette(false);
}
// 暂时清掉 root 子树里的文字提示，指针移动超过几像素后恢复：拖放工具坞后指针正好停在某个按钮上、
// 展开色板时指针停在颜色点上，此时弹出的提示属于“残留”，会盖住刚出现的内容。
void Application::QuietTips(lg::Control& root){
    std::function<void(lg::Control&)> walk=[&](lg::Control& c){
        if(!c.ToolTip().empty()&&std::none_of(quietTips_.begin(),quietTips_.end(),[&](const auto& q){return q.first==&c;})){
            quietTips_.push_back({&c,c.ToolTip()});c.ToolTip(L"");
        }
        if(auto* panel=c.AsPanel())for(size_t i=0;i<panel->ChildCount();++i)if(auto* child=panel->ChildAt(i))walk(*child);
    };
    walk(root);
    POINT pt{};if(GetCursorPos(&pt)){quietTipsAt_[0]=pt.x;quietTipsAt_[1]=pt.y;}
}
void Application::RestoreTips(){
    for(auto& [control,text]:quietTips_)control->ToolTip(text);
    quietTips_.clear();
}
void Application::SyncColorDot(){
    if(!colorDot_||!colorPalettes_[0])return;
    auto it=std::find_if(annotations_.begin(),annotations_.end(),[this](const auto& a){return a.id==annotation_;});
    const bool selected=annotation_>=0&&it!=annotations_.end();
    const Tool type=selected?it->type:currentTool_;
    const bool colorable=type!=Tool::Select&&type!=Tool::Text&&type!=Tool::Image&&!(selected&&it->readOnly);
    colorDot_->Rgb(selected?it->style.color:toolStyles_[static_cast<size_t>(type)].color);
    colorDot_->Enabled(colorable&&!busy_);
    const wchar_t* tip=colorable?L"颜色：点击展开色板，立即应用到当前工具或选中的批注":L"颜色：先选择高亮、形状、手绘等工具，或选中一个批注";
    auto quiet=std::find_if(quietTips_.begin(),quietTips_.end(),[this](const auto& q){return q.first==colorDot_;});
    if(quiet!=quietTips_.end())quiet->second=tip;else colorDot_->ToolTip(tip);
    if(!colorable)ShowColorPalette(false);
}
void Application::ShowStatusToast(){
    if(!status_||!toasts_[0].layer||!toasts_[1].layer)return;
    if(presenting_){HideStatusToast(true);return;}
    const auto& text=status_->Text();
    if(text.empty()){HideStatusToast(false);return;}
    const bool stage=readPane_&&readPane_->Visible();
    auto& shown=toasts_[stage?0:1];auto& other=toasts_[stage?1:0];
    other.layer->Snap(0);other.card->Visible(false);
    if(shown.text->Text()!=text)shown.text->Text(text);
    shown.card->Visible(true);shown.layer->FadeTo(1,16);
    if(toastTimer_)window_.ClearTimer(toastTimer_);
    toastTimer_=window_.SetTimeout(2.4f,[this]{toastTimer_={};HideStatusToast(false);});
}
void Application::HideStatusToast(bool immediate){
    if(toastTimer_){window_.ClearTimer(toastTimer_);toastTimer_={};}
    // 任务进行中（合并有自己的进度卡，除外）保持显示，结束后再淡出。
    if(!immediate&&busy_&&!mergeRunning_){toastTimer_=window_.SetTimeout(.6f,[this]{toastTimer_={};HideStatusToast(false);});return;}
    for(auto& t:toasts_){
        if(!t.layer)continue;
        if(immediate){t.layer->Snap(0);t.card->Visible(false);}
        else t.layer->FadeTo(0,8);
    }
}
void Application::ToolGroupMenu(ui::PdfButton& anchor,std::initializer_list<Tool> tools){
    Menu menu;
    for(Tool tool:tools)menu.AddItem(ui::ToolName(tool),[this,tool]{SetHand(false);ChooseTool(tool);}).Glyph(ui::ToolGlyph(tool)).Checked(tool==currentTool_);
    menus_.Open(menu,anchor);
}
void Application::ToolKey(Tool tool){
    if(mode_!=1)Mode(1);
    SetHand(false);ChooseTool(tool);
}
void Application::CycleTool(std::initializer_list<Tool> order,Tool fallback){
    // 已在该组内：切到下一个；否则先回到该组上次使用的工具（与 Acrobat 的 Shift+U / Shift+D 一致）。
    Tool next=fallback;
    if(mode_==1&&!canvas_->HandTool()){
        auto it=std::find(order.begin(),order.end(),currentTool_);
        if(it!=order.end())next=++it==order.end()?*order.begin():*it;
    }
    ToolKey(next);
}
void Application::SpaceKey(bool down,bool repeat){
    HWND hwnd=static_cast<HWND>(window_.NativeHandle());
    auto refreshCursor=[hwnd]{POINT pt{};if(GetCursorPos(&pt)&&WindowFromPoint(pt)==hwnd)PostMessageW(hwnd,WM_SETCURSOR,reinterpret_cast<WPARAM>(hwnd),MAKELPARAM(HTCLIENT,WM_MOUSEMOVE));};
    if(!down){canvas_->SpaceHeld(false);refreshCursor();return;}
    if(repeat||!loaded_||home_||(mode_!=0&&mode_!=1)||busy_||textEditor_.Active()||DialogActive()||window_.PopupActive())return;
    // 输入框、复选框、分段按钮等保留空格原义；普通按钮刚被点过时焦点在它身上，空格改为给页面。
    Control* focused=window_.Focused();
    if(focused&&focused!=canvas_&&!dynamic_cast<Button*>(focused)&&!dynamic_cast<lg::Button*>(focused))return;
    if(focused!=canvas_)canvas_->Focus();
    canvas_->SpaceHeld(true);refreshCursor();
}
void Application::Mode(int mode){
    if(textEditor_.Active()){FinishText(true,[this,mode]{Mode(mode);});return;}
    const int previous=mode_;mode_=mode;
    if((mode==2||mode==3)&&canvas_&&canvas_->HandTool())SetHand(false);
    for(int i=0;i<4;++i)static_cast<ui::RailButton*>(modes_[i])->Active(i==mode);
    const bool reading=mode!=3&&loaded_&&!home_;
    readPane_->Visible(reading);welcomePane_->Visible(mode!=3&&!reading&&!opening_);openingPane_->Visible(mode!=3&&!reading&&opening_);mergePane_->Visible(mode==3);tools_->Visible(reading);
    readerTools_->Visible(mode==0);annotationTools_->Visible(mode==1);pageTools_->Visible(mode==2);dock_->Visible(mode!=2);viewGroup_->Visible(reading);homeButton_->Kind(home_&&mode!=3?ButtonKind::Standard:ButtonKind::Subtle);
    propViewport_->Visible(mode==1&&!settings_.propsHidden);if(previous!=mode){canvas_->Display(mode==2?PdfCanvas::View::Pages:PdfCanvas::View::Reading);if(loaded_)canvas_->GoTo(page_);}
    // 页面工具卡刚显示时尚未排版，下一帧按其实际高度重排网格首行。
    if(mode==2&&previous!=mode)window_.SetTimeout(.05f,[this]{if(mode_==2&&canvas_)canvas_->RefreshLayout();});
    if(mode!=1)ChooseTool(Tool::Select);else if(previous!=mode)ChooseTool(currentTool_);
    // 回到阅读（从批注 / 页面 / 合并）时恢复默认抓手；在阅读里按 V 选过的保持到下次切换。
    if(mode==0&&previous!=0&&canvas_&&!canvas_->HandTool()&&!textEditor_.Active()&&!redacting_){canvas_->HandTool(true);SyncDock();}
    if(mode==2)PageSelectionHint(canvas_->SelectedPages().size());
    SyncViewSwitch();SyncDock();
    UpdateTitle();
}
void Application::SetBusy(bool value,std::wstring caption){
    busy_=value;header_->Enabled(!value);tools_->Enabled(!value&&loaded_);
    mergePane_->Enabled(true);mergeBody_->Enabled(!value);addFiles_->Enabled(!value);QueueSelection();
    for(int i=0;i<4;++i)modes_[i]->Enabled(!value&&(loaded_||i==0||i==3));
    undo_->Enabled(!value&&loaded_&&info_.canUndo);redo_->Enabled(!value&&loaded_&&info_.canRedo);
    save_->Enabled(!value&&loaded_);properties_->Enabled(!value&&loaded_);
    canvas_->Editable(!value);thumbs_->Editable(!value);for(auto& t:toasts_)if(t.cancel)t.cancel->Visible(value&&!mergeRunning_);SyncColorDot();
    const bool reading=mode_!=3&&loaded_&&!home_;
    readPane_->Visible(reading);welcomePane_->Visible(mode_!=3&&!reading&&!opening_);openingPane_->Visible(mode_!=3&&!reading&&opening_);tools_->Visible(reading);undo_->Visible(loaded_);redo_->Visible(loaded_);
    homeButton_->Visible(loaded_);copyPageButton_->Visible(loaded_);printButton_->Visible(loaded_);viewGroup_->Visible(reading);homeButton_->Kind(home_&&mode_!=3?ButtonKind::Standard:ButtonKind::Subtle);
    header_->Visible(!readingMode_&&!presenting_&&!settings_.headerHidden);rail_->Visible(!readingMode_&&!presenting_);if(readingMode_||presenting_){tools_->Visible(false);sidebar_->Visible(false);}
    SyncDocumentTabs();
    if(presenting_){footer_->Visible(false);previewBar_->Visible(false);viewGroup_->Visible(false);HideStatusToast(true);}
    if(!caption.empty())status_->Text(caption);
}
void Application::Fail(std::wstring message){message=FriendlyConversionError(std::move(message));log::Error(message);SetBusy(false,L"操作未完成");Alert(L"无法完成操作",message);}
void Application::Task(std::wstring caption,std::function<void(Engine&,const Cancel&)> work,std::function<void()> done,std::function<void()> password,std::function<void(std::wstring)> failed,std::function<void()> cancelled){
    if(busy_){taskProgress_={};lazyAnnotations_=false;return;}
    const bool lazy=std::exchange(lazyAnnotations_,false);
    cancel_=std::make_shared<std::atomic_bool>(false);auto token=cancel_;auto alive=alive_;auto post=window_.Dispatcher();int requested=page_;
    if(searchCancel_)searchCancel_->store(true);
    ++*generation_;SetBusy(true,caption+L"…");const bool keep=std::exchange(keepSearch_,false);
    worker_->Submit([this,alive,post,token,work=std::move(work),done=std::move(done),password=std::move(password),failed=std::move(failed),cancelled=std::move(cancelled),requested,keep,lazy,progress=std::exchange(taskProgress_,{})](Engine& e){
        try{
            CheckCancel(token);work(e,token);
            DocumentInfo info;std::vector<Annotation> annotations;int p=0;
            if(e.open){info=e.document.Info(progress);p=std::clamp(requested,0,std::max(0,static_cast<int>(info.pages.size())-1));ReportProgress(progress,ProgressStage::Complete);
                // 打开时批注极多的页面不在这里读批注（要完整加载页面，数秒）：Refresh 后 Page() 发现批注为空，会放到 deferred 队列读取。
                if(!(lazy&&e.document.SlowAnnotations(p)))annotations=e.document.Annotations(p);}
            post.Post([this,alive,info=std::move(info),annotations=std::move(annotations),p,done,keep]{if(!alive->load())return;
                // Refresh 与 done（打开时恢复阅读位置 / 适合页面）会先后改动缩放：期间的图块请求先攒着，结束后再提交，
                // 被新缩放取消的请求在任务开头直接返回，不会先按旧缩放画一整页（大图纸上要 1–2 s）。
                HoldTiles hold(*this);
                keepSearch_=keep;Refresh(info,annotations,p);SetBusy(false,L"已完成");if(done)done();UpdateTitle();});
        }catch(const PasswordRequired&){
            post.Post([this,alive,password]{if(!alive->load())return;SetBusy(false);canvas_->DocumentPages(info_.pages,generation_->load());thumbs_->DocumentPages(info_.pages,generation_->load());canvas_->Selection(page_,annotations_,annotation_);if(password)password();else Fail(L"此 PDF 需要密码。请在合并列表中填写密码，或先单独打开。");});
        }catch(const Cancelled&){post.Post([this,alive,failed,cancelled]{if(alive->load()){SetBusy(false,L"任务已取消");canvas_->DocumentPages(info_.pages,generation_->load());thumbs_->DocumentPages(info_.pages,generation_->load());if(cancelled)cancelled();else if(failed)failed(L"任务已取消");}});}
        catch(const std::exception& ex){auto message=ErrorText(ex);post.Post([this,alive,message,failed]{if(alive->load()){canvas_->DocumentPages(info_.pages,generation_->load());thumbs_->DocumentPages(info_.pages,generation_->load());canvas_->Selection(page_,annotations_,annotation_);if(failed){SetBusy(false);failed(message);}else Fail(message);}});}
    });
}
// 拖入文件插入：Word / Excel / PPT / TXT / 图片先在引擎线程转成 PDF（与“插入文件”菜单同一条转换路径），
// 全部转换成功后才改动文档，且多个文件合并为一步撤销；任何一步失败都不改文档，源文件始终不变。
void Application::InsertDroppedFiles(std::vector<fs::path> files,int before){
    if(!loaded_||home_||mode_==3||presenting_||files.empty())return;
    if(textEditor_.Active()){FinishText(true,[this,files=std::move(files),before]()mutable{InsertDroppedFiles(std::move(files),before);});return;}
    if(busy_){status_->Text(L"正在处理上一项操作，请稍后再拖入文件");return;}
    std::vector<fs::path> accepted;std::wstring skipped;int skippedCount=0;
    for(auto& file:files){
        std::error_code ec;
        if(!fs::is_regular_file(file,ec)||FileKind(file)==InputFileKind::Other){if(skippedCount++<3)skipped+=(skipped.empty()?L"":L"、")+file.filename().wstring();continue;}
        accepted.push_back(std::move(file));
    }
    if(accepted.empty()){Alert(L"无法插入",L"不支持的文件："+skipped+L"。\n支持 PDF、Word、Excel、PPT、TXT 和图片。");return;}
    const int pages=static_cast<int>(info_.pages.size());
    before=std::clamp(before,0,pages);
    const std::wstring name=accepted.size()==1?accepted[0].filename().wstring():std::to_wstring(accepted.size())+L" 个文件";
    Task(L"插入 "+name,
        [accepted,after=before-1](Engine& e,const Cancel& c){
            std::vector<fs::path> converted;converted.reserve(accepted.size());
            for(const auto& file:accepted){CheckCancel(c);converted.push_back(e.converter.Convert(file,{},c).pdf);}
            CheckCancel(c);e.document.InsertPdfs(after,converted);
        },
        [this,before,pages,name,skippedCount]{
            const int total=static_cast<int>(info_.pages.size()),inserted=std::max(0,total-pages);
            const int first=std::clamp(before,0,std::max(0,total-1));
            if(mode_==2&&inserted>0){std::vector<int> picked;for(int i=0;i<inserted;++i)picked.push_back(first+i);canvas_->SelectedPages(picked);PageSelectionHint(picked.size());}
            Page(first,true);
            auto message=L"已插入 "+name+L"（"+std::to_wstring(inserted)+L" 页，从第 "+std::to_wstring(first+1)+L" 页起）  ·  Ctrl+Z 撤销";
            if(skippedCount)message+=L"  ·  已跳过 "+std::to_wstring(skippedCount)+L" 个不支持的文件";
            status_->Text(message);
        },
        [this]{SetBusy(false);Alert(L"无法插入",L"拖入的 PDF 设有打开密码。请先单独打开并去除密码，再插入。");});
}
void Application::Refresh(DocumentInfo info,std::vector<Annotation> annotations,int p){
    startup::Mark("refresh");
    info_=std::move(info);annotations_=std::move(annotations);page_=p;loaded_=!info_.pages.empty();
    {const float scale=GetDpiForWindow(static_cast<HWND>(window_.NativeHandle()))/96.0f;canvas_->DisplayScale(scale);thumbs_->DisplayScale(scale);}
    canvas_->DocumentPages(info_.pages,generation_->load());thumbs_->DocumentPages(info_.pages,generation_->load());
    if(info_.dirty)canvas_->DropPlaceholders();   // 占位图是磁盘上原版的画面，编辑后立即作废
    canvas_->Selection(page_,annotations_,annotation_);thumbs_->SelectedPages({page_});Select(page_,annotation_);
    RebuildOutline();
    if(sidePanel_==2)RequestAnnotationList();
    // 编辑后旧搜索结果的位置不再可信；复制、保存等只读任务保留结果。
    if(!keepSearch_){searchResults_->ItemCount(0,false);hits_.clear();hit_=-1;lastQuery_.clear();hitLabel_->Text(L"");SyncSearchButtons();}
    else if(!hits_.empty())canvas_->SearchResults(hits_,hit_,false);
    keepSearch_=false;ShowPageNumber(page_);
    UpdateTitle();
    CheckRedactionMarks();
    if(!switchingDocuments_&&loaded_&&activeDocument_)
        for(auto& reader:readers_)if(reader->id==activeDocument_->id)LoadReference(*reader,reader->id,true);
    // 每个文档首次出现表单时提示一次（延后，避免被任务完成提示覆盖）。
    const auto doc=activeDocument_?activeDocument_->id:0;
    if(doc&&info_.hasForm&&formHinted_.insert(doc).second)window_.SetTimeout(.8f,[this,doc]{
        if(activeDocument_&&activeDocument_->id==doc&&loaded_&&info_.hasForm&&!busy_)status_->Text(L"此文档包含可填写的表单：单击蓝色高亮区域填写，“更多 → 重置表单”可恢复默认值");});
}
void Application::Guard(std::function<void()> action){
    if(textEditor_.Active()){FinishText(true,[this,action]{Guard(action);});return;}
    if(busy_||DialogActive())return;
    if(!info_.dirty){action();return;}
    const auto id=activeDocument_?activeDocument_->id:0;
    DialogSpec dialog;
    dialog.title=L"保存“"+name_->Text()+L"”的修改？";
    dialog.message=L"可以保存后继续，或放弃本次修改。放弃不会更改原文件。";
    dialog.primary={L"保存",[this,action,id]{window_.Dispatcher().Post([this,action,id]{ActivateDocument(id);if(activeDocument_&&activeDocument_->id==id)Save(false,action);});}};
    dialog.secondary={L"放弃修改",[this,action]{window_.Dispatcher().Post(action);}};
    dialog.close={L"取消",{}};
    dialog.default_button=DialogCommand::Close;
    dialog.cancel_button=DialogCommand::Close;
    ShowDialog(std::move(dialog));
}
void Application::Open(const fs::path& path,std::wstring password){
    startup::Mark("open");
    if(busy_||DialogActive()){OpenFiles({path});return;}
    if(textEditor_.Active()){FinishText(true,[this,path,password]{Open(path,password);});return;}
    CaptureDocument();
    for(const auto& doc:documents_)if((!doc->source.empty()&&RecentFiles::SamePath(path,doc->source))||(!doc->restored.empty()&&RecentFiles::SamePath(path,doc->restored))){EndOpening();ActivateDocument(doc->id);SetBusy(busy_);return;}
    if(!BeginDocument()){EndOpening();SetBusy(busy_);return;}const auto id=activeDocument_->id;
    const auto options=ConversionOptions{};const bool recovery=path.parent_path()==recoveryRoot_;
    ShowOpening(path);if(!recovery)name_->Text(path.filename().wstring());   // 标签页直接显示文件名，而不是“新标签页”
    // 进度从引擎线程上报：阶段变化立即投递，同阶段最多每 50 ms 投递一次，避免刷屏。
    struct Throttle{std::mutex lock;std::chrono::steady_clock::time_point last{};int stage{-1};};
    auto throttle=std::make_shared<Throttle>();auto post=window_.Dispatcher();auto alive=alive_;
    ProgressSink ui=[this,post,alive,throttle,id](const OperationProgress& p){
        {std::lock_guard guard(throttle->lock);const auto now=std::chrono::steady_clock::now();const int stage=static_cast<int>(p.stage);
            if(stage==throttle->stage&&p.completed!=p.total&&now-throttle->last<std::chrono::milliseconds(50))return;
            throttle->stage=stage;throttle->last=now;}
        post.Post([this,alive,id,p]{if(alive->load()&&opening_&&activeDocument_&&activeDocument_->id==id)OpenProgress(p);});
    };
    taskProgress_=ui;lazyAnnotations_=true;openStarted_=std::chrono::steady_clock::now();firstPaintPending_=true;
    Task(L"打开 "+path.filename().wstring(),[path,password,options,recovery,ui,identity=CacheIdentitySink()](Engine&e,const Cancel& c){
        // 转换阶段只上报、不在回调里抛异常（转换内部可能处在 MuPDF 边界内）；读取阶段可在分块之间取消。
        BindCache(e,recovery?fs::path{}:path,[&]{
            const auto converted=e.converter.Convert(path,options,c,ui);CheckCancel(c);
            const ProgressSink reading=[&ui,&c](const OperationProgress& p){CheckCancel(c);ui(p);};
            e.document.Open(converted.pdf,password,reading);if(recovery)e.document.MarkDirty();e.open=true;
        });
        identity(e.cacheIdentity);
    },[this,path,recovery]{EndOpening();log::Info(L"打开完成（文档就绪）："+std::to_wstring(OpenElapsedMs())+L" ms，"+std::to_wstring(info_.pages.size())+L" 页");source_=recovery?fs::path{}:path;restoredFile_=recovery?path:fs::path{};StampSource();if(!recovery)RememberRecent(path);annotation_=-1;name_->Text(recovery?L"恢复文档.pdf":path.filename().wstring());home_=false;Mode(0);if(recovery||!settings_.restorePosition||!RestorePosition()){if(settings_.defaultFit==1)canvas_->FitWidth();else canvas_->FitPage();Page(0,true);}UpdateTitle();if(!recovery)ShowPlaceholder();if(pendingSplitMode_){const int split=pendingSplitMode_;pendingSplitMode_=0;SetSplit(split);}},
    [this,path,id]{if(openingRing_)openingRing_->Indeterminate(false);if(openingDetail_)openingDetail_->Text(L"此文档需要密码");Prompt(L"需要 PDF 密码",L"输入文档的打开密码。取消只关闭新标签，不影响其他文档。",[this,path,id](std::optional<std::wstring> p){window_.Dispatcher().Post([this,path,id,p]{if(!FindDocument(id))return;if(p){ActivateDocument(id);if(activeDocument_&&activeDocument_->id==id)Open(path,*p);}else{pendingSplitMode_=0;EndOpening();firstPaintPending_=false;DropDocument(id);}});});},
    [this,id](std::wstring error){EndOpening();firstPaintPending_=false;DropDocument(id);pendingSplitMode_=0;Fail(error);},[this,id]{EndOpening();firstPaintPending_=false;DropDocument(id);pendingSplitMode_=0;});
}
void Application::ShowOpening(const fs::path& path,bool animate){
    opening_=true;
    const bool recovery=!recoveryRoot_.empty()&&path.parent_path()==recoveryRoot_;
    const bool convert=!recovery&&_wcsicmp(path.extension().c_str(),L".pdf")!=0;
    if(openingTitle_)openingTitle_->Text(recovery?std::wstring(L"正在恢复文档…"):(convert?L"正在转换 ":L"正在打开 ")+path.filename().wstring()+L"…");
    if(openingDetail_)openingDetail_->Text(convert?L"Word / Excel / PPT / 图片等文件需先转换为 PDF，可能需要几秒钟":L"大文件首次打开可能需要几秒钟");
    if(openingRing_)openingRing_->Indeterminate(animate);
    if(openingBar_){openingBar_->Value(0);openingBar_->Visible(false);}   // 有可度量的进度时才显示
}
void Application::OpenProgress(const OperationProgress& p){
    if(!openingBar_||!openingDetail_)return;
    auto mb=[](uint64_t bytes){wchar_t text[32]{};swprintf_s(text,L"%.1f",bytes/1048576.0);return std::wstring(text);};
    auto bar=[this](float value){openingBar_->Visible(true);openingBar_->Value(std::clamp(value,0.0f,1.0f));};
    // 进度条分段：读取文件 0–55%，解析 58%，页面信息 60–90%，准备首页 92%。只反映已完成的工作，不按时间估算。
    switch(p.stage){
    case ProgressStage::Reading:
        if(p.total){bar(.55f*static_cast<float>(p.completed)/static_cast<float>(p.total));openingDetail_->Text(L"读取文件  "+mb(p.completed)+L" / "+mb(p.total)+L" MB");}
        break;
    case ProgressStage::OfficeConversion:
        openingBar_->Visible(false);openingDetail_->Text(L"正在用 "+(p.backend.empty()?std::wstring(L"Office"):p.backend)+L" 转换为 PDF，完成前无法估算进度");
        break;
    case ProgressStage::TextLayout:case ProgressStage::ImageDecode:
        openingBar_->Visible(false);openingDetail_->Text(L"正在转换为 PDF…");
        break;
    case ProgressStage::Validating:openingDetail_->Text(L"正在检查转换结果…");break;
    case ProgressStage::Inspecting:
        if(p.total){bar(.60f+.30f*static_cast<float>(p.completed)/static_cast<float>(p.total));openingDetail_->Text(L"读取页面信息  "+std::to_wstring(p.completed)+L" / "+std::to_wstring(p.total)+L" 页");}
        else{bar(.58f);openingDetail_->Text(L"解析文档结构…");}
        break;
    case ProgressStage::Complete:bar(.92f);openingDetail_->Text(L"准备首页…");break;
    default:break;
    }
}
void Application::EndOpening(){
    if(!opening_)return;opening_=false;
    if(openingRing_)openingRing_->Indeterminate(false);   // 隐藏后停止旋转动画，避免空转重绘
}
void Application::ChooseOpen(){if(busy_)return;auto files=Pick(true);if(!files.empty())OpenFiles(std::move(files));}
void Application::Save(bool as,std::function<void()> after){
    if(textEditor_.Active()){FinishText(true,[this,as,after]{Save(as,after);});return;}
    if(!loaded_||busy_)return;
    auto path=source_;
    if(as||path.empty()||path.extension()!=L".pdf")path=Destination(source_.empty()?L"未命名.pdf":source_.stem().wstring()+L"_编辑.pdf");
    if(path.empty())return;
    for(const auto& doc:documents_)if(doc!=activeDocument_&&!doc->source.empty()&&RecentFiles::SamePath(path,doc->source)){Fail(L"目标文件已在另一个标签页打开。请切换到那个标签保存，或另选文件名，避免覆盖另一份未保存修改。");return;}
    keepSearch_=true;
    // 保存后不重新绑定缓存身份（另存时可能刚加了密码），该文件下次打开时再绑定。
    Task(L"保存 PDF",[path,identity=CacheIdentitySink()](Engine&e,const Cancel& c){e.cacheIdentity.clear();identity({});e.document.Save(path,c);},[this,path,after]{source_=path;StampSource();RememberRecent(path);std::error_code error;if(!restoredFile_.empty()){fs::remove(restoredFile_,error);restoredFile_.clear();}if(!recoveryFile_.empty())fs::remove(recoveryFile_,error);name_->Text(path.filename().wstring());status_->Text(L"已保存："+path.wstring());if(save_)save_->Flash();if(after)after();});
}
void Application::Page(int p,bool scroll){
    if(textEditor_.Active()&&p!=textPage_){FinishText(true,[this,p,scroll]{Page(p,scroll);});return;}
    if(!loaded_||p<0||p>=static_cast<int>(info_.pages.size()))return;
    if(scroll)canvas_->GoTo(p);
    if(scroll||page_!=p)thumbs_->GoTo(p);
    thumbs_->SelectedPages({p});
    ShowPageNumber(p);SyncOutline(p);
    if(page_==p&&!annotations_.empty())return;
    page_=p;annotation_=-1;annotations_.clear();canvas_->Selection(p,{});Select(p,-1);
    auto post=window_.Dispatcher();auto alive=alive_;auto gen=generation_->load();
    LoadAnnotations(p,gen,false);
}
// 读取批注需要完整加载页面。批注极多的页面（SlowAnnotations）要数秒，放在高优先级队列会挡住首屏正文，
// 所以改到 deferred 队列：主视图图块画完之后再读。
void Application::LoadAnnotations(int p,uint64_t gen,bool deferred){
    auto post=window_.Dispatcher();auto alive=alive_;
    auto job=[this,post,alive,p,gen,deferred](Engine&e){
        try{if(!e.open)return;
            if(!deferred&&e.document.SlowAnnotations(p)){post.Post([this,alive,p,gen]{if(alive->load()&&generation_->load()==gen&&page_==p)LoadAnnotations(p,gen,true);});return;}
            auto a=e.document.Annotations(p);post.Post([this,alive,p,gen,a=std::move(a)]{if(alive->load()&&generation_->load()==gen&&page_==p){annotations_=a;canvas_->Selection(p,a);if(pendingSelect_&&pendingSelect_->first==p){const int id=pendingSelect_->second;pendingSelect_.reset();Select(p,id);canvas_->Selection(p,annotations_,annotation_);}}});}catch(...){}
    };
    if(deferred)AfterFirstPaint(gen,std::move(job));else worker_->Submit(std::move(job));
}
// 推迟的任务（完整加载批注极多的页面，数秒且不可中断）要等主视图拿到本版本的第一块图块再交给 deferred 队列：
// 那时视口内其余图块已经排在 render 队列里，自然先画完。新窗口首次布局可能慢于 Worker 的静止等待，单靠计时不够。
// 收不到图块（最小化、渲染失败等）时 2 秒后照常放行。
void Application::AfterFirstPaint(uint64_t gen,std::function<void(Engine&)> job){
    if(generation_->load()!=gen)return;
    if(paintedGeneration_==gen){worker_->SubmitDeferred(std::move(job));return;}
    if(afterPaintGeneration_!=gen){afterPaintGeneration_=gen;afterPaint_.clear();
        auto alive=alive_;window_.SetTimeout(2.f,[this,alive,gen]{if(alive->load())FirstPaint(gen);});}
    afterPaint_.push_back(std::move(job));
}
void Application::ReleaseTiles(){
    holdTiles_=false;auto held=std::move(heldTiles_);heldTiles_.clear();
    if(!worker_)return;
    for(auto& [background,job]:held){if(background)worker_->SubmitBackground(std::move(job));else worker_->Submit(std::move(job),false);}
}
std::function<void(const std::wstring&)> Application::CacheIdentitySink(){
    const auto id=activeDocument_?activeDocument_->id:0;auto post=window_.Dispatcher();auto alive=alive_;
    return [this,id,post,alive](const std::wstring& identity){
        post.Post([this,id,alive,identity]{if(alive->load()&&id&&FindDocument(id)){if(identity.empty())cacheIds_.erase(id);else cacheIds_[id]=identity;}});
    };
}
void Application::CheckIdle(){
    if(closing_||documents_.empty())return;
    if(smoke_&&GetEnvironmentVariableW(L"LPDF_TAB_TRACE",nullptr,0)){
        std::ofstream out("tab-trace.txt",std::ios::app);auto m=ProcessMemory();
        out<<GetTickCount64()/1000<<" "<<documents_.size()<<" "<<m.privateMb<<" "<<m.workingMb<<" "<<GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)<<" "<<GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<<"\n";
    }
    static const auto thresholds=IdleThresholds();
    auto backgroundDelay=thresholds.second;
    const bool custom=GetEnvironmentVariableW(L"LPDF_IDLE_RELEASE_SECONDS",nullptr,0)!=0;
    const bool many=!custom&&documents_.size()>=12;
    bool aboveBudget=false,criticalPressure=false;
    std::vector<std::shared_ptr<DocumentSession>> cold;
    if(documents_.size()>=2&&!custom){
        MEMORYSTATUSEX state{};state.dwLength=sizeof(state);
        const bool pressure=GlobalMemoryStatusEx(&state)&&(state.dwMemoryLoad>=85||state.ullAvailPhys<1024ull*1024*1024);
        const auto usage=ProcessMemory();
        criticalPressure=pressure||usage.privateMb>900||usage.workingMb>800;
        aboveBudget=criticalPressure||usage.privateMb>600||usage.workingMb>480;
        backgroundDelay=std::chrono::seconds(pressure?20:60);
    }
    const auto now=std::chrono::steady_clock::now();
    const bool minimized=IsIconic(static_cast<HWND>(window_.NativeHandle()))!=0;
    std::vector<std::shared_ptr<DocumentSession>> hot;
    if((aboveBudget||many)&&!criticalPressure&&!minimized){
        for(const auto& d:documents_){
            if(d==activeDocument_||IsReference(d->id)||d->memoryReleased||d->idleJob)continue;
            if(now<d->protectUntil||(many&&d->lastActivation!=std::chrono::steady_clock::time_point{}))hot.push_back(d);
        }
        std::sort(hot.begin(),hot.end(),[](const auto& a,const auto& b){return a->lastActivation>b->lastActivation;});
        if(hot.size()>3)hot.resize(3);
    }
    for(const auto& doc:documents_){
        const bool active=doc==activeDocument_;
        if((active&&!home_&&!minimized)||IsReference(doc->id)){
            doc->Wake();continue;
        }
        if(doc->idleSince==std::chrono::steady_clock::time_point{})doc->idleSince=now;
        if(doc->memoryReleased||doc->idleJob||doc->backupPending->load())continue;
        const auto idle=now-doc->idleSince;
        if(active){
            if(idle>=(minimized?thresholds.first:thresholds.second)&&!busy_&&!opening_&&!aloud_.active&&!textEditor_.Active())
                ReleaseIdle(doc,true);
            continue;
        }
        if(idle<(minimized?thresholds.first:backgroundDelay)){
            if(minimized||(!aboveBudget&&!many)||idle<std::chrono::seconds(aboveBudget?5:8))continue;
            // Tab count alone must not accelerate reclamation of edited documents.
            if(!aboveBudget&&(doc->info.dirty||doc->info.canUndo||doc->info.canRedo))continue;
            if(std::find(hot.begin(),hot.end(),doc)!=hot.end())continue;
        }
        cold.push_back(doc);
    }
    std::stable_sort(cold.begin(),cold.end(),[](const auto& a,const auto& b){return a->idleSince<b->idleSince;});
    const size_t limit=custom?cold.size():(criticalPressure?8u:many?6u:3u);
    for(size_t i=0;i<std::min(limit,cold.size());++i)ReleaseIdle(cold[i],false);
}
void Application::ReleaseIdle(const std::shared_ptr<DocumentSession>& doc,bool active){
    auto worker=active?worker_:doc->worker;if(!worker)return;
    if(doc->idleJob||doc->memoryReleased)return;
    const auto token=doc->idleJob=std::make_shared<std::atomic_bool>(false);
    if(active){canvas_->ReleaseHiddenTiles();thumbs_->ReleaseHiddenTiles();}
    const auto id=doc->id;const auto title=active?name_->Text():doc->title;const auto before=ProcessMemory();
    auto post=window_.Dispatcher();auto alive=alive_;
    // 最低优先级：排在该文档所有正常工作之后。
    worker->SubmitBackground([this,post,alive,id,title,before,token](Engine& e){
        if(!alive->load()||token->load())return;
        Document::MemoryRelease result{};bool done=false;
        try{if(e.open){result=e.document.ReleaseMemory();done=true;}}catch(...){/* retry at the next idle check */}
        if(!alive->load()||token->load())return;
        // Heap compaction is process-wide; avoid one simultaneous pass per worker.
        static std::atomic<ULONGLONG> lastCompact{};
        const auto now=GetTickCount64();auto last=lastCompact.load();
        if(done&&now>last+1000&&lastCompact.compare_exchange_strong(last,now))_heapmin();
        post.Post([this,alive,id,title,before,result,token,done]{
            if(!alive->load()||token->load())return;
            auto session=FindDocument(id);if(!session||session->idleJob!=token)return;
            session->idleJob.reset();session->memoryReleased=done;
            if(!done)return;
            // 当前文档：正文先行的补全记录作废，重画出的临时画面可以再次补全（见 CompletePageLater）。
            if(activeDocument_&&activeDocument_->id==id){completingGeneration_=0;completing_.clear();}
            if(smoke_&&GetEnvironmentVariableW(L"LPDF_TAB_TRACE",nullptr,0))std::ofstream("tab-trace.txt",std::ios::app)<<"released "<<id<<"\n";
            const auto after=ProcessMemory();
            log::Info(L"空闲释放内存："+title+L"，显示列表 "+std::to_wstring(result.lists)+L"、页面 "+std::to_wstring(result.pages)+
                (result.reopened?L"，已从内存副本重开":L"，有修改或撤销记录（保留已解析对象）")+
                L"；进程私有 "+Mb(before.privateMb)+L" → "+Mb(after.privateMb)+L" MB，工作集 "+Mb(before.workingMb)+L" → "+Mb(after.workingMb)+L" MB");
        });
    });
}
void Application::ShowPlaceholder(bool switching){
    if(!loaded_||info_.dirty||!activeDocument_||page_<0||page_>=static_cast<int>(info_.pages.size()))return;
    const int page=page_;const auto id=activeDocument_->id;const auto tone=canvas_->Tone();const auto started=std::chrono::steady_clock::now();
    const auto identity=cacheIds_.find(id);if(identity==cacheIds_.end()||identity->second.empty()||!alive_->load())return;
    if(!cacheWorker_)cacheWorker_=std::make_shared<Worker>();
    auto post=window_.Dispatcher();auto alive=alive_;
    // 在缓存线程上读盘、解码一张 PNG（几十毫秒），不经过引擎：此时 RequestVisible 已同步提交了首批图块，
    // 引擎可能正在画一块数秒的整页（批注极多），排在引擎队列里就要等它画完。未修改由上面的 info_.dirty 保证。
    cacheWorker_->Submit([this,post,alive,page,id,tone,switching,started,epoch=generation_->load(),key=thumbcache::Key(identity->second,L"view:"+std::to_wstring(page))](Engine&){
        if(!alive->load())return;
        auto hit=thumbcache::Load(key);
        if(!hit||hit->bitmap.bgra.empty())return;
        auto bitmap=std::move(hit->bitmap);ApplyTone(tone,bitmap.bgra,bitmap.width,bitmap.height,bitmap.stride);
        post.Post([this,alive,page,id,switching,started,tone,epoch,bitmap=std::move(bitmap)]()mutable{
            if(!alive->load()||!activeDocument_||activeDocument_->id!=id||!loaded_||info_.dirty)return;
            if(page_!=page||generation_->load()!=epoch||canvas_->Tone()!=tone)return;
            canvas_->Placeholder(page,std::move(bitmap));
            if(!canvas_->HasPlaceholder(page))return;
            if(switching)log::Info(L"切换标签：占位图已显示，"+std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count())+L" ms（第 "+std::to_wstring(page+1)+L" 页）");
            else log::Info(L"占位图已显示："+std::to_wstring(OpenElapsedMs())+L" ms（第 "+std::to_wstring(page+1)+L" 页）");
        });
    });
}
void Application::CachePreview(const fs::path& path,int page){
    if(path.empty()||page<0||!alive_->load())return;
    if(!thumbWorker_)thumbWorker_=std::make_shared<Worker>();
    auto alive=alive_;
    thumbWorker_->Submit([alive,path,page,previews=previewAbort_](Engine&){
        if(!alive->load())return;
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        const auto identity=PdfIdentity(path);if(identity.empty())return;
        const auto viewKey=thumbcache::Key(identity,L"view:"+std::to_wstring(page)),recentKey=thumbcache::Key(identity,L"recent");
        const bool needView=!thumbcache::Load(viewKey),needRecent=!thumbcache::Load(recentKey);
        if(!needView&&!needRecent)return;
        try{
            Document preview;
            {std::lock_guard lock(previews->mutex);if(previews->stopped)return;previews->current=&preview;}
            struct Unregister{PreviewAbort& slot;~Unregister(){std::lock_guard lock(slot.mutex);slot.current=nullptr;}} unregister{*previews};
            preview.OpenForPreview(path);
            const int pages=preview.PageCountForPreview();
            if(page>=pages)return;
            Bitmap view,thumb;
            if(needView){const auto g=preview.PreviewGeometry(page);view=preview.Render(page,std::clamp(PreviewLongSide/std::max({1.0f,g.width,g.height}),.05f,4.0f));}
            if(needRecent){
                const auto first=preview.PreviewGeometry(0);const float scale=RecentThumbScale(first);
                if(page==0&&needView&&first.width*scale<=360&&first.height*scale<=300&&preview.LargeImagePreview(0))
                    thumb=PreviewThumbnail(view,int(std::ceil(first.width*scale)),int(std::ceil(first.height*scale)));
                if(thumb.bgra.empty())thumb=preview.Render(0,scale);
            }
            if(PdfIdentity(path)!=identity)return;   // 渲染期间文件被改写：不存
            if(needView)thumbcache::Store(viewKey,{view,pages,false});
            if(needRecent)thumbcache::Store(recentKey,{thumb,pages,false});
            if(needView)log::Info(L"已缓存整页预览：第 "+std::to_wstring(page+1)+L" 页 "+std::to_wstring(view.width)+L"×"+std::to_wstring(view.height));
        }catch(...){/* 需要密码、已中止或损坏：不缓存 */}
    },false);
}
void Application::FirstPaint(uint64_t gen){
    if(generation_->load()!=gen||paintedGeneration_==gen)return;
    paintedGeneration_=gen;
    if(afterPaintGeneration_==gen&&worker_)for(auto& job:afterPaint_)worker_->SubmitDeferred(std::move(job));
    afterPaint_.clear();
}
// 正文先行的临时图块：每页每个版本只补全一次。补全后画面有变化（有可见批注 / 控件）就升一个版本重画，
// 旧图块留作底图，所以只是批注“浮现”出来，不会闪白。
void Application::CompletePageLater(int page,uint64_t gen){
    if(!loaded_||generation_->load()!=gen)return;
    if(completingGeneration_!=gen){completingGeneration_=gen;completing_.clear();}
    if(!completing_.insert(page).second)return;
    auto post=window_.Dispatcher();auto alive=alive_;auto generation=generation_;
    AfterFirstPaint(gen,[this,post,alive,generation,page,gen](Engine&e){
        if(!alive->load()||generation->load()!=gen||!e.open)return;
        bool changed=false;const auto started=std::chrono::steady_clock::now();
        try{changed=e.document.CompletePage(page);}catch(...){return;/* 补全失败时保留正文画面 */}
        const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
        post.Post([this,alive,gen,page,changed,ms]{
            if(!alive->load())return;
            log::Info(L"正文先行：第 "+std::to_wstring(page+1)+L" 页批注补全 "+std::to_wstring(ms)+L" ms，"+(changed?L"画面有变化（可见批注或透明组不同），重画":L"无可见批注，沿用正文画面"));
            if(changed&&loaded_&&generation_->load()==gen)PagesCompleted();
            else if(!changed&&loaded_&&generation_->load()==gen){canvas_->ConfirmTiles(page);thumbs_->ConfirmTiles(page);}});
    });
}
void Application::PagesCompleted(){
    ++*generation_;const auto gen=generation_->load();
    canvas_->DocumentPages(info_.pages,gen);thumbs_->DocumentPages(info_.pages,gen);
    canvas_->Selection(page_,annotations_,annotation_);thumbs_->SelectedPages({page_});
    if(!hits_.empty())canvas_->SearchResults(hits_,hit_,false);
    // 旧版本的批注请求回来时会因版本不符被丢弃，所以总是按新版本重读一次（页面已加载，很快）。
    LoadAnnotations(page_,gen,false);
}
// 链接与表单字段同样要完整加载页面；正文先行的页面推迟到 deferred 队列（同 LoadAnnotations）。
void Application::RequestLinks(PdfCanvas* c,int page,uint64_t gen,bool deferred){
    auto alive=alive_;auto post=window_.Dispatcher();
    auto job=[this,c,alive,post,page,gen,deferred](Engine& e){
        if(!alive->load()||!e.open)return;
        try{if(!deferred&&e.document.SlowAnnotations(page)){post.Post([this,c,alive,page,gen]{if(alive->load()&&generation_->load()==gen)RequestLinks(c,page,gen,true);});return;}}catch(...){}
        std::vector<Link> links;std::vector<FormField> fields;
        try{links=e.document.Links(page);}catch(...){/* 链接读取失败不影响阅读 */}
        try{fields=e.document.FormFields(page);}catch(...){/* 表单字段读取失败时仅不可点击填写 */}
        post.Post([c,alive,page,gen,links=std::move(links),fields=std::move(fields)]()mutable{if(alive->load())c->AcceptLinks(page,gen,std::move(links),std::move(fields));});
    };
    if(deferred)AfterFirstPaint(gen,std::move(job));else worker_->Submit(std::move(job),false);
}
void Application::Wire(PdfCanvas* c){
    auto alive=alive_;auto post=window_.Dispatcher();auto generation=generation_;
    struct LayerCache {std::mutex mutex;uint64_t generation{};std::map<int,std::shared_ptr<std::vector<Annotation>>> pages;};
    auto layers=std::make_shared<LayerCache>();
    c->request_tile=[this,c,alive,post,generation,layers](TileRequest request){
        const bool tryPreview=c==canvas_&&firstPaintPending_&&request.key.page==page_&&request.key.textLayer&&
            request.key.x>=0&&request.hiddenAnnotation==-1&&!c->HasPlaceholder(page_);
        auto job=[this,c,alive,post,generation,layers,request,tryPreview](Engine&e){
            if(!alive->load()||generation->load()!=request.generation||(request.cancelled&&request.cancelled->load())||!e.open)return;
            try{
                std::shared_ptr<std::vector<Annotation>> text;
                // 正文先行的页面暂不读文字批注（要完整加载页面）；补全后升版本重画时再读。
                if(request.key.textLayer&&!e.document.SlowAnnotations(request.key.page)){
                    std::lock_guard lock(layers->mutex);
                    if(layers->generation!=request.generation){layers->generation=request.generation;layers->pages.clear();}
                    auto& entry=layers->pages[request.key.page];
                    if(!entry)entry=std::make_shared<std::vector<Annotation>>(e.document.Annotations(request.key.page));
                    text=entry;
                }
                bool provisional=false;
                // 侧栏缩略图走磁盘缓存：仅当内存文档与磁盘上这一版文件一致（未修改）时读写；缓存的是上色调之前的位图。
                const auto cacheKey=c==thumbs_&&request.hiddenAnnotation<0&&!e.cacheIdentity.empty()&&!e.document.Dirty()?thumbcache::Key(e.cacheIdentity,ThumbPurpose(request)):std::wstring{};
                Bitmap bitmap;bool cached=false;
                const bool fast=request.key.motionPreview&&e.document.LargeImagePreview(request.key.page);
                if(!cacheKey.empty())if(auto hit=thumbcache::Load(cacheKey);hit&&!hit->bitmap.bgra.empty()){bitmap=std::move(hit->bitmap);cached=true;}
                if(!cached){
                    if(tryPreview&&e.document.DenseVectorPreview(request.key.page)){
                        try{
                            const auto g=e.document.PreviewGeometry(request.key.page);
                            const float edge=std::max(g.width,g.height);
                            if(edge>=64.f&&edge*request.scale>=960.f){
                                auto low=e.document.Render(request.key.page,512.f/edge,{},-1,true,false,nullptr,false,request.cancelled);
                                ApplyTone(request.tone,low.bgra,low.width,low.height,low.stride);
                                post.Post([this,c,alive,generation,request,low=std::move(low)]()mutable{
                                    if(!alive->load()||generation->load()!=request.generation||generation!=generation_||
                                       !firstPaintPending_||page_!=request.key.page||info_.dirty||c->Tone()!=request.tone||
                                       (request.cancelled&&request.cancelled->load())||c->HasPlaceholder(page_))return;
                                    c->Placeholder(page_,std::move(low));
                                    if(smoke_&&GetEnvironmentVariableW(L"LPDF_TAB_TRACE",nullptr,0))std::ofstream("tab-trace.txt",std::ios::app)<<"vector-preview "<<OpenElapsedMs()<<"\n";
                                });
                            }
                        }catch(const Cancelled&){throw;}catch(const std::exception&){/* Full tile remains authoritative. */}
                    }
                    if(!alive->load()||generation->load()!=request.generation||(request.cancelled&&request.cancelled->load()))return;
                    bitmap=e.document.Render(request.key.page,request.scale,request.clip,request.hiddenAnnotation,request.key.textLayer,false,&provisional,fast,request.cancelled);
                    // 正文先行的临时画面不存。
                    if(!cacheKey.empty()&&!provisional&&!(request.cancelled&&request.cancelled->load()))thumbcache::Store(cacheKey,{bitmap,0,false});
                }
                if(!alive->load()||generation->load()!=request.generation||(request.cancelled&&request.cancelled->load()))return;
                ApplyTone(request.tone,bitmap.bgra,bitmap.width,bitmap.height,bitmap.stride);
                if(request.cancelled&&request.cancelled->load())return;
                post.Post([this,c,alive,generation,request,text,provisional,fast,bitmap=std::move(bitmap)]()mutable{if(alive->load()){
                    if(text)c->AcceptTextLayer(request.key.page,request.generation,*text);
                    c->AcceptTile(request,std::move(bitmap),provisional,fast);
                    if(c==canvas_)FirstPaint(request.generation);
                    if(provisional)CompletePageLater(request.key.page,request.generation);
                    if(c==canvas_&&firstPaintPending_&&loaded_&&generation->load()==request.generation){firstPaintPending_=false;startup::Mark("tile");const auto elapsed=OpenElapsedMs();log::Info(L"打开完成（首屏已显示）："+std::to_wstring(elapsed)+L" ms"+(provisional?L"（正文先行）":L""));
                        if(elapsed>500&&!info_.dirty)CachePreview(source_,page_);}
                }});
            }catch(const Cancelled&){return;}catch(const std::exception& ex){auto message=ErrorText(ex);post.Post([this,c,alive,request,generation,message]{if(alive->load()&&generation->load()==request.generation){c->FailTile(request.key);status_->Text(L"页面渲染失败："+message);}});}
        };
        // 主视图图块优先；侧栏缩略图排在最后（大图纸一张缩略图可达 1–2 s，不能挡在正文首屏前面）。
        auto enqueue=[this,c](std::function<void(Engine&)> job){
            if(holdTiles_){heldTiles_.emplace_back(c==thumbs_,std::move(job));return;}
            if(c==thumbs_)worker_->SubmitBackground(std::move(job));else worker_->Submit(std::move(job),false);
        };
        // 侧栏缩略图先在缓存线程查磁盘缓存：命中直接显示，不占引擎；未命中再照常排队渲染（渲染后写入缓存）。
        const auto id=activeDocument_?cacheIds_.find(activeDocument_->id):cacheIds_.end();
        if(c==thumbs_&&alive->load()&&request.hiddenAnnotation<0&&!info_.dirty&&id!=cacheIds_.end()&&!id->second.empty()){
            if(!cacheWorker_)cacheWorker_=std::make_shared<Worker>();
            cacheWorker_->Submit([this,c,alive,post,request,job,enqueue,key=thumbcache::Key(id->second,ThumbPurpose(request))](Engine&){
                if(!alive->load()||(request.cancelled&&request.cancelled->load()))return;
                auto hit=thumbcache::Load(key);
                if(hit&&!hit->bitmap.bgra.empty())ApplyTone(request.tone,hit->bitmap.bgra,hit->bitmap.width,hit->bitmap.height,hit->bitmap.stride);
                post.Post([this,c,alive,request,job,enqueue,hit=std::move(hit)]()mutable{
                    if(!alive->load())return;
                    if(hit&&!hit->bitmap.bgra.empty())c->AcceptTile(request,std::move(hit->bitmap));
                    else if(!(request.cancelled&&request.cancelled->load()))enqueue(std::move(job));
                });
            },true);
            return;
        }
        enqueue(std::move(job));
    };
    c->page_changed=[this,c](int p){if(c==canvas_)WakeViewBar();if(!switchingDocuments_)Page(p);};
    if(c==canvas_){
        c->pages_selected=[this](size_t n){PageSelectionHint(n);};
        c->delete_pages=[this]{if(loaded_&&!busy_&&mode_==2)DeleteSelectedPages();};
    }
    c->request_sprite=[this,c,alive,post,generation](SpriteRequest request){
        worker_->Submit([c,alive,post,generation,request](Engine&e){
            if(!alive->load()||generation->load()!=request.generation||!e.open)return;
            try{auto sprite=e.document.RenderAnnotation(request.page,request.id,request.scale);
                post.Post([c,alive,request,sprite=std::move(sprite)]()mutable{if(alive->load())c->AcceptSprite(request,std::move(sprite));});
            }catch(...){/* 预览失败时退回原有行为：拖动中仅移动选框。 */}
        });
    };
    if(c==canvas_){
        c->edit_text=[this](int p,int id,Point caret){
            auto it=std::find_if(annotations_.begin(),annotations_.end(),[id](const auto& a){return a.id==id;});
            if(it!=annotations_.end()){if(it->type==Tool::Note)EditNote(p,*it);else if(it->type==Tool::Stamp)EditStamp(p,*it);else BeginText(p,*it,caret);}
        };
        c->editor_layout=[this](lg::Rect bounds,lg::Rect viewport,float scale,float dpi){
            textSync_=true;textEditor_.Place(bounds,viewport,scale,dpi);textFormatBar_.Place(bounds,viewport,dpi);textSync_=false;
        };
        c->draft_resized=[this](Rect bounds,bool resized){
            if(textDraft_){
                const bool heightChanged=std::abs(textDraft_->bounds.h-bounds.h)>.5f;
                textGeometryChanged_=true;textDraft_->bounds=bounds;
                if(resized){textDraft_->fixedTextBox=true;textDraft_->textSizing=heightChanged?TextSizing::Fixed:TextSizing::Width;textMinHeight_=heightChanged?bounds.h:0;}
                TextChanged();textEditor_.Focus();
            }
        };
        c->commit_text=[this]{FinishText(true);};
    }
    c->request_highlight=[this,c,alive,post,generation](HighlightRequest request){
        worker_->Submit([c,alive,post,generation,request](Engine& e){
            if(!alive->load()||request.cancelled->load()||generation->load()!=request.generation||!e.open)return;
            try{auto resolved=request;auto quads=ResolveHighlight(e.document,resolved);
                post.Post([c,alive,resolved,quads=std::move(quads)]()mutable{if(alive->load())c->AcceptHighlight(resolved,std::move(quads));});
            }catch(...){/* Preview failure never mutates the document; creation reports errors. */}
        });
    };
    c->delete_annotation=[this](int p,int id){DeleteAnnotation(p,id);};
    c->create_annotation=[this](int p,Tool t,Rect r,std::vector<Point> points){Annotate(p,t,r,std::move(points));};
    c->update_annotation=[this](int p,Annotation a){Task(L"调整批注",[p,a](Engine&e,const Cancel&){e.document.UpdateAnnotation(p,a);});};
    c->select_annotation=[this](int p,int id){Select(p,id);};
    c->reorder_page=[this](int from,int to){
        if(busy_||from==to)return;std::vector<int> order(info_.pages.size());std::iota(order.begin(),order.end(),0);
        if(from<0||to<0||from>=static_cast<int>(order.size())||to>=static_cast<int>(order.size()))return;
        const int n=order[from];order.erase(order.begin()+from);order.insert(order.begin()+to,n);
        Task(L"重排页面",[order](Engine&e,const Cancel&){e.document.Reorder(order);});
    };
    // 网格拖动重排（页面视图 / 侧栏缩略图）：发起方已在本地按新顺序排好并播放落位动画；
    // 另一视图同步预排，文档任务完成后恢复选中与当前页，全程不闪旧内容。
    c->reorder_pages=[this,c](std::vector<int> order,std::vector<int> selected,int current)->bool{
        if(busy_||!loaded_||textEditor_.Active()||order.size()!=info_.pages.size()||current<0||current>=static_cast<int>(order.size()))return false;
        const std::wstring message=selected.size()>1?L"已移动 "+std::to_wstring(selected.size())+L" 页"
            :L"第 "+std::to_wstring(order[current]+1)+L" 页已移到第 "+std::to_wstring(current+1)+L" 位";
        PdfCanvas* other=c==canvas_?thumbs_:canvas_;
        page_=current;other->PreviewOrder(order);
        Task(L"重排页面",[order](Engine&e,const Cancel&){e.document.Reorder(order);},
            [this,selected,current,message]{
                if(mode_==2){canvas_->SelectedPages(selected);PageSelectionHint(selected.size());}
                Page(current,false);status_->Text(message+L"  ·  Ctrl+Z 撤销");
            },{},[this](std::wstring error){canvas_->ResetTiles();thumbs_->ResetTiles();Fail(error);});
        return true;
    };
    c->files_dropped=[this](std::vector<fs::path> paths){if(mode_!=3)OpenFiles(std::move(paths));else Queue(std::move(paths));};
    if(c==canvas_){   // 主画布：拖入文件 = 插入（Shift = 仍在新标签打开）；侧栏缩略图保持原行为
        c->native_window=[this]{return window_.NativeHandle();};
        // 在 OLE Drop 回调里不做事：投递到消息队列后再处理，资源管理器（拖动源）立即得到返回。
        c->files_insert=[this,alive=alive_](std::vector<fs::path> paths,int before){
            window_.Dispatcher().Post([this,alive,paths=std::move(paths),before]()mutable{if(alive->load())InsertDroppedFiles(std::move(paths),before);});
        };
    }
    c->text_selection=[this](int p,Rect r){Copy(p,r);};
    c->copy_selection=[this](PdfCanvas::TextSelection selection){CopySelection(selection);};
    c->selection_changed=[this](PdfCanvas::TextSelection selection){
        if(selection.page>=0&&!selection.quads.empty())status_->Text(L"已选中文字 · Ctrl+C 复制，右键可高亮或搜索");
    };
    c->request_links=[this,c](int page,uint64_t gen){RequestLinks(c,page,gen,false);};
    if(c==canvas_){
        c->activate_field=[this](int p,FormField f){FillField(p,f);};
        c->redact_add=[this](int p,Rect r){AddRedactions({{p,r}},L"区域");};
        c->redact_remove=[this](size_t i){RemoveRedaction(i);};
        c->redact_escape=[this]{ExitRedaction(false);};
    }
    c->link_hover=[this](const Link* link){
        if(!link){if(!linkStatus_.empty()&&status_->Text()==linkStatus_){status_->Quiet(statusBeforeLink_);HideStatusToast(false);}linkStatus_.clear();return;}
        if(linkStatus_.empty())statusBeforeLink_=status_->Text();
        linkStatus_=link->External()?L"链接 · "+link->uri:L"单击跳转到第 "+std::to_wstring(link->page+1)+L" 页";
        status_->Text(linkStatus_);
    };
    c->activate_link=[this](Link link){FollowLink(link);};
    c->context_menu=[this](lg::Point point){ShowCanvasMenu(point);};
    c->page_menu=[this](lg::Point point,int page){ShowPageMenu(point,page);};
    if(c==canvas_)c->open_page=[this](int p){if(!loaded_||busy_)return;Mode(0);Page(p,true);};
    if(c==canvas_)c->navigate=[this](int d){if(loaded_&&!busy_&&!textEditor_.Active())Navigate(d);};
}
void Application::BeginText(int p,Annotation value,std::optional<Point> caret){
    if(busy_||textEditor_.Active()||value.type!=Tool::Text||value.readOnly)return;
    if(value.rotation!=0){Alert(L"暂不支持",L"旋转文字的页内编辑尚未完成。");return;}
    // Editing is an in-place operation in either Select or Text. Do not switch
    // workspaces/tools: showing the properties pane or redisplaying the canvas
    // would change fit scale/scroll before placing the caret.
    textPage_=p;annotation_=value.id;textOriginal_=value.id>=0?std::optional<Annotation>(value):std::nullopt;
    lg::TextLayout initialLayout;
    value.bounds=FitTextBounds(value,info_.pages[p],initialLayout);
    textGeometryChanged_=false;textDraft_=value;textMinHeight_=value.textSizing==TextSizing::Fixed?value.bounds.h:0;
    if(!caret)canvas_->FocusText(p,value.bounds);
    // Entering editing preserves page zoom and document data; only the UI frame fits content.
    textSync_=true;const auto owner=static_cast<HWND>(window_.NativeHandle());
    textEditor_.Begin(owner,value,[this](bool apply){FinishText(apply);});
    textEditor_.save=[this]{Save(false);};textEditor_.format_shortcut=[this](wchar_t key){textFormatBar_.Toggle(key);};
    textFormatBar_.Begin(owner,value,[this](TextFormat format,float size){FormatText(std::move(format),size);},
        [this](bool apply){FinishText(apply);},[this]{textEditor_.Focus();},[this]{FitText();});
    textSync_=false;
    canvas_->Draft(value,p);textEditor_.Focus();
    if(caret)textEditor_.CaretAt(canvas_->ClientPoint(p,*caret),GetDpiForWindow(owner)/96.0f);
    finishText_->Visible(true);cancelText_->Visible(true);textBar_->Visible(true);editText_->Visible(false);
    deleteText_->Enabled(false);undo_->Enabled(false);redo_->Enabled(false);
    ShowProperties(value,value.id>=0);propEmpty_->Visible(false);propEditor_->Visible(true);propLabel_->Text(L"正在页内编辑文字");editText_->Visible(false);deleteText_->Enabled(false);
    size_->Enabled(true);opacity_->Enabled(true);size_->Text(std::to_wstring(static_cast<int>(value.fontSize)));opacity_->Text(std::to_wstring(static_cast<int>(value.opacity*100)));
    textFormatBar_.Overflow(textEditor_.RequiredHeight()>value.bounds.h+.5f);
    status_->Text(L"框旁修改字体和格式 · Enter 换行 · 点击页面空白 / Ctrl+Enter 完成 · Esc 取消");
}
void Application::FormatText(TextFormat format,float size){
    if(!textDraft_)return;
    textDraft_->textFormat=std::move(format);textDraft_->fontSize=size;
    textSync_=true;textEditor_.Style(size,textDraft_->textFormat);textSync_=false;
    size_->Text(std::to_wstring(size));TextChanged();
}
void Application::FitText(){
    if(!textDraft_||!textEditor_.Active())return;
    textDraft_->textSizing=TextSizing::Auto;textGeometryChanged_=true;textMinHeight_=0;
    TextChanged();textEditor_.ScrollToTop();
}
void Application::TextChanged(){
    if(textSync_||!textEditor_.Active()||!textDraft_)return;
    const auto& page=info_.pages[textPage_];
    const auto old=textDraft_->bounds;
    const float available=std::max(6.0f,page.originX+page.width-old.x);
    const bool automatic=textDraft_->textSizing==TextSizing::Auto;
    const float width=automatic?available:std::clamp(old.w,6.0f,available);
    const auto needed=textEditor_.FittedSize(width);
    auto box=old;
    if(automatic)box.w=std::clamp(std::ceil((needed.w+.5f)*64.0f)/64.0f,std::min(available,6.0f),available);
    box.h=std::clamp(std::max(needed.h,textMinHeight_),std::min(page.height,6.0f),page.height);
    if(automatic&&textDraft_->textFormat.alignment==1)box.x+=(old.w-box.w)*.5f;
    if(automatic&&textDraft_->textFormat.alignment==2)box.x+=old.w-box.w;
    box.x=std::clamp(box.x,page.originX,std::max(page.originX,page.originX+page.width-box.w));
    box.y=std::clamp(box.y,page.originY,std::max(page.originY,page.originY+page.height-box.h));
    if(std::abs(old.w-box.w)>.02f||std::abs(old.h-box.h)>.02f||std::abs(old.x-box.x)>.02f||std::abs(old.y-box.y)>.02f){
        textDraft_->bounds=box;canvas_->Draft(textDraft_,textPage_);
    }
    textFormatBar_.Overflow(textEditor_.RequiredHeight()>textDraft_->bounds.h+.5f);
}
void Application::FinishText(bool apply,std::function<void()> after){
    if(!textEditor_.Active()||!textDraft_){if(after)after();return;}
    if(textEditor_.Composing())return;
    if(apply&&!textFormatBar_.CommitFields())return;
    auto value=*textDraft_;value.text=textEditor_.Text();value.fixedTextWidth=true;value.fixedTextBox=true;value.lumenText=true;
    const auto original=textOriginal_;const int p=textPage_;
    // The fitted view rectangle is committed only when content/style/geometry actually changes.
    textEditor_.End();textFormatBar_.End();canvas_->Draft({});canvas_->Focus();
    textDraft_.reset();textOriginal_.reset();
    finishText_->Visible(false);cancelText_->Visible(false);textBar_->Visible(false);editText_->Visible(true);
    deleteText_->Enabled(true);undo_->Enabled(info_.canUndo);redo_->Enabled(info_.canRedo);
    Select(page_,annotation_);canvas_->Selection(page_,annotations_,annotation_);
    if(!apply){status_->Text(L"已取消文字编辑，文档未更改");if(after)after();return;}
    defaultTextFormat_=value.textFormat;defaultFont_=value.fontSize;
    const bool empty=value.text.find_first_not_of(L" \t\n\r")==std::wstring::npos;
    if(empty&&!original){status_->Text(L"空文本未加入文档");if(after)after();return;}
    if(original&&value.text==original->text&&value.fontSize==original->fontSize&&value.opacity==original->opacity&&
        value.textFormat==original->textFormat&&!textGeometryChanged_){
        if(after)after();return;
    }
    Task(L"完成文字编辑",[p,value,original,empty](Engine& e,const Cancel&){
        if(empty&&original)e.document.DeleteAnnotation(p,original->id);
        else if(original)e.document.UpdateAnnotation(p,value);
        else e.document.AddTextAnnotation(p,value);
    },[this,p,after,original,empty]{
        annotation_=empty?-1:original?original->id:annotations_.empty()?-1:annotations_.back().id;
        Select(p,annotation_);canvas_->Selection(p,annotations_,annotation_);
        if(after)after();
    },{},[this,p,value,original](std::wstring error){
        BeginText(p,value);textOriginal_=original;textGeometryChanged_=true;
        status_->Text(L"未能完成，文字草稿已保留："+error);
    });
}
void Application::Backup(){
    if(busy_)return;CaptureDocument();SaveReferencePosition(reference_);
    for(const auto& doc:documents_){if(!doc->info.dirty||doc->recovery.empty()||doc->backupPending->exchange(true))continue;
        const auto path=doc->recovery;auto pending=doc->backupPending;auto post=window_.Dispatcher();auto alive=alive_;
        doc->worker->Submit([this,path,pending,post,alive](Engine& e){try{if(e.open&&e.document.Dirty())e.document.Snapshot(path);}catch(...){post.Post([this,alive]{if(alive->load())status_->Text(L"有文档自动备份失败，请及时保存各标签页。");});}pending->store(false);});
    }
}
void Application::Copy(int p,std::optional<Rect> selection){
    // 只读操作：不经过 Task，文档版本不变，页面瓦片、链接和文字选择都保留。
    if(!loaded_||busy_)return;auto post=window_.Dispatcher();auto alive=alive_;
    worker_->Submit([this,post,alive,p,selection](Engine& e){
        if(!e.open)return;
        try{auto text=e.document.Text(p,selection);
            post.Post([this,alive,text=std::move(text)]{if(!alive->load())return;
                try{Clipboard(static_cast<HWND>(window_.NativeHandle()),text);status_->Text(text.empty()?L"所选区域没有可复制的文字":L"文字已复制到剪贴板");}catch(const std::exception&ex){Fail(ErrorText(ex));}});
        }catch(const std::exception& ex){auto message=ErrorText(ex);post.Post([this,alive,message]{if(alive->load())Fail(message);});}
    });
}
void Application::CopySelection(const PdfCanvas::TextSelection& selection){
    if(!loaded_||busy_||selection.page<0)return;auto post=window_.Dispatcher();auto alive=alive_;
    worker_->Submit([this,post,alive,selection](Engine& e){
        if(!e.open)return;
        try{auto text=SelectedText(e.document,selection);
            post.Post([this,alive,text=std::move(text)]{if(!alive->load())return;
                try{Clipboard(static_cast<HWND>(window_.NativeHandle()),text);status_->Text(text.empty()?L"所选范围没有可复制的文字":L"已复制 "+std::to_wstring(text.size())+L" 个字符");}catch(const std::exception&ex){Fail(ErrorText(ex));}});
        }catch(const std::exception& ex){auto message=ErrorText(ex);post.Post([this,alive,message]{if(alive->load())Fail(message);});}
    });
}
void Application::HighlightSelection(const PdfCanvas::TextSelection& selection){
    if(!loaded_||busy_||selection.page<0)return;
    if(selection.spans.size()>1){
        // 跨页：每页各加一个高亮批注（同一任务，逐页可撤销）；未显示过的页由引擎按起止点换算。
        const auto spans=selection.spans;const auto style=toolStyles_[static_cast<size_t>(Tool::Highlight)];const float opacity=toolOpacities_[static_cast<size_t>(Tool::Highlight)];
        canvas_->ClearTextSelection();
        Task(L"高亮选中文字",[spans,style,opacity](Engine& e,const Cancel& cancel){
            int added=0;
            for(const auto& s:spans){
                CheckCancel(cancel);Point a=s.start,b=s.end;
                if(!e.document.ResolveSelection(s.page,a,b,s.fromStart,s.toEnd))continue;
                const auto quads=e.document.HighlightQuads(s.page,a,b);if(quads.empty())continue;
                float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
                for(const auto& q:quads)for(const auto& pt:{q.ul,q.ur,q.ll,q.lr}){x0=std::min(x0,pt.x);y0=std::min(y0,pt.y);x1=std::max(x1,pt.x);y1=std::max(y1,pt.y);}
                e.document.AddAnnotation(s.page,Tool::Highlight,{x0,y0,std::max(2.0f,x1-x0),std::max(2.0f,y1-y0)},{},{},{a,b},12,opacity,style,true);++added;
            }
            if(!added)throw std::runtime_error("No text selected. Hold Ctrl and drag for an area highlight.");
        },[this,count=spans.size()]{status_->Text(L"已高亮跨 "+std::to_wstring(count)+L" 页的选中文字  ·  Ctrl+Z 逐页撤销");});
        return;
    }
    if(selection.quads.empty())return;
    float x0=1e9f,y0=1e9f,x1=-1e9f,y1=-1e9f;
    for(const auto& q:selection.quads)for(const auto& pt:{q.ul,q.ur,q.ll,q.lr}){x0=std::min(x0,pt.x);y0=std::min(y0,pt.y);x1=std::max(x1,pt.x);y1=std::max(y1,pt.y);}
    canvas_->ClearTextSelection();
    Annotate(selection.page,Tool::Highlight,{x0,y0,std::max(2.0f,x1-x0),std::max(2.0f,y1-y0)},{selection.start,selection.end});
}
void Application::PushHistory(){
    if(!loaded_)return;
    back_.push_back(canvas_->CurrentView());if(back_.size()>50)back_.erase(back_.begin());
    forward_.clear();
}
void Application::Navigate(int direction){
    auto& from=direction<0?back_:forward_;auto& to=direction<0?forward_:back_;
    if(from.empty()){status_->Text(direction<0?L"没有可返回的位置":L"没有可前进的位置");return;}
    to.push_back(canvas_->CurrentView());
    auto state=from.back();from.pop_back();state.rotation=canvas_->ViewRotation();   // 返回 / 前进只换位置，不撤销视图旋转
    canvas_->RestoreView(state);Page(state.page,false);thumbs_->GoTo(state.page);
    status_->Text(direction<0?L"已返回上一位置 · Alt+→ 前进":L"已前进 · Alt+← 返回");
}
void Application::FollowLink(const Link& link){
    if(!loaded_)return;
    if(!link.External()){
        if(link.page<0||link.page>=static_cast<int>(info_.pages.size()))return;
        PushHistory();canvas_->GoToPoint(link.page,link.targetY);Page(link.page,false);thumbs_->GoTo(link.page);
        status_->Text(L"已跳转到第 "+std::to_wstring(link.page+1)+L" 页 · Alt+← 返回");return;
    }
    // 只打开网页与邮件地址；其它协议（file:、脚本等）可能启动本机程序，拒绝。
    std::wstring lower=link.uri;for(auto& ch:lower)ch=static_cast<wchar_t>(towlower(ch));
    const bool safe=lower.rfind(L"http://",0)==0||lower.rfind(L"https://",0)==0||lower.rfind(L"mailto:",0)==0;
    if(!safe){Alert(L"已阻止此链接",L"出于安全考虑，LumenPDF 只打开网页和邮件链接：\n"+link.uri);return;}
    const auto uri=link.uri;
    Confirm(L"打开外部链接？",uri,[this,uri](bool yes){
        if(!yes)return;
        if(reinterpret_cast<INT_PTR>(ShellExecuteW(static_cast<HWND>(window_.NativeHandle()),L"open",uri.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)Fail(L"系统没有找到可以打开此链接的程序。");
    },L"打开",L"取消");
}
void Application::ShowCanvasMenu(lg::Point point){
    if(!loaded_||busy_||textEditor_.Active())return;
    const auto selection=canvas_->Selected();const bool hasText=canvas_->HasTextSelection();
    Menu menu;
    menu.AddItem(L"复制",[this,selection]{CopySelection(selection);}).Shortcut(L"Ctrl+C").Glyph(glyph::kCopy).Disabled(!hasText);
    menu.AddItem(L"高亮选中文字",[this,selection]{HighlightSelection(selection);}).Glyph(ui::Marker).Disabled(!hasText);
    menu.AddItem(L"涂黑选中文字",[this,selection]{RedactSelection(selection);}).Glyph(ui::Rectangle).Disabled(!hasText);
    menu.AddItem(L"搜索选中文字",[this,selection]{
        auto post=window_.Dispatcher();auto alive=alive_;
        worker_->Submit([this,post,alive,selection](Engine& e){
            if(!e.open)return;std::wstring text;
            try{text=SelectedText(e.document,selection);}catch(...){return;}
            for(auto& ch:text)if(ch==L'\r'||ch==L'\n'||ch==L'\t')ch=L' ';
            while(!text.empty()&&text.back()==L' ')text.pop_back();
            if(text.size()>80)text.resize(80);
            post.Post([this,alive,text]{if(!alive->load()||text.empty())return;if(mode_!=0)Mode(0);search_->Text(text);Search();});
        });
    }).Glyph(glyph::kSearch).Disabled(!hasText);
    menu.AddSeparator();
    if(redacting_){
        menu.AddItem(L"应用涂黑并另存副本…",[this]{ShowRedactionDialog();}).Glyph(ui::Rectangle).Disabled(redactMarks_.empty());
        menu.AddItem(L"退出涂黑模式",[this]{ExitRedaction(false);}).Shortcut(L"Esc").Glyph(glyph::kClose);
        menu.AddSeparator();
    }
    menu.AddItem(L"复制本页文字",[this]{Copy(page_);}).Glyph(glyph::kCopy);
    if(aloud_.active)menu.AddItem(L"停止朗读",[this]{StopReading();}).Shortcut(L"Esc");
    else if(canvas_->HasTextSelection())menu.AddItem(L"朗读选中文字",[this]{ReadSelection();});
    else menu.AddItem(L"朗读本页",[this]{ReadAloud(false);}).Shortcut(L"Ctrl+Shift+V");
    menu.AddItem(L"返回上一位置",[this]{Navigate(-1);}).Shortcut(L"Alt+Left").Glyph(glyph::kArrowLeft).Disabled(back_.empty());
    menu.AddSeparator();
    menu.AddItem(L"适合页面",[this]{canvas_->FitPage();}).Shortcut(L"Ctrl+0").Glyph(ui::Fit);
    menu.AddItem(L"适合宽度",[this]{canvas_->FitWidth();}).Shortcut(L"Ctrl+2").Glyph(glyph::kMaximize);
    menu.AddItem(L"框选放大",[this]{ToggleZoomBox();}).Shortcut(L"Z").Glyph(glyph::kSearch);
    if(canvas_->CanZoomBack())menu.AddItem(L"返回框选前的缩放",[this]{ZoomBackKey();}).Shortcut(L"Shift+Z");
    menu.AddItem(L"放大镜",[this]{ToggleMagnifier();}).Shortcut(L"L").Checked(canvas_->MagnifierActive());
    menu.AddItem(L"向右旋转视图",[this]{RotateView(90);}).Shortcut(L"Ctrl+Shift+=").Glyph(glyph::kRefresh);
    menu.AddItem(L"向左旋转视图",[this]{RotateView(-90);}).Shortcut(L"Ctrl+Shift+-");
    if(canvas_->ViewRotation()){
        menu.AddItem(L"恢复视图方向",[this]{RotateView(0);});
        menu.AddItem(L"按此方向旋转页面（写入文件）",[this]{ApplyViewRotation();}).Disabled(busy_);
    }
    if(canvas_->HandTool())menu.AddItem(L"选择工具",[this]{SetHand(false);}).Shortcut(L"V").Glyph(ui::Cursor);
    else menu.AddItem(L"手型工具",[this]{SetHand(true);}).Shortcut(L"H").Glyph(ui::Hand);
    menu.AddSeparator();
    // 收起的界面块从这里也能找回（顶部操作栏隐藏后“更多”按钮也随之隐藏）。
    menu.AddItem(L"显示侧栏",[this]{if(sidebar_)sidebar_->Visible(!sidebar_->Visible());}).Checked(sidebar_&&sidebar_->Visible()).Shortcut(L"F4").Disabled(readingMode_);
    menu.AddItem(L"显示顶部操作栏",[this]{ToggleHeader();}).Checked(!settings_.headerHidden).Shortcut(L"F8");
    if(mode_==1)menu.AddItem(L"显示批注属性卡",[this]{ToggleProps();}).Checked(!settings_.propsHidden).Shortcut(L"Shift+F4");
    menu.AddSeparator();
    menu.AddItem(L"粘贴图片",[this]{PasteFromClipboard(PasteIntent::Annotation);}).Shortcut(L"Ctrl+V").Glyph(glyph::kImage).Disabled(!ClipboardHasContent());
    menu.AddItem(L"打印…",[this]{Print();}).Shortcut(L"Ctrl+P").Glyph(glyph::kPrint);
    menus_.Open(menu,point);
}
void Application::PrintExecute(){
    if(textEditor_.Active()){FinishText(true,[this]{PrintExecute();});return;}
    if(!loaded_||busy_||DialogActive())return;
    PrintSettings settings=printSettings_;std::wstring error;
    // 预览中选择的页码（每次打开预览按当前文档重新计算）；越界的页码丢弃。
    std::erase_if(settings.pages,[this](int p){return p<0||p>=static_cast<int>(info_.pages.size());});
    const bool landscape=ResolveLandscape(settings,info_.pages);
    HDC dc=nullptr;fs::path output;
    // 自动化测试：LPDF_PRINT_TO 指定输出文件，直接使用“Microsoft Print to PDF”，不弹对话框。
    wchar_t target[MAX_PATH]{};
    if(GetEnvironmentVariableW(L"LPDF_PRINT_TO",target,MAX_PATH)){
        output=target;dc=CreatePrinterDC(L"Microsoft Print to PDF",landscape);
        if(settings.pages.empty())for(int p=0;p<static_cast<int>(info_.pages.size());++p)settings.pages.push_back(p);
        if(!dc)error=L"未找到 Microsoft Print to PDF 打印机。";
    }else dc=ChoosePrinter(static_cast<HWND>(window_.NativeHandle()),static_cast<int>(info_.pages.size()),page_,settings,error,landscape);
    if(!dc){if(!error.empty())Fail(error);return;}
    printSettings_.printer=settings.printer;printSettings_.devMode=settings.devMode;   // 系统对话框里最终选的打印机与首选项，下次沿用
    if(PlanPrint(settings).empty()){DeleteDC(dc);Alert(L"没有可打印页面",L"页码范围与奇偶页过滤后没有页面。");return;}
    const std::wstring title=source_.empty()?name_->Text():source_.filename().wstring();
    if(!BeginPrintJob(dc,title,output)){DeleteDC(dc);Fail(L"打印机没有接受此任务。请检查打印机是否在线。");return;}
    auto post=window_.Dispatcher();auto alive=alive_;int total=0;for(const auto& sheet:PlanPrint(settings))for(int p:sheet)if(p>=0)++total;
    keepSearch_=true;
    auto release=[dc]{DeleteDC(dc);};
    Task(L"打印 "+std::to_wstring(total)+L" 页",[dc,settings,post,alive,this](Engine& e,const Cancel& c){
        PrintPages(e.document,dc,settings,c,[post,alive,this](int done,int all){
            post.Post([this,alive,done,all]{if(alive->load())status_->Text(L"正在打印 "+std::to_wstring(done)+L" / "+std::to_wstring(all)+L" 面…");});
        });
    },[this,release,total]{release();status_->Text(L"已发送 "+std::to_wstring(total)+L" 页到打印机");},{},
    [this,release](std::wstring message){release();Fail(L"打印未完成：" +message);},[this,release]{release();status_->Text(L"已取消打印，打印队列中不会留下未完成的文档");});
}
void Application::SavePosition(){
    if(!loaded_||source_.empty()||!canvas_)return;
    const auto state=canvas_->CurrentView();
    ReadingPosition position;position.path=source_;position.page=state.page;position.offset=state.offset;
    position.fit=static_cast<int>(state.fit);position.zoom=state.zoom;position.saved=UnixNow();
    positions_.Remember(std::move(position));
}
bool Application::RestorePosition(){
    const auto* saved=positions_.Find(source_);
    if(!saved||saved->page<0||saved->page>=static_cast<int>(info_.pages.size()))return false;
    PdfCanvas::ViewState state;state.page=saved->page;state.offset=saved->offset;state.fit=static_cast<PdfCanvas::Fit>(std::clamp(saved->fit,0,2));state.zoom=saved->zoom;
    if(state.page==0&&state.offset<1&&state.fit==PdfCanvas::Fit::Page)return false;
    canvas_->RestoreView(state);Page(state.page,false);thumbs_->GoTo(state.page);
    status_->Text(L"已回到上次阅读位置：第 "+std::to_wstring(state.page+1)+L" 页");
    return true;
}
void Application::AcceptExternal(const fs::path& path){
    if(!path.empty()&&settings_.externalNewWindow&&loaded_&&!(!source_.empty()&&RecentFiles::SamePath(path,source_))){
        if(LaunchNewWindow(path))return;
    }
    BringToFront(window_.NativeHandle());
    if(path.empty())return;
    if(loaded_&&!source_.empty()&&RecentFiles::SamePath(path,source_)){if(home_)Home(false);return;}
    OpenFiles({path});
}
bool Application::InPreview()const{return preview_&&loaded_&&source_.empty()&&name_->Text()==L"合并预览.pdf";}
void Application::ClosePreview(bool backToMerge){
    if(!InPreview()||!activeDocument_)return;const auto id=activeDocument_->id;
    Guard([this,id,backToMerge]{DropDocument(id);if(backToMerge){home_=false;Mode(3);}});
}
void Application::UpdateTitle(){
    const bool preview=InPreview();
    if(previewBar_){
        previewBar_->Visible(preview&&!home_&&mode_!=3);
        if(preview){
            std::wstring text=L"合并预览";
            if(previewFiles_)text+=L" · 来自 "+std::to_wstring(previewFiles_)+L" 个文件";
            text+=L" · "+std::to_wstring(info_.pages.size())+L" 页 · 临时文件，关闭前请保存";
            previewText_->Text(text);
        }
    }
    // 预览已另存或换成其它文档后，释放临时目录。
    if(!preview&&preview_&&!(loaded_&&source_.empty()&&name_->Text()==L"合并预览.pdf"))preview_.reset();
    std::wstring file=loaded_?name_->Text():std::wstring{};
    name_->Visible(loaded_);titleSep_->Visible(loaded_);
    dirtyMark_->Text(loaded_&&info_.dirty?L"● 未保存":L"");
    dirtyMark_->ToolTip(loaded_&&info_.dirty?L"有尚未保存的修改  ·  Ctrl+S 保存":L"");
    name_->ToolTip(source_.empty()?L"":source_.wstring());
    windowTitle_=file.empty()?std::wstring(L"LumenPDF"):file+(info_.dirty?L" · 未保存":L"")+L" — LumenPDF";
    window_.Title(windowTitle_);
    SyncDocumentTabs();
}
void Application::SidePanel(int index){
    sidePanel_=std::clamp(index,0,3);
    searchPanel_->Visible(sidePanel_==3);
    thumbs_->Visible(sidePanel_==0);
    const bool tree=sidePanel_==1&&!info_.outline.empty();
    outlineTree_->Visible(tree&&!outlineArranging_);outlineEdit_->Visible(tree&&outlineArranging_);outline_->Visible(sidePanel_==1&&!tree);
    outlineBar_->Visible(sidePanel_==1&&loaded_);
    annotationPanel_->Visible(sidePanel_==2);
    if(sidePanel_==0)thumbs_->GoTo(page_);
    if(sidePanel_==1)SyncOutline(page_);
    if(sidePanel_==2)RequestAnnotationList();
}
void Application::RebuildOutline(){
    // 平铺的（标题, 深度）序列 → 父节点数组；深度跳级时挂到最近的较浅节点上。
    std::vector<size_t> parents(info_.outline.size(),ui::VTree::kNone);std::vector<size_t> stack;
    for(size_t i=0;i<info_.outline.size();++i){
        const auto depth=static_cast<size_t>(std::max(0,info_.outline[i].depth));
        if(stack.size()>depth)stack.resize(depth);
        parents[i]=stack.empty()?ui::VTree::kNone:stack.back();
        stack.push_back(i);
    }
    outlineSync_=true;
    outlineTree_->SetFlatData(parents);
    // 条目不多时全部展开，否则只展开第一层。
    if(info_.outline.size()<=60)outlineTree_->ExpandAll();
    else for(size_t i=0;i<parents.size();++i)if(parents[i]==ui::VTree::kNone)outlineTree_->Expand(i);
    outlineSync_=false;
    outline_->ItemCount(0,false);outline_->EmptyHint(L"点下方 ＋ 在当前页添加书签");
    if(outlineEdit_->ItemCount()!=info_.outline.size())outlineEdit_->ItemCount(info_.outline.size(),false);else outlineEdit_->RefreshItems();
    if(sidePanel_==1)SidePanel(1);
}
void Application::SyncOutline(int page){
    if(sidePanel_!=1||info_.outline.empty()||!outlineTree_->Visible())return;
    // 当前页所在的章节：页码不超过当前页的最后一个目录项。
    size_t best=ui::VTree::kNone;
    for(size_t i=0;i<info_.outline.size();++i)if(info_.outline[i].page<=page&&(best==ui::VTree::kNone||info_.outline[i].page>=info_.outline[best].page))best=i;
    if(best==ui::VTree::kNone||outlineTree_->SelectedId()==best)return;
    outlineSync_=true;outlineTree_->SelectedId(best);outlineSync_=false;
}
void Application::RequestAnnotationList(){
    if(!loaded_||annotRowsLoading_)return;
    const auto gen=generation_->load();
    if(gen==annotRowsGeneration_)return;
    annotRowsLoading_=true;
    auto post=window_.Dispatcher();auto alive=alive_;const int pages=static_cast<int>(info_.pages.size());
    worker_->Submit([this,post,alive,gen,pages](Engine& e){
        std::vector<AnnotationRow> rows;
        try{
            if(e.open)for(int p=0;p<std::min(pages,5000);++p){
                if(!alive->load()||generation_->load()!=gen)break;
                for(auto& a:e.document.Annotations(p))if(a.type!=Tool::Select)rows.push_back({p,std::move(a)});
                if(rows.size()>=5000)break;
            }
        }catch(...){}
        post.Post([this,alive,gen,rows=std::move(rows)]()mutable{
            if(!alive->load())return;annotRowsLoading_=false;
            if(generation_->load()!=gen){if(sidePanel_==2)RequestAnnotationList();return;}
            allAnnotRows_=std::move(rows);annotRowsGeneration_=gen;FilterAnnotations();
        });
    },false);
}
void Application::SetTone(PageTone tone,bool save){
    tone_=tone;canvas_->Tone(tone);thumbs_->Tone(tone);if(reference_.canvas)reference_.canvas->Tone(tone);
    for(auto& reader:readers_)reader->canvas->Tone(tone);
    static const wchar_t* names[]={L"普通",L"护眼",L"夜间"};
    if(toneButton_){toneButton_->Text(std::wstring(L"页面：")+names[static_cast<int>(tone)]);toneButton_->Glyph(tone==PageTone::Night?glyph::kMoon:glyph::kSun);toneButton_->Kind(tone==PageTone::Normal?ButtonKind::Subtle:ButtonKind::Standard);}
    if(save){SaveSettings();status_->Text(std::wstring(L"页面配色：")+names[static_cast<int>(tone)]+L"（只影响显示，不修改文档）");}
}
void Application::ShowToneMenu(){
    Menu menu;
    menu.AddItem(L"普通",[this]{SetTone(PageTone::Normal);}).RadioGroup(L"tone").Checked(tone_==PageTone::Normal);
    menu.AddItem(L"护眼（米黄纸）",[this]{SetTone(PageTone::Sepia);}).RadioGroup(L"tone").Checked(tone_==PageTone::Sepia);
    menu.AddItem(L"夜间（深底浅字）",[this]{SetTone(PageTone::Night);}).RadioGroup(L"tone").Checked(tone_==PageTone::Night).Shortcut(L"Ctrl+Alt+N");
    menus_.Open(menu,*toneButton_);
}
void Application::ShowPageMenu(lg::Point point,int page){
    if(!loaded_||busy_)return;
    Menu menu;
    if(page<0){
        menu.AddItem(L"在末尾插入空白页",[this]{const int last=static_cast<int>(info_.pages.size())-1;Task(L"插入页面",[last](Engine&e,const Cancel&){e.document.InsertBlank(last);});}).Glyph(glyph::kAdd);
        menus_.Open(menu,point);return;
    }
    const auto pages=SelectedPages();const bool many=pages.size()>1;
    const std::wstring label=many?std::to_wstring(pages.size())+L" 页":L"第 "+std::to_wstring(page+1)+L" 页";
    menu.AddHeader(label);
    if(mode_!=0)menu.AddItem(L"在阅读视图中打开",[this,page]{Mode(0);Page(page,true);}).Glyph(glyph::kView);
    menu.AddItem(L"复制本页文字",[this,page]{Copy(page);}).Glyph(glyph::kCopy).Disabled(many);
    menu.AddSeparator();
    menu.AddItem(L"向右旋转 90°",[this,pages]{Task(L"旋转页面",[pages](Engine&e,const Cancel&){e.document.RotatePages(pages,90);});}).Glyph(glyph::kRefresh);
    menu.AddItem(L"在后面插入空白页",[this,page]{Task(L"插入页面",[page](Engine&e,const Cancel&){e.document.InsertBlank(page);});}).Glyph(glyph::kAdd);
    menu.AddItem(L"提取为新 PDF…",[this,pages]{auto path=Destination(L"提取页面.pdf");if(!path.empty())Task(L"提取页面",[pages,path](Engine&e,const Cancel&){e.document.Extract(pages,path);});}).Glyph(glyph::kDownload);
    menu.AddSeparator();
    menu.AddItem(L"删除"+label,[this,pages,label]{
        if(pages.size()>=info_.pages.size()){Alert(L"无法删除",L"文档至少需要保留一页。");return;}
        Confirm(L"删除"+label+L"？",L"保存前可以撤销。",[this,pages](bool yes){if(yes)Task(L"删除页面",[pages](Engine&e,const Cancel&){e.document.DeletePages(pages);});},L"删除",L"取消");
    }).Glyph(glyph::kDelete);
    menus_.Open(menu,point);
}
void Application::ShowDialog(lpdf::DialogSpec spec,float width){if(sheet_)sheet_->Open(std::move(spec),width);}
void Application::CloseDialog(){if(sheet_&&sheet_->IsOpen())sheet_->Dismiss(DialogResult::None);}
bool Application::DialogActive()const{return sheet_&&sheet_->IsOpen();}
void Application::Confirm(std::wstring_view title,std::wstring_view message,std::function<void(bool)> then,std::wstring_view ok,std::wstring_view cancel){
    DialogSpec d;d.title=title;d.message=message;d.size=DialogSize::Compact;
    d.primary={ok.empty()?L"确定":std::wstring(ok),{}};d.close={cancel.empty()?L"取消":std::wstring(cancel),{}};
    d.on_result=[then=std::move(then)](DialogResult r){if(then)then(r==DialogResult::Primary);};
    ShowDialog(std::move(d));
}
void Application::Alert(std::wstring_view title,std::wstring_view message){
    DialogSpec d;d.title=title;d.message=message;d.size=DialogSize::Compact;d.primary={L"好",{}};d.cancel_button=DialogCommand::Primary;
    ShowDialog(std::move(d));
}
void Application::Prompt(std::wstring_view title,std::wstring_view message,std::function<void(std::optional<std::wstring>)> then,std::wstring_view placeholder){
    auto box=std::make_shared<lg::Input*>(nullptr);
    DialogSpec d;d.title=title;d.message=message;d.size=DialogSize::Compact;
    d.content=[box,ph=std::wstring(placeholder)](Panel& p){*box=&p.Add<lg::Input>(ph,lg::InputSize::Medium);(*box)->FillCross(true);};
    d.primary={L"确定",{}};d.close={L"取消",{}};
    d.on_result=[box,then=std::move(then)](DialogResult r){if(!then)return;if(r==DialogResult::Primary&&*box)then(std::wstring((*box)->Text()));else then(std::nullopt);};
    ShowDialog(std::move(d));
}
bool Application::SystemDark()const{
    DWORD light=1,size=sizeof(light);
    if(RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&size)!=ERROR_SUCCESS)return false;
    return light==0;
}
// 浅色 / 深色：宿主 Scheme 决定所有玻璃控件的明暗与文字色，背景换成对应的流动网格渐变。
void Application::ApplyTheme(){
    dark_=settings_.theme==2||(settings_.theme==0&&SystemDark());
    window_.Root().Background(ui::BaseColor(dark_));
    glassHost_->Scheme(dark_?lg::Scheme::Dark:lg::Scheme::Light);
    ApplyBackdrop();
    textFormatBar_.Dark(dark_);
    if(canvas_)canvas_->Dark(dark_);if(reference_.canvas)reference_.canvas->Dark(dark_);if(thumbs_)thumbs_->Dark(dark_);
    for(auto& reader:readers_)ApplyReaderTheme(*reader);
    if(themeButton_){themeButton_->Glyph(dark_?glyph::kSun:glyph::kMoon);themeButton_->ToolTip(dark_?L"切换到浅色界面":L"切换到深色界面");}
    window_.Invalidate();
}
void Application::LoadSettings(){
    PWSTR local=nullptr;
    if(!smoke_&&SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local))){
        const fs::path root=fs::path(local)/L"LumenPDF";CoTaskMemFree(local);
        settingsFile_=root/L"settings.txt";settings_=LoadSettingsFile(settingsFile_);
        log::Init(settings_.logging?root/L"logs":fs::path{});
    }
    wchar_t forced[8]{};
    if(GetEnvironmentVariableW(L"LPDF_TONE",forced,8))settings_.tone=std::clamp(_wtoi(forced),0,2);
    if(GetEnvironmentVariableW(L"LPDF_LAYOUT",forced,8))settings_.layout=std::clamp(_wtoi(forced),0,2);
    if(GetEnvironmentVariableW(L"LPDF_DOCK_SIDE",forced,8))settings_.dockSide=std::clamp(_wtoi(forced),0,3);
    if(GetEnvironmentVariableW(L"LPDF_THEME",forced,8))settings_.theme=std::clamp(_wtoi(forced),0,2);
    // 截图 / 测试：LPDF_BACKGROUND = builtin:<id>、图片路径，或 saplings（动态树苗）。
    if(wchar_t background[1024]{};GetEnvironmentVariableW(L"LPDF_BACKGROUND",background,1024)>0)
        settings_.background=std::wstring_view(background)==L"saplings"?std::string{}:backgrounds::KeyOf(fs::path(background));
    // 旧版内置图标识（indigo / mist …）统一成新标识，选择器才能认出当前项。
    if(const auto* b=backgrounds::FindBuiltin(settings_.background))settings_.background=backgrounds::KeyOf(*b);
    ApplyTheme();
    SetTone(static_cast<PageTone>(settings_.tone),false);ApplyLayout(settings_.layout,false);
    SetSidebarWidth(static_cast<float>(settings_.sidebarWidth),false);SetPaged(settings_.paged,false);
    if(settings_.sidebarTab!=sidePanel_){const int tab=settings_.sidebarTab;sideTabs_->SelectedIndex(tab);SidePanel(tab);}
    SetDockSide(settings_.dockSide,false);
    canvas_->RightMouseNav(settings_.rightMouseNav);if(reference_.canvas)reference_.canvas->RightMouseNav(settings_.rightMouseNav);
}
void Application::SaveSettings(){
    settings_.tone=static_cast<int>(tone_);
    if(!SaveSettingsFile(settingsFile_,settings_)&&!settingsFile_.empty())log::Warn(L"设置保存失败");
}
void Application::ViewSwitch(Panel& parent,int bar){
    // 同一组三个按钮同时出现在阅读与页面工具栏：单页 / 双页阅读，网格进入“页面”视图（双击缩略图回到阅读）。
    auto& group=parent.Add<Row>();group.Spacing(2);
    const wchar_t* glyphs[]={kSinglePageIcon,kTwoPageIcon,kPageGridIcon};
    const wchar_t* names[]={L"单页阅读",L"双页阅读",L"页面网格"};
    for(int i=0;i<3;++i){
        auto& b=Btn(group,names[i],[this,i]{ChooseView(i);});
        b.Glyph(glyphs[i]).Text(L"").AccessibleName(names[i]);
        viewButtons_[bar][i]=&b;
    }
    SyncViewSwitch();
}
void Application::ChooseView(int view){
    if(view==2){if(mode_!=2)Mode(2);status_->Text(L"页面网格  ·  拖动缩略图重排，双击在阅读视图打开");return;}
    // 双页沿用上次选择的封面方式（设置里可改）；从网格切回时先恢复阅读视图并保持当前页。
    const int layout=view==0?0:(settings_.layout!=0?settings_.layout:lastSpread_);
    ApplyLayout(layout);
    if(mode_==2)Mode(0);
}
void Application::SyncViewSwitch(){
    const int active=mode_==2?2:settings_.layout==0?0:1;
    const wchar_t* tips[]={L"单页连续阅读  ·  Ctrl+Shift+D 切换单 / 双页",
        settings_.layout==2||(settings_.layout==0&&lastSpread_==2)?L"双页阅读  ·  Ctrl+Shift+D 切换单 / 双页":L"双页阅读（封面单独）  ·  Ctrl+Shift+D 切换单 / 双页",
        L"页面网格：查看全部页面，拖动重排，双击打开"};
    for(auto& bar:viewButtons_)for(int i=0;i<3;++i)if(bar[i]){bar[i]->Kind(i==active?ButtonKind::Standard:ButtonKind::Subtle);bar[i]->ToolTip(tips[i]);}
}
void Application::ApplyLayout(int layout,bool save){
    settings_.layout=std::clamp(layout,0,2);if(settings_.layout!=0)lastSpread_=settings_.layout;
    canvas_->Spread(settings_.layout!=0,settings_.layout==1);
    SyncViewSwitch();
    if(save){SaveSettings();status_->Text(settings_.layout==0?L"单页连续阅读":settings_.layout==1?L"双页阅读（封面单独）  ·  Ctrl+Shift+D 切换":L"双页阅读  ·  Ctrl+Shift+D 切换");}
}
void Application::ShowMoreMenu(){
    Menu menu;const bool doc=loaded_&&!busy_;
    menu.AddItem(L"新窗口",[this]{if(!LaunchNewWindow())Fail(L"无法启动新窗口。");}).Glyph(glyph::kAdd).Shortcut(L"Ctrl+Shift+W");
    menu.AddItem(L"在新窗口中打开…",[this]{auto files=Pick(false,AllFilter);if(!files.empty()&&!LaunchNewWindow(files[0]))Fail(L"无法启动新窗口。");}).Glyph(glyph::kFolderOpen);
    menu.AddItem(L"下一个文档标签",[this]{CycleDocument(1);}).Glyph(glyph::kMore).Shortcut(L"Ctrl+Tab");
    menu.AddSeparator();
    menu.AddHeader(L"视图");
    menu.AddItem(L"全屏",[this]{FullScreen();}).Checked(fullScreen_).Shortcut(L"F11");
    menu.AddItem(L"阅读模式（隐藏工具栏）",[this]{ReadingMode();}).Checked(readingMode_).Shortcut(L"Ctrl+H").Disabled(!doc);
    menu.AddItem(L"侧栏",[this]{if(sidebar_)sidebar_->Visible(!sidebar_->Visible());}).Checked(sidebar_&&sidebar_->Visible()).Shortcut(L"F4").Disabled(!doc||home_||readingMode_);
    menu.AddItem(L"顶部操作栏",[this]{ToggleHeader();}).Checked(!settings_.headerHidden).Shortcut(L"F8");
    menu.AddItem(L"批注属性卡",[this]{ToggleProps();}).Checked(!settings_.propsHidden).Shortcut(L"Shift+F4");
    menu.AddItem(L"演示（全屏逐页）",[this]{Present(true);}).Shortcut(L"F5").Disabled(!doc||home_||mode_==3);
    menu.AddItem(L"框选放大",[this]{ToggleZoomBox();}).Shortcut(L"Z").Disabled(!doc||home_||mode_==3);
    menu.AddItem(L"放大镜",[this]{ToggleMagnifier();}).Shortcut(L"L").Checked(canvas_->MagnifierActive()).Disabled(!doc||home_||mode_==3);
    menu.AddItem(L"界面背景…",[this]{ShowBackgroundPicker();}).Glyph(glyph::kImage);
    menu.AddHeader(L"朗读");
    if(!aloud_.active){
        menu.AddItem(L"朗读本页",[this]{ReadAloud(false);}).Shortcut(L"Ctrl+Shift+V").Disabled(!doc||home_||mode_==3);
        menu.AddItem(L"从本页朗读到文末",[this]{ReadAloud(true);}).Shortcut(L"Ctrl+Shift+B").Disabled(!doc||home_||mode_==3);
    }else{
        menu.AddItem(speech_&&speech_->Paused()?L"继续朗读":L"暂停朗读",[this]{ReadPause();}).Shortcut(L"Ctrl+Shift+C");
        menu.AddItem(L"停止朗读",[this]{StopReading();}).Shortcut(L"Ctrl+Shift+E");
    }
    menu.AddItem(L"朗读控制与设置（语速、声音）…",[this]{window_.SetTimeout(.05f,[this]{ShowReadMenu();});}).Disabled(!doc);
    menu.AddItem(canvas_->ViewRotation()?L"旋转视图（当前 "+std::to_wstring(canvas_->ViewRotation())+L"°，再转 90°）":std::wstring(L"旋转视图 90°（不改文件）"),[this]{RotateView(90);}).Shortcut(L"Ctrl+Shift+=").Disabled(!doc||home_||mode_==3);
    if(canvas_->ViewRotation())menu.AddItem(L"恢复视图方向",[this]{RotateView(0);});
    menu.AddItem(L"翻页模式（整页翻动）",[this]{SetPaged(!settings_.paged);}).Checked(settings_.paged);
    menu.AddItem(L"自动滚动（Esc 停止）",[this]{autoScroll_=!autoScroll_;if(autoScroll_){status_->Text(L"自动滚动中，Esc 停止");autoScrollFrame_=window_.OnFrame([this](float dt){if(!autoScroll_||!loaded_)return false;if(!busy_&&!home_&&mode_==0&&!DialogActive())canvas_->AutoScroll(std::min(dt,.1f)*35);return true;});}}).Checked(autoScroll_).Disabled(!doc);
    menu.AddItem(L"隐藏全部批注",[this]{if(textEditor_.Active()){FinishText(true);return;}const bool hide=!canvas_->AnnotationsHidden();ChooseTool(Tool::Select);canvas_->HideAnnotations(hide);thumbs_->HideAnnotations(hide);canvas_->Selection(page_,hide?std::vector<Annotation>{}:annotations_);status_->Text(hide?L"批注已隐藏（只影响显示，不改变保存或打印设置）":L"批注已显示");}).Checked(canvas_->AnnotationsHidden()).Disabled(!doc);
    menu.AddSeparator();
    menu.AddHeader(L"文档工具");
    menu.AddItem(L"压缩 PDF(&C)…",[this]{ShowCompressDialog();}).Glyph(ui::Compress).Disabled(!doc);
    menu.AddItem(L"拆分 PDF(&S)…",[this]{ShowSplitDialog();}).Glyph(ui::Split).Disabled(!doc);
    menu.AddItem(L"页眉页脚、页码与水印(&H)…",[this]{ShowDecorateDialog();}).Glyph(ui::Watermark).Disabled(!doc);
    menu.AddItem(L"重置表单(&R)…",[this]{ResetFormFields();}).Glyph(glyph::kRefresh).Disabled(!doc||!info_.hasForm);
    menu.AddItem(L"高亮表单字段",[this]{canvas_->HighlightFields(!canvas_->HighlightFields());status_->Text(canvas_->HighlightFields()?L"已显示表单字段高亮":L"已隐藏表单字段高亮（字段仍可单击填写）");}).Checked(canvas_->HighlightFields()).Disabled(!doc||!info_.hasForm);
    if(redacting_){
        menu.AddItem(L"应用涂黑并另存副本（"+std::to_wstring(redactMarks_.size())+L" 处）…",[this]{ShowRedactionDialog();}).Glyph(ui::Rectangle).Disabled(redactMarks_.empty());
        menu.AddItem(L"涂黑全部搜索结果",[this]{RedactSearchHits();}).Glyph(glyph::kSearch).Disabled(hits_.empty());
        menu.AddItem(L"退出涂黑模式",[this]{ExitRedaction(false);}).Glyph(glyph::kClose);
    }else{
        menu.AddItem(redactMarks_.empty()?L"涂黑（永久删除内容）(&D)…":L"继续涂黑（"+std::to_wstring(redactMarks_.size())+L" 处标记）",[this]{EnterRedaction();}).Glyph(ui::Rectangle).Disabled(!doc);
        menu.AddItem(L"从剪贴板新建 PDF",[this]{PasteFromClipboard(PasteIntent::NewDocument);}).Shortcut(L"Ctrl+V").Glyph(glyph::kImage);
        if(!hits_.empty())menu.AddItem(L"涂黑全部搜索结果（"+std::to_wstring(hits_.size())+L" 处）",[this]{RedactSearchHits();}).Glyph(glyph::kSearch).Disabled(!doc);
    }
    menu.AddItem(L"编辑书签(&B)…",[this]{Mode(0);sideTabs_->SelectedIndex(1);SidePanel(1);if(info_.outline.empty())AddBookmark();}).Glyph(glyph::kBookmark).Disabled(!doc);
    menu.AddSeparator();
    menu.AddHeader(L"导出");
    menu.AddItem(L"加密或去除密码…",[this]{ShowSecurityDialog();}).Glyph(glyph::kLock).Disabled(!doc);
    menu.AddItem(L"导出页面为 PNG 图片…",[this]{ExportImages();}).Glyph(glyph::kImage).Disabled(!doc);
    menu.AddItem(L"导出全文为 TXT…",[this]{ExportText();}).Glyph(glyph::kDownload).Disabled(!doc);
    menu.AddItem(L"恢复到上次保存…",[this]{if(source_.empty())return;Confirm(L"恢复到上次保存？",L"将放弃当前未保存的修改；原文件不会更改。",[this](bool yes){if(!yes)return;const auto path=source_;Task(L"恢复文件",[path,identity=CacheIdentitySink()](Engine& e,const Cancel& c){BindCache(e,path,[&]{const auto converted=e.converter.Convert(path,{},c);e.document.Reload(converted.pdf);e.open=true;});identity(e.cacheIdentity);},[this]{StampSource();Page(0,true);});},L"恢复",L"取消");}).Disabled(!doc||source_.empty());
    menu.AddItem(L"打印预览…",[this]{PrintOptions();}).Disabled(!doc);
    menu.AddItem(L"文档属性",[this]{DocumentProperties();}).Glyph(glyph::kInfo).Disabled(!loaded_);
    menu.AddSeparator();
    menu.AddItem(L"侧栏宽度…",[this]{TextDialog(L"侧栏宽度",L"输入 180–600 像素。也可以直接拖动侧栏右边缘。",std::to_wstring(settings_.sidebarWidth),L"应用",[this](std::wstring value){int width=_wtoi(value.c_str());if(width<180||width>600){Fail(L"宽度必须是 180–600。");return;}SetSidebarWidth(static_cast<float>(width),true);});});
    menu.AddHeader(L"系统");
    const bool isDefault=IsDefaultPdfHandler();
    menu.AddItem(isDefault?L"已是默认 PDF 阅读器":L"设为默认 PDF 阅读器…",[this]{MakeDefault();}).Glyph(glyph::kPin).Checked(isDefault);
    menu.AddItem(L"资源管理器右键“使用 LumenPDF 合并”",[this]{ToggleMergeMenu();}).Glyph(ui::Merge).Checked(MergeMenuRegistered());
    menu.AddSeparator();
    menu.AddItem(L"设置…",[this]{ShowSettings();}).Glyph(glyph::kSettings).Shortcut(L"Ctrl+,");
    menu.AddItem(UpdateMenuLabel(),[this]{window_.SetTimeout(.05f,[this]{CheckForUpdates(true);});}).Glyph(glyph::kDownload);
    menu.AddItem(L"关于 LumenPDF",[this]{window_.SetTimeout(.05f,[this]{ShowAbout();});}).Glyph(glyph::kInfo);
    menu.AddItem(L"打开日志文件夹",[this]{const auto f=log::Folder();if(f.empty()){status_->Text(L"日志已关闭（可在设置中开启）");return;}ShellExecuteW(nullptr,L"open",f.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}).Glyph(glyph::kFolder);
    menus_.Open(menu,*moreButton_);
}
void Application::ShowSettings(){
    if(DialogActive())return;
    struct Controls{ui::Choice* tone{};ui::Choice* layout{};ui::Choice* fit{};ui::Check* restore{};ui::Choice* external{};ui::Choice* dpi{};ui::Check* logging{};ui::Check* mergeMenu{};ui::Check* paged{};ui::Check* autoReload{};ui::Check* autoUpdate{};ui::Check* rightNav{};};
    auto c=std::make_shared<Controls>();
    DialogSpec dialog;dialog.title=L"设置";dialog.message=L"偏好保存在本机，立即生效。";dialog.size=DialogSize::Standard;
    const int dpis[]={96,150,200,300};
    dialog.content=[this,c,dpis](Panel& panel){
        auto row=[&](const wchar_t* label)->Row&{auto& r=panel.Add<Row>();r.Spacing(12);r.AlignCross(CrossAlign::Center);auto& l=r.Add<ui::TextLabel>(label,TextRole::Caption);Width(l,120);return r;};
        c->tone=&row(L"页面配色").Add<ui::Choice>().AddItems({L"普通",L"护眼（米黄纸）",L"夜间（深底浅字）"}).SelectedIndex(static_cast<int>(tone_)).AccessibleName(L"页面配色");c->tone->Grow();
        c->layout=&row(L"阅读布局").Add<ui::Choice>().AddItems({L"单页连续",L"双页（封面单独）",L"双页"}).SelectedIndex(settings_.layout).AccessibleName(L"阅读布局");c->layout->Grow();
        c->fit=&row(L"首次打开").Add<ui::Choice>().AddItems({L"适合页面",L"适合宽度"}).SelectedIndex(settings_.defaultFit).AccessibleName(L"首次打开的缩放");c->fit->Grow();
        c->external=&row(L"双击 PDF 时").Add<ui::Choice>().AddItems({L"同一窗口的新标签页",L"总是打开新窗口"}).SelectedIndex(settings_.externalNewWindow?1:0).AccessibleName(L"双击 PDF 时");c->external->Grow();
        ptrdiff_t dpiIndex=1;for(ptrdiff_t i=0;i<4;++i)if(dpis[i]==settings_.exportDpi)dpiIndex=i;
        c->dpi=&row(L"图片导出").Add<ui::Choice>().AddItems({L"96 DPI（屏幕）",L"150 DPI（默认）",L"200 DPI",L"300 DPI（打印）"}).SelectedIndex(dpiIndex).AccessibleName(L"图片导出分辨率");c->dpi->Grow();
        auto& backdrop=row(L"界面背景");
        auto& changeBackdrop=backdrop.Add<ui::PdfButton>(backgrounds::DisplayName(settings_.background)+L" · 更换…",ButtonKind::Standard);
        changeBackdrop.Glyph(glyph::kImage).Height(34);
        changeBackdrop.OnClick([this]{CloseDialog();window_.Dispatcher().Post([this]{ShowBackgroundPicker();});});
        auto& system=row(L"系统集成");
        const bool isDefault=!smoke_&&IsDefaultPdfHandler();
        auto& makeDefault=system.Add<ui::PdfButton>(isDefault?L"已是默认 PDF 阅读器":L"设为默认 PDF 阅读器…",isDefault?ButtonKind::Subtle:ButtonKind::Standard);
        makeDefault.Glyph(glyph::kPin).Height(34);makeDefault.Enabled(!isDefault);
        makeDefault.OnClick([this]{CloseDialog();window_.Dispatcher().Post([this]{MakeDefault();});});
        c->mergeMenu=&panel.Add<ui::Check>(L"在资源管理器右键菜单中显示“使用 LumenPDF 合并”");c->mergeMenu->Checked(!smoke_&&MergeMenuRegistered());
        c->restore=&panel.Add<ui::Check>(L"重新打开文件时回到上次阅读的位置");c->restore->Checked(settings_.restorePosition);
        c->paged=&panel.Add<ui::Check>(L"翻页模式：一次显示一页，滚动到页边时整页翻过");c->paged->Checked(settings_.paged);
        c->autoReload=&panel.Add<ui::Check>(L"文件被其它程序修改后自动重新载入（有未保存修改时仍会询问）");c->autoReload->Checked(settings_.autoReload);
        c->rightNav=&panel.Add<ui::Check>(L"单手操作：右键拖动平移页面，按住右键滚动滚轮缩放（右键原地单击仍弹出菜单）");c->rightNav->Checked(settings_.rightMouseNav);
        c->logging=&panel.Add<ui::Check>(L"记录运行日志（不含文档内容与口令）");c->logging->Checked(settings_.logging);
        c->autoUpdate=&panel.Add<ui::Check>(L"自动检查更新（每天最多一次，只获取版本信息，不上传任何数据）");c->autoUpdate->Checked(settings_.autoUpdate);
        auto& shortcuts=panel.Add<ui::TextLabel>(L"快捷键（沿用 Acrobat）：按住空格拖动平移、空格+滚轮缩放 · H 手型 / V 选择 · Ctrl+O 打开 · Ctrl+S 保存 · Ctrl+F 查找 · Ctrl+Shift+N 跳页 · Ctrl+D 文档属性 · Ctrl+P 打印 · F4 侧栏 · F8 顶部操作栏 · Shift+F4 属性卡 · Ctrl+H 阅读模式 · Ctrl+Alt+N 夜间 · Ctrl+Shift+D 双页 · Ctrl+Shift+W 新窗口 · Ctrl+Tab 切换标签 · Ctrl+W 关闭标签 · Alt+←/→ 返回/前进 · F5 演示 · 双击选词 / 三击选段",TextRole::Caption);
        shortcuts.Secondary(true).Wrap(true);
    };
    dialog.primary={L"保存",{}};dialog.close={L"取消",{}};
    dialog.on_result=[this,c,dpis](DialogResult result){
        if(result!=DialogResult::Primary)return;
        settings_.defaultFit=static_cast<int>(std::max<ptrdiff_t>(0,c->fit->SelectedIndex()));
        settings_.restorePosition=c->restore->Checked();
        settings_.autoReload=c->autoReload->Checked();
        settings_.autoUpdate=c->autoUpdate->Checked();
        settings_.rightMouseNav=c->rightNav->Checked();canvas_->RightMouseNav(settings_.rightMouseNav);if(reference_.canvas)reference_.canvas->RightMouseNav(settings_.rightMouseNav);
        for(auto& reader:readers_)reader->canvas->RightMouseNav(settings_.rightMouseNav);
        SetPaged(c->paged->Checked(),false);
        settings_.externalNewWindow=c->external->SelectedIndex()==1;
        settings_.exportDpi=dpis[std::clamp<ptrdiff_t>(c->dpi->SelectedIndex(),0,3)];
        if(!smoke_&&c->mergeMenu->Checked()!=MergeMenuRegistered()){
            if(c->mergeMenu->Checked()){const auto error=RegisterMergeMenu(ExecutablePath());if(!error.empty())Fail(error);}else UnregisterMergeMenu();
        }
        const bool logging=c->logging->Checked();
        if(logging!=settings_.logging){
            settings_.logging=logging;
            if(!settingsFile_.empty())log::Init(logging?settingsFile_.parent_path()/L"logs":fs::path{});
            if(logging)log::Info(L"日志已开启");
        }
        SetTone(static_cast<PageTone>(std::clamp<ptrdiff_t>(c->tone->SelectedIndex(),0,2)),false);
        ApplyLayout(static_cast<int>(std::clamp<ptrdiff_t>(c->layout->SelectedIndex(),0,2)),false);
        SaveSettings();status_->Text(settingsFile_.empty()?L"设置已应用（测试模式不保存）":L"设置已保存");
    };
    ShowDialog(std::move(dialog));
}
void Application::ShowSecurityDialog(){
    if(textEditor_.Active()){FinishText(true,[this]{ShowSecurityDialog();});return;}
    if(!loaded_||busy_||DialogActive())return;
    struct Controls{ui::Choice* mode{};lg::Input* user{};lg::Input* confirm{};lg::Input* owner{};ui::Check* print{};ui::Check* copy{};ui::Check* modify{};ui::Check* annotate{};};
    auto c=std::make_shared<Controls>();
    DialogSpec dialog;dialog.title=L"加密或去除密码";
    dialog.message=info_.encrypted?L"当前文件已加密。可另存为不需要密码的副本，或换一个新密码。原文件不会被修改。":L"另存一份带密码（AES-256）的副本。原文件与当前编辑不受影响。";
    dialog.size=DialogSize::Standard;dialog.default_button=DialogCommand::None;
    dialog.content=[this,c](Panel& panel){
        c->mode=&panel.Add<ui::Choice>().AddItems({L"设置打开密码",L"仅限制权限（无需密码即可打开）",L"去除所有密码与限制"}).SelectedIndex(info_.encrypted?2:0).AccessibleName(L"加密方式");
        c->user=&panel.Add<lg::Input>(L"打开密码",lg::InputSize::Small);c->user->Password(true);c->user->AccessibleName(L"打开密码");
        c->confirm=&panel.Add<lg::Input>(L"再次输入打开密码",lg::InputSize::Small);c->confirm->Password(true);c->confirm->AccessibleName(L"确认打开密码");
        c->owner=&panel.Add<lg::Input>(L"权限密码（可选；留空则自动生成随机密码）",lg::InputSize::Small);c->owner->Password(true);c->owner->AccessibleName(L"权限密码");
        auto& perms=panel.Add<Row>();perms.Spacing(24);
        auto& permsLeft=perms.Add<Column>();permsLeft.Spacing(8);permsLeft.Grow();
        auto& permsRight=perms.Add<Column>();permsRight.Spacing(8);permsRight.Grow();
        c->print=&permsLeft.Add<ui::Check>(L"允许打印");c->print->Checked(true);
        c->copy=&permsLeft.Add<ui::Check>(L"允许复制文字");c->copy->Checked(true);
        c->modify=&permsRight.Add<ui::Check>(L"允许修改与整理页面");c->modify->Checked(true);
        c->annotate=&permsRight.Add<ui::Check>(L"允许批注与填写表单");c->annotate->Checked(true);
        panel.Add<ui::TextLabel>(L"提示：权限限制依赖阅读器自觉遵守，只有“打开密码”能真正阻止他人查看内容。请妥善保管密码，遗失后无法找回。",TextRole::Caption).Secondary(true).Wrap(true);
        auto sync=[c](ptrdiff_t,ptrdiff_t now){
            const bool open=now==0,none=now==2;
            c->user->Visible(open);c->confirm->Visible(open);c->owner->Visible(!none);
            for(auto* box:{c->print,c->copy,c->modify,c->annotate})box->Visible(!none);
        };
        c->mode->OnSelectionChanged(sync);sync(-1,c->mode->SelectedIndex());
    };
    dialog.primary={L"另存副本…",{}};dialog.close={L"取消",{}};
    dialog.on_result=[this,c](DialogResult result){
        if(result!=DialogResult::Primary)return;
        const auto mode=c->mode->SelectedIndex();
        Security sec;
        if(mode!=2){
            sec.ownerPassword=c->owner->Text();
            sec.allowPrint=c->print->Checked();sec.allowCopy=c->copy->Checked();sec.allowModify=c->modify->Checked();sec.allowAnnotate=c->annotate->Checked();
        }
        if(mode==0){
            sec.userPassword=c->user->Text();
            if(sec.userPassword.empty()){Alert(L"未设置密码",L"请输入打开密码，或选择“仅限制权限”。");return;}
            if(sec.userPassword!=c->confirm->Text()){Alert(L"两次输入的密码不一致",L"请重新输入。文件未保存。");return;}
            if(!sec.ownerPassword.empty()&&sec.ownerPassword==sec.userPassword){Alert(L"密码相同",L"权限密码应与打开密码不同，否则任何能打开文件的人都拥有全部权限。");return;}
        }
        if(mode==1&&sec.allowPrint&&sec.allowCopy&&sec.allowModify&&sec.allowAnnotate){Alert(L"没有限制任何权限",L"请至少取消一项权限，或选择其它方式。");return;}
        const auto stem=source_.empty()?std::wstring(L"文档"):source_.stem().wstring();
        auto path=Destination(stem+(mode==2?L"_无密码.pdf":L"_加密.pdf"));
        if(path.empty())return;
        if(!source_.empty()&&RecentFiles::SamePath(path,source_)&&info_.dirty){Alert(L"请先保存",L"要覆盖当前文件，请先保存修改或选择其它文件名。");return;}
        log::Info(mode==2?L"导出无密码副本":L"导出加密副本");
        Task(mode==2?L"去除密码":L"加密导出",[path,sec](Engine& e,const Cancel& cancel){e.document.ExportSecured(path,sec,cancel);},
            [this,path,mode]{status_->Text((mode==2?L"已另存无密码副本：":L"已另存加密副本：")+path.filename().wstring());},
            {},[this](std::wstring error){log::Error(L"加密导出失败："+error);Fail(L"未能导出，目标文件保持不变。\n"+error);});
    };
    ShowDialog(std::move(dialog));
}
void Application::ExportImages(){
    if(textEditor_.Active()){FinishText(true,[this]{ExportImages();});return;}
    if(!loaded_||busy_)return;
    auto pages=mode_==2?SelectedPages():std::vector<int>{};
    const bool selection=pages.size()>1||mode_==2;
    std::wstring label=selection?L"选中的 "+std::to_wstring(pages.size())+L" 页":L"全部 "+std::to_wstring(info_.pages.size())+L" 页";
    if(!selection){pages.resize(info_.pages.size());std::iota(pages.begin(),pages.end(),0);}
    // 选择文件夹：用保存对话框取“第一张图”的路径，文件夹与文件名前缀由它决定。
    const auto stem=source_.empty()?std::wstring(L"页面"):source_.stem().wstring();
    wchar_t buffer[32768]{};wcsncpy_s(buffer,(stem+L"-1.png").c_str(),_TRUNCATE);
    OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=static_cast<HWND>(window_.NativeHandle());
    ofn.lpstrFilter=L"PNG 图片\0*.png\0";ofn.lpstrFile=buffer;ofn.nMaxFile=32768;ofn.lpstrDefExt=L"png";
    const std::wstring title=L"导出"+label+L"为 PNG（"+std::to_wstring(settings_.exportDpi)+L" DPI）";ofn.lpstrTitle=title.c_str();
    ofn.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST;
    if(!GetSaveFileNameW(&ofn))return;
    const fs::path chosen=buffer;const auto folder=chosen.parent_path();
    std::wstring prefix=chosen.stem().wstring();
    if(const auto dash=prefix.find_last_of(L'-');dash!=std::wstring::npos&&dash+1<prefix.size()&&std::all_of(prefix.begin()+static_cast<ptrdiff_t>(dash)+1,prefix.end(),iswdigit))prefix.resize(dash);
    if(prefix.empty())prefix=L"页面";
    const float dpi=static_cast<float>(settings_.exportDpi);
    auto count=std::make_shared<size_t>(0);
    log::Info(L"导出 PNG："+std::to_wstring(pages.size())+L" 页");
    Task(L"导出图片",[pages,folder,prefix,dpi,count](Engine& e,const Cancel& cancel){*count=e.document.ExportImages(pages,folder,prefix,dpi,cancel).size();},
        [this,folder,count]{
            status_->Text(L"已导出 "+std::to_wstring(*count)+L" 张图片到 "+folder.wstring());
        },{},[this](std::wstring error){log::Error(L"导出图片失败："+error);Fail(error);});
}
void Application::ExportText(){
    if(textEditor_.Active()){FinishText(true,[this]{ExportText();});return;}
    if(!loaded_||busy_)return;
    const auto stem=source_.empty()?std::wstring(L"文档"):source_.stem().wstring();
    wchar_t buffer[32768]{};wcsncpy_s(buffer,(stem+L".txt").c_str(),_TRUNCATE);
    OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=static_cast<HWND>(window_.NativeHandle());
    ofn.lpstrFilter=L"文本文件\0*.txt\0";ofn.lpstrFile=buffer;ofn.nMaxFile=32768;ofn.lpstrDefExt=L"txt";ofn.Flags=OFN_EXPLORER|OFN_OVERWRITEPROMPT|OFN_NOCHANGEDIR;
    if(!GetSaveFileNameW(&ofn))return;
    const fs::path path=buffer;
    Task(L"导出文本",[path](Engine& e,const Cancel& cancel){e.document.ExportText(path,cancel);},
        [this,path]{status_->Text(L"已导出文本："+path.filename().wstring());},{},[this](std::wstring error){log::Error(L"导出文本失败："+error);Fail(error);});
}
void Application::DocumentProperties(){
    if(!loaded_||busy_)return;auto metadata=std::make_shared<DocumentMetadata>();keepSearch_=true;
    Task(L"读取文档属性",[metadata](Engine& e,const Cancel&){*metadata=e.document.Metadata();},[this,metadata]{
        struct Controls{lg::TextBox *title{},*author{},*subject{},*keywords{};};auto c=std::make_shared<Controls>();DialogSpec d;d.title=L"文档属性";
        d.message=(source_.empty()?name_->Text():source_.wstring())+L"\n"+metadata->format+L" · "+std::to_wstring(info_.pages.size())+L" 页"+(info_.encrypted?L" · 加密":L"");
        std::error_code error;if(!source_.empty()){const auto bytes=fs::file_size(source_,error);if(!error)d.message+=L" · "+std::to_wstring(bytes/1024)+L" KiB";}
        if(!info_.pages.empty()){const auto& page=info_.pages.front();d.message+=L"\n首页："+std::to_wstring(static_cast<int>(page.width))+L" × "+std::to_wstring(static_cast<int>(page.height))+L" pt";}
        d.message+=L" · "+std::to_wstring(info_.outline.size())+L" 个书签"+(info_.dirty?L" · 有未保存修改":L"");
        d.content=[c,metadata](Panel& p){auto field=[&](const wchar_t* label,const std::wstring& text){p.Add<ui::TextLabel>(label,TextRole::Caption);return &p.Add<lg::Input>(L"",lg::InputSize::Small).Text(text);};c->title=field(L"标题",metadata->title);c->author=field(L"作者",metadata->author);c->subject=field(L"主题",metadata->subject);c->keywords=field(L"关键词",metadata->keywords);
            p.Add<ui::TextLabel>(L"创建程序："+metadata->creator+L"\nPDF 生成器："+metadata->producer+L"\n创建日期（PDF 原始格式）："+metadata->created+L"\n修改日期："+metadata->modified,TextRole::Caption).Wrap(true);
            p.Add<ui::TextLabel>(L"编辑修改 PDF 信息字典；不执行隐私清理，XMP 等隐藏元数据可能仍保留。",TextRole::Caption).Wrap(true);
        };d.primary={L"应用",{}};d.close={L"关闭",{}};d.on_result=[this,c,metadata](DialogResult result){if(result!=DialogResult::Primary)return;auto m=*metadata;m.title=c->title->Text();m.author=c->author->Text();m.subject=c->subject->Text();m.keywords=c->keywords->Text();window_.Dispatcher().Post([this,m]{Task(L"修改属性",[m](Engine& e,const Cancel&){e.document.SetMetadata(m);});});};ShowDialog(std::move(d));
    });
}
void Application::EditPageLabels(){
    if(!loaded_||busy_)return;struct Controls{lg::TextBox *prefix{},*start{};ui::Choice* style{};};auto c=std::make_shared<Controls>();const int page=page_;
    DialogSpec d;d.title=L"页码标签";d.message=L"从当前物理页 "+std::to_wstring(page+1)+L" 起设定标签，直到下一个已有标签区段。标签不改变页面上印刷的页码。";
    d.content=[c](Panel& p){p.Add<ui::TextLabel>(L"编号形式",TextRole::Caption);c->style=&p.Add<ui::Choice>().AddItems({L"1, 2, 3",L"I, II, III",L"i, ii, iii",L"A, B, C",L"a, b, c",L"只显示前缀"}).SelectedIndex(0);p.Add<ui::TextLabel>(L"前缀",TextRole::Caption);c->prefix=&p.Add<lg::Input>(L"",lg::InputSize::Small);p.Add<ui::TextLabel>(L"起始编号",TextRole::Caption);c->start=&p.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"1");};
    d.primary={L"应用",{}};d.close={L"取消",{}};d.on_result=[this,c,page](DialogResult result){if(result!=DialogResult::Primary)return;const int styles[]={'D','R','r','A','a',0};const int style=styles[std::clamp<ptrdiff_t>(c->style->SelectedIndex(),0,5)];const auto prefix=c->prefix->Text();int start=0;try{size_t end=0;start=std::stoi(c->start->Text(),&end);if(end!=c->start->Text().size())start=0;}catch(...){start=0;}
        window_.Dispatcher().Post([this,page,style,prefix,start]{Task(L"页码标签",[page,style,prefix,start](Engine& e,const Cancel&){e.document.SetPageLabels(page,style,prefix,start);});});};ShowDialog(std::move(d));
}
size_t Application::OutlineSelection()const{
    if(outlineArranging_){const auto n=outlineEdit_->SelectedIndex();return n>=0?static_cast<size_t>(n):ui::VTree::kNone;}
    const auto id=outlineTree_->SelectedId();return id<info_.outline.size()?id:ui::VTree::kNone;
}
void Application::CommitOutline(std::vector<OutlineItem> items,std::wstring caption,size_t select){
    if(!loaded_||busy_)return;
    // 规范层级：第一项为 0 级，任何一项最多比上一项深一级。
    for(size_t i=0;i<items.size();++i)items[i].depth=std::clamp(items[i].depth,0,i?items[i-1].depth+1:0);
    auto run=[this,items=std::move(items),caption,select]{
        Task(caption,[items](Engine& e,const Cancel&){e.document.SetOutline(items);},[this,select]{
            if(select<info_.outline.size()){
                outlineSync_=true;
                if(outlineArranging_)outlineEdit_->SelectedIndex(static_cast<ptrdiff_t>(select));else outlineTree_->RevealId(select).SelectedId(select);
                outlineSync_=false;
            }
            status_->Text(L"书签已更新  ·  Ctrl+Z 撤销");
        });
    };
    if(info_.outlineSkipped>0){
        Confirm(L"编辑书签",L"此文档有 "+std::to_wstring(info_.outlineSkipped)+L" 个书签指向外部链接或无效位置，无法按页编辑。继续将移除这些书签（可撤销）。",
            [run](bool yes){if(yes)run();},L"继续",L"取消");
        return;
    }
    run();
}
void Application::TextDialog(std::wstring title,std::wstring message,std::wstring initial,std::wstring action,std::function<void(std::wstring)> then){
    if(DialogActive())return;
    auto box=std::make_shared<lg::TextBox*>(nullptr);
    DialogSpec dialog;dialog.title=std::move(title);dialog.message=std::move(message);dialog.size=DialogSize::Compact;dialog.default_button=DialogCommand::Primary;
    dialog.content=[box,initial](Panel& panel){*box=&panel.Add<lg::Input>(L"",lg::InputSize::Small).Text(initial).AccessibleName(L"名称");(*box)->Focus();};
    dialog.primary={action,{}};dialog.close={L"取消",{}};
    dialog.on_result=[box,then](DialogResult result){
        if(result!=DialogResult::Primary)return;
        auto text=(*box)->Text();
        for(auto& ch:text)if(ch==L'\r'||ch==L'\n'||ch==L'\t')ch=L' ';
        while(!text.empty()&&text.back()==L' ')text.pop_back();
        while(!text.empty()&&text.front()==L' ')text.erase(text.begin());
        if(!text.empty())then(text.substr(0,500));
    };
    ShowDialog(std::move(dialog));
}
void Application::AddBookmark(){
    if(!loaded_||busy_)return;
    const int page=page_;
    TextDialog(L"添加书签",L"书签指向第 "+std::to_wstring(page+1)+L" 页，添加在所选书签之后（同一级）。",L"第 "+std::to_wstring(page+1)+L" 页",L"添加",[this,page](std::wstring title){
        auto items=info_.outline;const auto sel=OutlineSelection();
        size_t at=items.size();int depth=0;
        if(sel!=ui::VTree::kNone){depth=items[sel].depth;at=sel+1;while(at<items.size()&&items[at].depth>depth)++at;}
        else{
            // 未选中时按页码顺序插入顶层。
            at=0;while(at<items.size()&&(items[at].depth>0||items[at].page<=page))++at;
        }
        items.insert(items.begin()+static_cast<ptrdiff_t>(at),OutlineItem{title,page,depth});
        CommitOutline(std::move(items),L"添加书签",at);
    });
}
void Application::RenameBookmark(){
    const auto sel=OutlineSelection();if(sel==ui::VTree::kNone||busy_){status_->Text(L"先在目录中选择一个书签");return;}
    TextDialog(L"重命名书签",L"",info_.outline[sel].title,L"重命名",[this,sel](std::wstring title){
        if(sel>=info_.outline.size()||title==info_.outline[sel].title)return;
        auto items=info_.outline;items[sel].title=title;CommitOutline(std::move(items),L"重命名书签",sel);
    });
}
void Application::DeleteBookmark(){
    const auto sel=OutlineSelection();if(sel==ui::VTree::kNone||busy_){status_->Text(L"先在目录中选择一个书签");return;}
    auto items=info_.outline;size_t end=sel+1;while(end<items.size()&&items[end].depth>items[sel].depth)++end;
    const size_t children=end-sel-1;
    auto remove=[this,items,sel,end]()mutable{
        items.erase(items.begin()+static_cast<ptrdiff_t>(sel),items.begin()+static_cast<ptrdiff_t>(end));
        const size_t next=items.empty()?ui::VTree::kNone:std::min(sel,items.size()-1);
        CommitOutline(std::move(items),L"删除书签",next);
    };
    if(children)Confirm(L"删除书签“"+items[sel].title+L"”？",L"它的 "+std::to_wstring(children)+L" 个子书签也会一起删除（可撤销）。",[remove](bool yes)mutable{if(yes)remove();},L"删除",L"取消");
    else remove();
}
void Application::MoveBookmark(int delta){
    const auto sel=OutlineSelection();if(sel==ui::VTree::kNone||busy_)return;
    auto items=info_.outline;const int depth=items[sel].depth;
    size_t end=sel+1;while(end<items.size()&&items[end].depth>depth)++end;
    // 在同级兄弟之间移动（连同子书签）。
    if(delta<0){
        size_t prev=sel;while(prev>0){--prev;if(items[prev].depth<depth){prev=ui::VTree::kNone;break;}if(items[prev].depth==depth)break;}
        if(prev==ui::VTree::kNone||prev==sel||items[prev].depth!=depth)return;
        std::rotate(items.begin()+static_cast<ptrdiff_t>(prev),items.begin()+static_cast<ptrdiff_t>(sel),items.begin()+static_cast<ptrdiff_t>(end));
        CommitOutline(std::move(items),L"上移书签",prev);
    }else{
        if(end>=items.size()||items[end].depth!=depth)return;
        size_t next=end+1;while(next<items.size()&&items[next].depth>depth)++next;
        std::rotate(items.begin()+static_cast<ptrdiff_t>(sel),items.begin()+static_cast<ptrdiff_t>(end),items.begin()+static_cast<ptrdiff_t>(next));
        CommitOutline(std::move(items),L"下移书签",sel+(next-end));
    }
}
void Application::IndentBookmark(int delta){
    const auto sel=OutlineSelection();if(sel==ui::VTree::kNone||busy_)return;
    auto items=info_.outline;const int depth=items[sel].depth;
    size_t end=sel+1;while(end<items.size()&&items[end].depth>depth)++end;
    if(delta>0&&(sel==0||items[sel-1].depth<depth))return;          // 需要有上一个同级（或更深）书签作为父级
    if(delta<0&&depth==0)return;
    for(size_t i=sel;i<end;++i)items[i].depth+=delta>0?1:-1;
    CommitOutline(std::move(items),delta>0?L"降低书签层级":L"提升书签层级",sel);
}
void Application::ShowCompressDialog(){
    if(textEditor_.Active()){FinishText(true,[this]{ShowCompressDialog();});return;}
    if(!loaded_||busy_||DialogActive())return;
    auto level=std::make_shared<ui::Choice*>(nullptr);
    DialogSpec dialog;dialog.title=L"压缩 PDF";dialog.size=DialogSize::Standard;
    dialog.message=L"另存一份更小的副本（包含当前未保存的修改）。原文件与当前编辑不受影响。";
    dialog.content=[level](Panel& panel){
        *level=&panel.Add<ui::Choice>().AddItems({L"无损：去除冗余、压缩对象流与字体",L"均衡：图片降到 150 DPI（推荐）",L"最小：图片降到 100 DPI，画质较低"}).SelectedIndex(1).AccessibleName(L"压缩级别");
        panel.Add<ui::TextLabel>(L"只有结果更小的图片才会被替换；矢量文字、批注与书签保持不变。扫描件压缩效果最明显。",TextRole::Caption).Secondary(true).Wrap(true);
    };
    dialog.primary={L"另存副本…",{}};dialog.close={L"取消",{}};
    dialog.on_result=[this,level](DialogResult result){
        if(result!=DialogResult::Primary)return;
        const auto mode=static_cast<CompressLevel>(std::clamp<ptrdiff_t>((*level)->SelectedIndex(),0,2));
        const auto stem=source_.empty()?std::wstring(L"文档"):source_.stem().wstring();
        auto path=Destination(stem+L"_压缩.pdf");if(path.empty())return;
        auto sizes=std::make_shared<CompressResult>();
        log::Info(L"压缩 PDF");
        Task(L"压缩 PDF",[path,mode,sizes](Engine& e,const Cancel& cancel){*sizes=e.document.Compress(path,mode,cancel);},[this,path,sizes]{
            auto mb=[](uint64_t b){wchar_t t[32];if(b<1048576)swprintf_s(t,L"%.0f KB",std::max(1.0,b/1024.0));else swprintf_s(t,L"%.2f MB",b/1048576.0);return std::wstring(t);};
            const double ratio=sizes->before?100.0*(1.0-static_cast<double>(sizes->after)/static_cast<double>(sizes->before)):0;
            wchar_t pct[32];swprintf_s(pct,L"%.1f%%",std::abs(ratio));
            const std::wstring text=L"原文件 "+mb(sizes->before)+L" → "+mb(sizes->after)+(ratio>=1?L"（减小 "+std::wstring(pct)+L"）":ratio<=-1?L"（含新增批注/字体，比原文件大）":L"（已接近最小）");
            status_->Text(L"已另存压缩副本："+path.filename().wstring()+L"  ·  "+text);
        },{},[this](std::wstring error){log::Error(L"压缩失败："+error);Fail(L"未能压缩，目标文件保持不变。\n"+error);});
    };
    ShowDialog(std::move(dialog));
}
void Application::ShowSplitDialog(){
    if(textEditor_.Active()){FinishText(true,[this]{ShowSplitDialog();});return;}
    if(!loaded_||busy_||DialogActive())return;
    struct Controls{ui::Choice* mode{};lg::TextBox* amount{};ui::TextLabel* hint{};};
    auto c=std::make_shared<Controls>();
    const int pages=static_cast<int>(info_.pages.size());
    if(pages<2){Alert(L"无法拆分",L"此文档只有 1 页。");return;}
    const bool bookmarks=std::any_of(info_.outline.begin(),info_.outline.end(),[](const auto& o){return o.depth==0;});
    DialogSpec dialog;dialog.title=L"拆分 PDF";dialog.size=DialogSize::Standard;
    dialog.message=L"把当前文档（共 "+std::to_wstring(pages)+L" 页，含未保存的修改）拆成多个 PDF，保存到同一文件夹。";
    dialog.content=[c,pages,bookmarks](Panel& panel){
        c->mode=&panel.Add<ui::Choice>().AddItems({L"每 N 页一份",L"按顶层书签（每章一份）",L"按文件大小（每份不超过 N MB）"}).SelectedIndex(0).AccessibleName(L"拆分方式");
        auto& row=panel.Add<Row>();row.Spacing(12);row.AlignCross(CrossAlign::Center);
        c->amount=&row.Add<lg::Input>(L"",lg::InputSize::Small).Text(std::to_wstring(std::max(1,std::min(10,pages/2)))).AccessibleName(L"拆分数量");c->amount->Grow();
        c->hint=&row.Add<ui::TextLabel>(L"页",TextRole::Caption);
        auto& note=panel.Add<ui::TextLabel>(bookmarks?L"按书签拆分时，文件名使用章节标题。":L"此文档没有顶层书签，不能按书签拆分。",TextRole::Caption);note.Secondary(true).Wrap(true);
        c->mode->OnSelectionChanged([c](ptrdiff_t,ptrdiff_t now){c->amount->Visible(now!=1);c->hint->Text(now==2?L"MB":now==1?L"":L"页");if(now==2&&c->amount->Text().size()>3)c->amount->Text(L"10");});
    };
    dialog.primary={L"选择位置并拆分…",{}};dialog.close={L"取消",{}};
    dialog.on_result=[this,c,pages](DialogResult result){
        if(result!=DialogResult::Primary)return;
        const auto mode=static_cast<SplitMode>(std::clamp<ptrdiff_t>(c->mode->SelectedIndex(),0,2));
        int amount=0;
        if(mode!=SplitMode::TopBookmarks){
            try{size_t end=0;amount=std::stoi(c->amount->Text(),&end);if(end!=c->amount->Text().size())throw 0;}catch(...){amount=0;}
            if(mode==SplitMode::EveryPages&&(amount<1||amount>=pages)){Alert(L"页数无效",L"请输入 1 到 "+std::to_wstring(std::max(1,pages-1))+L" 之间的整数。");return;}
            if(mode==SplitMode::MaxSize&&(amount<1||amount>4096)){Alert(L"大小无效",L"请输入 1 到 4096 之间的整数（MB）。");return;}
        }
        const auto stem=source_.empty()?std::wstring(L"文档"):source_.stem().wstring();
        wchar_t buffer[32768]{};wcsncpy_s(buffer,(stem+L"-01.pdf").c_str(),_TRUNCATE);
        OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=static_cast<HWND>(window_.NativeHandle());
        ofn.lpstrFilter=PdfFilter;ofn.lpstrFile=buffer;ofn.nMaxFile=32768;ofn.lpstrDefExt=L"pdf";ofn.lpstrTitle=L"选择拆分文件的保存位置与名称前缀";
        ofn.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST;
        if(!GetSaveFileNameW(&ofn))return;
        const fs::path chosen=buffer;const auto folder=chosen.parent_path();
        std::wstring prefix=chosen.stem().wstring();
        if(const auto dash=prefix.find_last_of(L'-');dash!=std::wstring::npos&&dash+1<prefix.size()&&std::all_of(prefix.begin()+static_cast<ptrdiff_t>(dash)+1,prefix.end(),iswdigit))prefix.resize(dash);
        if(prefix.empty())prefix=L"拆分";
        auto files=std::make_shared<std::vector<fs::path>>();
        log::Info(L"拆分 PDF");
        Task(L"拆分 PDF",[mode,amount,folder,prefix,files](Engine& e,const Cancel& cancel){*files=e.document.Split(mode,amount,folder,prefix,cancel);},[this,folder,files]{
            status_->Text(L"已拆分为 "+std::to_wstring(files->size())+L" 个文件，保存在 "+folder.wstring());
            if(!files->empty()){const std::wstring args=L"/select,\""+files->front().wstring()+L"\"";ShellExecuteW(nullptr,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL);}
        },{},[this](std::wstring error){log::Error(L"拆分失败："+error);Fail(L"未能拆分：\n"+error);});
    };
    ShowDialog(std::move(dialog));
}
void Application::ShowDecorateDialog(){
    if(textEditor_.Active()){FinishText(true,[this]{ShowDecorateDialog();});return;}
    if(!loaded_||busy_||DialogActive())return;
    struct Controls{lg::TextBox *header{},*footer{},*size{},*start{},*watermark{},*opacity{},*angle{},*range{};ui::Choice *headerAlign{},*footerAlign{},*preset{};ui::Check* behind{};};
    auto c=std::make_shared<Controls>();
    DialogSpec dialog;dialog.title=L"页眉页脚、页码与水印";dialog.size=DialogSize::Wide;dialog.default_button=DialogCommand::None;
    dialog.message=L"文字写入页面内容（一次可撤销的修改，保存后生效）。{page} 为页码，{total} 为总页数。";
    dialog.content=[c](Panel& panel){
        auto row=[&](const wchar_t* label)->Row&{auto& r=panel.Add<Row>();r.Spacing(10);r.AlignCross(CrossAlign::Center);auto& l=r.Add<ui::TextLabel>(label,TextRole::Caption);Width(l,72);return r;};
        auto& pr=row(L"页码样式");
        c->preset=&pr.Add<ui::Choice>().AddItems({L"不添加页码",L"{page}",L"{page} / {total}",L"第 {page} 页",L"第 {page} 页，共 {total} 页",L"- {page} -"}).SelectedIndex(2).AccessibleName(L"页码样式");c->preset->Grow();
        auto& h=row(L"页眉");
        c->header=&h.Add<lg::Input>(L"",lg::InputSize::Small).Placeholder(L"留空则不添加").AccessibleName(L"页眉文字");c->header->Grow();
        c->headerAlign=&h.Add<ui::Choice>().AddItems({L"左",L"中",L"右"}).SelectedIndex(1).AccessibleName(L"页眉对齐");Width(*c->headerAlign,72);
        auto& f=row(L"页脚");
        c->footer=&f.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"{page} / {total}").Placeholder(L"留空则不添加").AccessibleName(L"页脚文字");c->footer->Grow();
        c->footerAlign=&f.Add<ui::Choice>().AddItems({L"左",L"中",L"右"}).SelectedIndex(1).AccessibleName(L"页脚对齐");Width(*c->footerAlign,72);
        auto& n=row(L"字号 / 起始");
        c->size=&n.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"10").AccessibleName(L"页眉页脚字号");c->size->Grow();
        c->start=&n.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"1").AccessibleName(L"起始页码");c->start->Grow();
        auto& w=row(L"水印");
        c->watermark=&w.Add<lg::Input>(L"",lg::InputSize::Small).Placeholder(L"例如：机密 · 内部资料（留空不加）").AccessibleName(L"水印文字");c->watermark->Grow();
        auto& wo=row(L"不透明度 / 角度");
        c->opacity=&wo.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"15").AccessibleName(L"水印不透明度");c->opacity->Grow();
        c->angle=&wo.Add<lg::Input>(L"",lg::InputSize::Small).Text(L"45").AccessibleName(L"水印角度");c->angle->Grow();
        c->behind=&panel.Add<ui::Check>(L"水印置于内容下方（不遮挡文字，但可能被整页图片挡住）");
        auto& r=row(L"页面范围");
        c->range=&r.Add<lg::Input>(L"",lg::InputSize::Small).Placeholder(L"全部，或如 1-3,5").AccessibleName(L"应用页面范围");c->range->Grow();
        c->preset->OnSelectionChanged([c](ptrdiff_t,ptrdiff_t now){
            static const wchar_t* formats[]={L"",L"{page}",L"{page} / {total}",L"第 {page} 页",L"第 {page} 页，共 {total} 页",L"- {page} -"};
            if(now>=0&&now<6)c->footer->Text(formats[now]);
        });
    };
    dialog.primary={L"应用",{}};dialog.close={L"取消",{}};
    dialog.on_result=[this,c](DialogResult result){
        if(result!=DialogResult::Primary)return;
        PageDecoration d;
        auto number=[](lg::TextBox* box,float lo,float hi,float& out){
            try{size_t end=0;const float v=std::stof(box->Text(),&end);if(end!=box->Text().size()||!std::isfinite(v)||v<lo||v>hi)return false;out=v;return true;}catch(...){return false;}
        };
        d.header=c->header->Text();d.footer=c->footer->Text();d.watermark=c->watermark->Text();
        d.headerAlign=static_cast<int>(std::clamp<ptrdiff_t>(c->headerAlign->SelectedIndex(),0,2));
        d.footerAlign=static_cast<int>(std::clamp<ptrdiff_t>(c->footerAlign->SelectedIndex(),0,2));
        float start=1,opacity=15;
        if(!number(c->size,4,72,d.fontSize)||!number(c->start,-100000,100000,start)||!number(c->opacity,2,100,opacity)||!number(c->angle,-360,360,d.watermarkAngle)){
            Alert(L"设置格式不正确",L"字号 4–72，起始页码为整数，不透明度 2–100%，角度 −360–360。");return;
        }
        d.startNumber=static_cast<int>(std::lround(start));d.watermarkOpacity=opacity/100;d.watermarkBehind=c->behind->Checked();
        if(d.header.empty()&&d.footer.empty()&&d.watermark.empty()){Alert(L"没有要添加的内容",L"请填写页眉、页脚（页码）或水印。");return;}
        try{if(!c->range->Text().empty())d.pages=ParsePageRange(c->range->Text(),static_cast<int>(info_.pages.size()));}
        catch(...){Alert(L"页面范围无效",L"请输入如 1-3,5 的页码，或留空表示全部页面。");return;}
        Task(L"添加页眉页脚与水印",[d](Engine& e,const Cancel& cancel){e.document.Decorate(d,cancel);},[this]{
            status_->Text(L"已添加页眉页脚 / 水印  ·  Ctrl+Z 撤销，保存后写入文件");
        });
    };
    ShowDialog(std::move(dialog));
}
void Application::MakeDefault(){
    if(smoke_){status_->Text(L"测试模式不修改系统设置");return;}
    const auto exe=ExecutablePath();
    const auto error=RegisterPdfHandler(exe,false);
    if(!error.empty()){log::Error(error);Fail(error);return;}
    if(IsDefaultPdfHandler()){status_->Text(L"LumenPDF 已是默认 PDF 阅读器");RefreshDefaultApp();return;}
    // Windows 10/11 不允许程序自行改写默认应用。按微软推荐做法：登记能力后打开系统“默认应用”
    // 中本程序的页面，由用户确认。系统设置在独立进程中运行，本窗口保持可操作，不会卡住。
    // （旧做法 SHOpenWithDialog 会在界面线程上跑模态循环，刚关闭的对话框重入绘制导致崩溃。）
    log::Info(L"请求设为默认 PDF 阅读器：打开系统默认应用设置");
    OpenDefaultAppsSettings();
    status_->Text(L"已打开系统设置：在 “.pdf” 一项中选择 LumenPDF，完成后回到这里即可");
    WatchDefault();
}
void Application::WatchDefault(){
    // 轮询 2 分钟：用户在设置里选好后，这里自动更新按钮与提示；不需要重启程序。
    if(defaultWatch_)window_.ClearTimer(defaultWatch_);
    defaultWatchTicks_=0;
    defaultWatch_=window_.SetInterval(1.5f,[this]{
        if(IsDefaultPdfHandler()){
            window_.ClearTimer(defaultWatch_);defaultWatch_=0;RefreshDefaultApp();
            status_->Text(L"已设为默认 PDF 阅读器");log::Info(L"已成为默认 PDF 阅读器");
            return;
        }
        if(++defaultWatchTicks_>=80){window_.ClearTimer(defaultWatch_);defaultWatch_=0;RefreshDefaultApp();}
    });
}
void Application::ToggleMergeMenu(){
    if(smoke_){status_->Text(L"测试模式不修改系统设置");return;}
    if(MergeMenuRegistered()){UnregisterMergeMenu();status_->Text(L"已移除资源管理器右键“使用 LumenPDF 合并”");log::Info(L"移除合并右键菜单");return;}
    const auto error=RegisterMergeMenu(ExecutablePath());
    if(!error.empty()){Fail(error);return;}
    log::Info(L"添加合并右键菜单");
    Alert(L"已添加右键菜单",L"在资源管理器中选中若干 PDF、Word、Excel、PPT 或图片，右键选择“使用 LumenPDF 合并”，文件会按顺序加入合并列表。\n\nWindows 11 中该项位于“显示更多选项”（Shift+F10）里。");
}
void Application::RepairShell(){
    // 程序被移动（例如便携版换了目录）后，已登记的命令会指向不存在的路径：静默改为当前位置。
    const auto exe=ExecutablePath();
    if(PdfHandlerRegistered()&&PdfHandlerStale()){RegisterPdfHandler(exe,false);log::Info(L"已修复 PDF 打开程序路径");}
    else if(!smoke_&&RepairPdfDocumentIcon(exe))log::Info(L"已更新 PDF 文件图标");
    if(MergeMenuRegistered()&&MergeMenuStale()){RegisterMergeMenu(exe);log::Info(L"已修复合并右键菜单路径");}
}
void Application::AcceptMerge(const fs::path& path){
    BringToFront(window_.NativeHandle());
    if(path.empty())return;
    std::error_code error;auto absolute=fs::absolute(path,error);const auto file=error?path:absolute;
    if(std::none_of(pendingMerge_.begin(),pendingMerge_.end(),[&](const fs::path& p){return RecentFiles::SamePath(p,file);}))pendingMerge_.push_back(file);
    // 资源管理器为每个选中文件各启动一次，几乎同时到达：稍等片刻再一次性加入，保持选中顺序。
    if(!mergeFlushScheduled_){mergeFlushScheduled_=true;window_.SetTimeout(.6f,[this]{FlushMerge();});}
}
void Application::FlushMerge(){
    mergeFlushScheduled_=false;
    if(pendingMerge_.empty())return;
    if(busy_||textEditor_.Active()||DialogActive()){mergeFlushScheduled_=true;window_.SetTimeout(1,[this]{FlushMerge();});return;}
    auto files=std::move(pendingMerge_);pendingMerge_.clear();
    // Explorer 启动顺序不保证与选中顺序一致：按文件名自然排序，用户可在列表中再调整。
    std::sort(files.begin(),files.end(),[](const fs::path& a,const fs::path& b){return StrCmpLogicalW(a.filename().c_str(),b.filename().c_str())<0;});
    const auto count=files.size();home_=false;Queue(std::move(files));
    status_->Text(L"已从右键菜单加入 "+std::to_wstring(count)+L" 个文件，可拖动调整顺序后合并");
    log::Info(L"右键合并加入 "+std::to_wstring(count)+L" 个文件");
}
void Application::RefreshDefaultApp(){
    if(defaultApp_)defaultApp_->Visible(!smoke_&&!IsDefaultPdfHandler());
}
void Application::Search(){
    if(!loaded_||busy_)return;const auto query=search_->Text();
    if(query.empty()){search_->Focus();return;}
    if(query==lastQuery_&&!hits_.empty()){Hit((GetKeyState(VK_SHIFT)&0x8000)?-1:1);return;}
    if(searchCancel_)searchCancel_->store(true);
    searchCancel_=std::make_shared<std::atomic_bool>(false);lastQuery_=query;hits_.clear();hit_=-1;
    canvas_->SearchResults({},-1);searchResults_->ItemCount(0,false);SyncSearchButtons();
    sidebar_->Visible(true);sideTabs_->SelectedIndex(3);SidePanel(3);
    SearchNextPage(0,static_cast<int>(info_.pages.size()),generation_->load(),searchCancel_);
}
void Application::SearchNextPage(int page,int total,uint64_t gen,Cancel token){
    if(token->load()||generation_->load()!=gen)return;
    if(page>=total){hitLabel_->Text(L"共 "+std::to_wstring(hits_.size())+L" 处");if(hits_.empty())Hit(1);return;}
    hitLabel_->Text(L"搜索 "+std::to_wstring(page+1)+L" / "+std::to_wstring(total));
    const auto query=lastQuery_;const auto options=searchOptions_;auto alive=alive_;auto post=window_.Dispatcher();auto generation=generation_;
    worker_->Submit([this,alive,post,generation,gen,token,query,options,page,total](Engine& e){
        if(!alive->load()||token->load()||generation->load()!=gen||!e.open)return;
        try{
            auto found=e.document.SearchPage(page,query,options,token);
            post.Post([this,alive,gen,token,page,total,found=std::move(found)]() mutable {
                if(!alive->load()||token->load()||generation_->load()!=gen)return;
                const bool first=hits_.empty();const auto available=20000-hits_.size();const bool limited=found.size()>available;
                if(limited)found.resize(available);
                hits_.insert(hits_.end(),found.begin(),found.end());searchResults_->ItemCount(hits_.size(),false);SyncSearchButtons();
                if(first&&!hits_.empty())Hit(1);
                if(limited||hits_.size()>=20000){token->store(true);hitLabel_->Text(L"已达 20,000 处，请缩小关键词范围");return;}
                SearchNextPage(page+1,total,gen,token);
            });
        }catch(const Cancelled&){}catch(const std::exception& ex){const auto error=ErrorText(ex);post.Post([this,alive,gen,token,error]{if(alive->load()&&!token->load()&&generation_->load()==gen){token->store(true);hitLabel_->Text(L"搜索未完成");Alert(L"搜索失败",error);}});}
    },false);
}
void Application::SearchSettings(){
    if(DialogActive())return;
    struct Controls{ui::Check *match{},*word{},*annotations{},*bookmarks{};};auto c=std::make_shared<Controls>();
    DialogSpec d;d.title=L"搜索选项";d.message=L"正文始终搜索；结果逐页出现。整词匹配按字母/数字边界判断，中文短语通常不需要启用。";
    d.content=[this,c](Panel& p){c->match=&p.Add<ui::Check>(L"区分大小写");c->match->Checked(searchOptions_.matchCase);c->word=&p.Add<ui::Check>(L"整词匹配");c->word->Checked(searchOptions_.wholeWord);c->annotations=&p.Add<ui::Check>(L"同时搜索批注文字");c->annotations->Checked(searchOptions_.annotations);c->bookmarks=&p.Add<ui::Check>(L"同时搜索书签标题");c->bookmarks->Checked(searchOptions_.bookmarks);};
    d.primary={L"应用并搜索",{}};d.close={L"取消",{}};
    d.on_result=[this,c](DialogResult result){if(result!=DialogResult::Primary)return;searchOptions_={c->match->Checked(),c->word->Checked(),c->annotations->Checked(),c->bookmarks->Checked()};lastQuery_.clear();window_.Dispatcher().Post([this]{Search();});};ShowDialog(std::move(d));
}
void Application::Hit(int direction){
    SyncSearchButtons();
    if(hits_.empty()){
        if(lastQuery_.empty()){hitLabel_->Text(L"");status_->Text(L"请先在搜索框输入文字  ·  Ctrl+F");search_->Focus();return;}
        hitLabel_->Text(L"无结果");canvas_->SearchResults({},-1);status_->Text(L"没有找到“"+lastQuery_+L"”，可换个关键字或检查是否为扫描件");return;
    }
    hit_=(hit_+direction+static_cast<int>(hits_.size()))%static_cast<int>(hits_.size());
    Page(hits_[hit_].page,true);canvas_->SearchResults(hits_,hit_);
    if(hits_[hit_].annotation>=0){pendingSelect_=std::make_pair(hits_[hit_].page,hits_[hit_].annotation);Select(hits_[hit_].page,hits_[hit_].annotation);}
    const auto counter=L"第 "+std::to_wstring(hit_+1)+L" / "+std::to_wstring(hits_.size())+L" 处";
    hitLabel_->Text(counter);status_->Text(L"“"+lastQuery_+L"” "+counter+L"  ·  回车 / F3 下一处，Shift+F3 上一处");
}
void Application::ShowPageNumber(int page){
    pageBox_->Visible(loaded_);ShowPageSize(page);
    if(!loaded_){pageLabel_->Text(L"");return;}
    if(window_.Focused()!=pageBox_)pageBox_->Text(std::to_wstring(page+1));
    const auto label=static_cast<size_t>(page)<info_.labels.size()?info_.labels[page]:L"";
    pageLabel_->Text(L"/ "+std::to_wstring(info_.pages.size())+(label.empty()||label==std::to_wstring(page+1)?L"":L"  ["+label+L"]"));
}
// 纸张名称：按短边 / 长边比对常见规格，容差 max(2.5 mm, 长边 1%)（CAD 导出的 A0 常差几毫米）。
static std::wstring PaperName(float shortMm,float longMm){
    struct Paper{const wchar_t* name;float s,l;};
    static constexpr Paper kPapers[]={
        {L"A0",841,1189},{L"A1",594,841},{L"A2",420,594},{L"A3",297,420},{L"A4",210,297},{L"A5",148,210},{L"A6",105,148},
        {L"B4",250,353},{L"B5",176,250},{L"B4 (JIS)",257,364},{L"B5 (JIS)",182,257},
        {L"Letter",215.9f,279.4f},{L"Legal",215.9f,355.6f},{L"Tabloid",279.4f,431.8f},
    };
    for(const auto& paper:kPapers){const float tolerance=std::max(2.5f,paper.l*.01f);
        if(std::abs(shortMm-paper.s)<=tolerance&&std::abs(longMm-paper.l)<=tolerance)return paper.name;}
    return {};
}
void Application::ShowPageSize(int page){
    if(!pageSize_)return;
    if(!loaded_||page<0||static_cast<size_t>(page)>=info_.pages.size()){pageSize_->Text(L"");return;}
    // PageInfo 是显示方向（已含 /Rotate）的裁剪框尺寸，单位 pt（1/72 英寸）。
    const auto& info=info_.pages[static_cast<size_t>(page)];
    const float w=info.width*25.4f/72.0f,h=info.height*25.4f/72.0f;
    auto mm=[](float v){return std::to_wstring(static_cast<long>(std::lround(v)));};
    const auto name=PaperName(std::min(w,h),std::max(w,h));
    const std::wstring orientation=std::abs(w-h)<1?L"":(w>h?L" 横向":L" 纵向");
    const auto text=(name.empty()?std::wstring{}:name+orientation+L" · ")+mm(w)+L" × "+mm(h)+L" mm";
    if(pageSize_->Text()!=text){
        pageSize_->Text(text);
        wchar_t detail[96]{};swprintf_s(detail,L"当前页尺寸：%.1f × %.1f mm  ·  %.0f × %.0f pt  ·  %.2f × %.2f in",w,h,info.width,info.height,info.width/72.0f,info.height/72.0f);
        pageSize_->ToolTip(detail);pageSize_->AccessibleName(L"当前页尺寸 "+text);
    }
}
void Application::GoToPageText(){
    if(!loaded_)return;
    const auto& text=pageBox_->Text();int value=0;bool digits=!text.empty();
    for(wchar_t c:text){if(c<L'0'||c>L'9'){digits=false;break;}value=std::min(value*10+(c-L'0'),1000000);}
    const int count=static_cast<int>(info_.pages.size());
    if(!digits||value<1||value>count){status_->Text(L"请输入 1 到 "+std::to_wstring(count)+L" 之间的页码");pageBox_->Text(std::to_wstring(page_+1));return;}
    canvas_->Focus();Page(value-1,true);ShowPageNumber(value-1);
}
void Application::LoadRecent(){
    // 测试可通过 LPDF_RECENT_STORE 指定只读的历史文件，截图时不会改写用户数据。
    wchar_t custom[MAX_PATH]{};
    RefreshDefaultApp();LoadSettings();
    positions_.ReadOnly(true);
    if(GetEnvironmentVariableW(L"LPDF_RECENT_STORE",custom,MAX_PATH)){recent_.Load(custom);recent_.ReadOnly(true);RefreshRecent();return;}
    if(smoke_){RefreshRecent();return;}
    PWSTR local=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local))){RefreshRecent();return;}
    const auto root=fs::path(local)/L"LumenPDF";CoTaskMemFree(local);
    std::error_code error;
    // 旧版本 recent.txt（每行一个路径）自动迁移为 v2（时间 + 固定）。
    if(!fs::exists(root/L"recent-v2.txt",error)&&fs::exists(root/L"recent.txt",error)){
        RecentFiles legacy;legacy.Load(root/L"recent.txt");const auto now=UnixNow();int64_t offset=0;
        recent_.Load(root/L"recent-v2.txt");
        auto entries=legacy.Entries();
        for(auto it=entries.rbegin();it!=entries.rend();++it)recent_.Touch(it->path,now-static_cast<int64_t>(entries.size())*60+(offset+=60));
        recent_.Save();
    }else recent_.Load(root/L"recent-v2.txt");
    positions_.Load(root/L"positions-v1.txt");positions_.ReadOnly(false);
    RefreshRecent();
}
void Application::RememberRecent(const fs::path& path){
    if(path.empty())return;
    recent_.Reload();recent_.Touch(path,UnixNow());recent_.Save();RefreshRecent();
}
void Application::ForgetRecent(const fs::path& path){
    Confirm(L"找不到此文件",L"“"+path.filename().wstring()+L"”可能已被移动或删除。要从最近打开中移除吗？",
        [this,path](bool yes){if(yes){recent_.Remove(path);recent_.Save();RefreshRecent();}},L"移除",L"保留");
}
void Application::RefreshRecent(){
    if(!recentView_)return;
    recentView_->Entries(recent_.Entries());
    const auto total=recent_.Entries().size();
    size_t pinned=0;for(const auto& e:recent_.Entries())pinned+=e.pinned?1:0;
    recentCount_->Text(total==0?L"打开过的文件会保存在这里":std::to_wstring(total)+L" 个文件"+(pinned?L"  ·  "+std::to_wstring(pinned)+L" 个已固定":L"")+L"  ·  右键更多操作");
    recentFilter_->Visible(total>0);clearRecent_->Visible(total>pinned);
}
void Application::Home(bool show){
    if(textEditor_.Active()){FinishText(true,[this,show]{Home(show);});return;}
    if(!loaded_)show=true;
    if(!show&&activeDocument_)activeDocument_->Wake();
    if(mode_==3)Mode(0);home_=show;
    if(show){SavePosition();positions_.Save();recent_.Reload();RefreshRecent();recentView_->Focus();}
    SetBusy(busy_);
    status_->Text(ContextHint());
    UpdateTitle();
}
std::wstring Application::ContextHint()const{
    if(mode_==3)return L"拖入文件或点“添加文件” · 拖动调整顺序 · 选中文件可设页码范围与密码";
    if(!loaded_)return L"就绪  ·  Ctrl+O 打开文件  ·  Ctrl+, 设置";
    if(home_)return L"主页 · 单击继续阅读，右键固定或移除  ·  Esc 返回文档";
    if(mode_==2)return L"单击选择页面 · Ctrl / Shift 多选 · Ctrl+A 全选 · 拖动重排 · Delete 删除 · 右键更多";
    if(mode_==1)return L"选择工具栏中的批注工具后在页面上操作  ·  Esc 回到选择";
    return L"拖动选择文字 · 按住空格拖动平移 · Ctrl+滚轮缩放 · Ctrl+F 搜索 · Ctrl+Shift+N 跳页 · 右键更多";
}
void Application::PageSelectionHint(size_t count){
    if(!pageHint_)return;
    pageHint_->Text(count>1?L"已选 "+std::to_wstring(count)+L" 页 · 操作将作用于全部选中页 · Esc 取消多选":std::wstring(L"Ctrl / Shift 多选 · 拖动重排 · 双击打开 · Ctrl+滚轮调整大小"));
}
void Application::DeleteSelectedPages(){
    if(!loaded_||busy_)return;auto pages=SelectedPages();
    if(pages.size()>=info_.pages.size()){Alert(L"无法删除全部页面",L"PDF 至少需要保留一页。若要清空内容，可先插入空白页再删除其余页面。");return;}
    const std::wstring what=pages.size()>1?std::to_wstring(pages.size())+L" 个页面":L"第 "+std::to_wstring(pages[0]+1)+L" 页";
    Confirm(L"删除"+what+L"？",L"保存前可用 Ctrl+Z 撤销，原文件不会被改动。",[this,pages,what](bool yes){
        if(yes)Task(L"删除页面",[pages](Engine&e,const Cancel&){e.document.DeletePages(pages);},[this,what]{canvas_->SelectedPages({page_});PageSelectionHint(1);status_->Text(L"已删除"+what+L"  ·  Ctrl+Z 撤销");});
    },L"删除",L"取消");
}
void Application::ShowZoomMenu(){
    if(!loaded_)return;
    Menu menu;
    menu.AddItem(L"适合页面",[this]{canvas_->FitPage();}).Shortcut(L"Ctrl+0");
    menu.AddItem(L"适合宽度",[this]{canvas_->FitWidth();}).Shortcut(L"Ctrl+2");
    menu.AddItem(L"翻页模式（整页翻动）",[this]{SetPaged(!settings_.paged);}).Checked(settings_.paged);
    menu.AddItem(L"框选放大",[this]{ToggleZoomBox();}).Shortcut(L"Z");
    if(canvas_->CanZoomBack())menu.AddItem(L"返回框选前的缩放",[this]{ZoomBackKey();}).Shortcut(L"Shift+Z");
    menu.AddItem(L"放大镜",[this]{ToggleMagnifier();}).Shortcut(L"L").Checked(canvas_->MagnifierActive());
    menu.AddSeparator();
    const int current=static_cast<int>(std::lround(canvas_->ZoomValue()*100));
    for(int value:{50,75,100,125,150,200,300}){
        auto& item=menu.AddItem(std::to_wstring(value)+L"%",[this,value]{canvas_->Zoom(value/100.0f/std::max(.01f,canvas_->ZoomValue()));}).RadioGroup(L"zoom").Checked(value==current);
        if(value==100)item.Shortcut(L"Ctrl+1");
    }
    menus_.Open(menu,*zoomButton_);
}
void Application::SyncSearchButtons(){
    if(prevHit_)prevHit_->Enabled(hits_.size()>0);if(nextHit_)nextHit_->Enabled(hits_.size()>0);
}
void Application::RemoveQueueItem(){
    if(busy_)return;SyncQueueFields();const auto n=queueList_->SelectedIndex();
    if(n<0||n>=static_cast<ptrdiff_t>(queue_.size()))return;
    const auto name=queue_[static_cast<size_t>(n)].path.filename().wstring();
    queue_.erase(queue_.begin()+n);QueueChanged();
    // 移除后选中相邻一项，连续按 Delete / 点“移除”即可逐个清理。
    if(!queue_.empty())queueList_->SelectedIndex(std::min<ptrdiff_t>(n,static_cast<ptrdiff_t>(queue_.size())-1));
    status_->Text(L"已从列表移除 "+name+L"（文件本身未删除）");
}
std::vector<int> Application::SelectedPages(){auto result=canvas_->SelectedPages();if(result.empty())result.push_back(page_);return result;}
std::vector<fs::path> Application::Pick(bool multiple,const wchar_t* filter){
    std::vector<wchar_t> buffer(65536);OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=static_cast<HWND>(window_.NativeHandle());ofn.lpstrFilter=filter?filter:AllFilter;
    ofn.lpstrFile=buffer.data();ofn.nMaxFile=static_cast<DWORD>(buffer.size());ofn.Flags=OFN_EXPLORER|OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR|(multiple?OFN_ALLOWMULTISELECT:0);
    if(!GetOpenFileNameW(&ofn))return {};std::vector<fs::path> result;fs::path first=buffer.data();const wchar_t* p=buffer.data()+wcslen(buffer.data())+1;
    if(!*p)result.push_back(first);else for(;*p;p+=wcslen(p)+1)result.push_back(first/p);return result;
}
fs::path Application::Destination(std::wstring name){
    wchar_t buffer[32768]{};wcsncpy_s(buffer,name.c_str(),_TRUNCATE);OPENFILENAMEW ofn{sizeof(ofn)};ofn.hwndOwner=static_cast<HWND>(window_.NativeHandle());
    ofn.lpstrFilter=PdfFilter;ofn.lpstrFile=buffer;ofn.nMaxFile=32768;ofn.lpstrDefExt=L"pdf";ofn.Flags=OFN_EXPLORER|OFN_OVERWRITEPROMPT|OFN_NOCHANGEDIR;
    return GetSaveFileNameW(&ofn)?fs::path(buffer):fs::path{};
}
void Application::PageToolsMenu(){
    if(!loaded_||busy_)return;const auto pages=SelectedPages();Menu menu;
    menu.AddItem(L"向左旋转 90°",[this,pages]{Task(L"旋转页面",[pages](Engine& e,const Cancel&){e.document.RotatePages(pages,-90);});});
    menu.AddItem(L"旋转 180°",[this,pages]{Task(L"旋转页面",[pages](Engine& e,const Cancel&){e.document.RotatePages(pages,180);});});
    menu.AddItem(L"复制选中页…",[this,pages]{Confirm(L"复制选中页？",L"副本插入各原页之后。副本中的批注和表单将固化为可见外观；原页保持不变。",[this,pages](bool yes){if(yes)Task(L"复制页面",[pages](Engine& e,const Cancel&){e.document.DuplicatePages(pages);});},L"复制",L"取消");});
    menu.AddItem(L"从剪贴板插入页面",[this]{PasteFromClipboard(PasteIntent::NewPage);}).Glyph(glyph::kImage).Disabled(!ClipboardHasContent());
    menu.AddItem(L"页码标签…",[this]{EditPageLabels();});
    menu.AddItem(L"裁剪选中页…",[this]{CropSelectedPages();});
    menu.AddItem(L"用文件替换选中页…",[this,pages]{auto files=Pick(false,AllFilter);if(files.empty())return;const auto file=files[0];Confirm(L"替换选中页面？",L"来源转换后页数须与选中页数相同。目标页原内容/批注会被替换，来源批注/表单会固化。可以撤销。",[this,pages,file](bool yes){if(yes)Task(L"替换页面",[pages,file](Engine& e,const Cancel& c){const auto converted=e.converter.Convert(file,{},c);e.document.ReplacePages(pages,converted.pdf);});},L"替换",L"取消");});
    menu.AddItem(L"插入文件（PDF / Office / 图片 / 文本）…",[this]{auto files=Pick(false,AllFilter);if(files.empty())return;const auto file=files[0];const int p=page_;Confirm(L"插入文件？",L"在当前页之后插入；来源批注和表单固化为可见外观。",[this,p,file](bool yes){if(yes)Task(L"插入文件",[p,file](Engine& e,const Cancel& c){const auto converted=e.converter.Convert(file,{},c);e.document.InsertPdf(p,converted.pdf);});},L"插入",L"取消");});
    menus_.Open(menu,*pageTools_);
}
void Application::CropSelectedPages(){
    const auto pages=SelectedPages();TextDialog(L"裁剪选中页面",L"输入 左 上 右 下 四边裁去的毫米数，例如 10 10 10 10。只改变可见区域，不会删除隐藏内容（不能用于保密涂黑）。",L"0 0 0 0",L"裁剪",[this,pages](std::wstring value){
        std::wistringstream in(value);float l,t,r,b;std::wstring extra;
        if(!(in>>l>>t>>r>>b)||(in>>extra)){Fail(L"请输入四个非负数，以空格分隔。");return;}
        Task(L"裁剪页面",[pages,l,t,r,b](Engine& e,const Cancel&){e.document.CropPages(pages,l*72/25.4f,t*72/25.4f,r*72/25.4f,b*72/25.4f);});
    });
}
void Application::Print(){
    wchar_t target[MAX_PATH]{};if(GetEnvironmentVariableW(L"LPDF_PRINT_TO",target,MAX_PATH)){PrintExecute();return;}
    if(textEditor_.Active()){FinishText(true,[this]{Print();});return;}PrintOptions();
}
void Application::SetPaged(bool on,bool save){
    settings_.paged=on;canvas_->Paged(on);
    if(reference_.canvas)reference_.canvas->Paged(on);
    for(auto& reader:readers_)reader->canvas->Paged(on);
    if(save){SaveSettings();status_->Text(on?L"翻页模式：一次一页，滚动到页边整页翻过":L"连续滚动");}
}
void Application::SetSidebarWidth(float width,bool save){
    sidebarWidth_=std::clamp(width,180.0f,600.0f);Width(*sideColumn_,std::round(sidebarWidth_));
    if(save){settings_.sidebarWidth=static_cast<int>(std::lround(sidebarWidth_));SaveSettings();}
}
void Application::Present(bool on){
    if(on==presenting_)return;
    auto& root=*glassHost_;
    if(on){
        if(!loaded_||busy_||home_||mode_==3||DialogActive())return;
        if(textEditor_.Active()){FinishText(true,[this]{Present(true);});return;}
        presentState_={fullScreen_,splitMode_,reference_.id,splitMode_?sidebarBeforeSplit_:sidebar_->Visible(),previewBar_->Visible()};
        for(auto& reader:readers_)reader->window->Hide();
        if(splitMode_)SetSplit(0);
        if(mode_!=0)Mode(0);
        ChooseTool(Tool::Select);SetHand(false);autoScroll_=false;presenting_=true;
        body_->Padding(0,0);body_->Spacing(0);root.BackdropColor(Color::Hex(0x000000));appliedBackdrop_.clear();readPane_->Spacing(0);
        SetBusy(false);
        if(!fullScreen_)FullScreen();
        canvas_->Presenting(true);canvas_->Focus();
        POINT at{};GetCursorPos(&at);cursorX_=at.x;cursorY_=at.y;cursorMoved_=GetTickCount64();
        presentTimer_=window_.SetInterval(.25f,[this]{PresentCursor();});
    }else{
        presenting_=false;
        if(presentTimer_){window_.ClearTimer(presentTimer_);presentTimer_={};}
        if(cursorHidden_){ShowCursor(TRUE);cursorHidden_=false;}
        canvas_->Presenting(false);
        body_->Padding(16,4);body_->Spacing(12);appliedBackdrop_.clear();ApplyBackdrop();readPane_->Spacing(8);
        previewBar_->Visible(presentState_.preview);
        SetBusy(false);sidebar_->Visible(presentState_.sidebar&&!readingMode_);
        if(!presentState_.fullScreen&&fullScreen_)FullScreen();
        if(presentState_.split)SetSplit(presentState_.split,presentState_.reference);
        for(auto& reader:readers_)if(reader->window->NativeHandle())reader->window->Show(false);
        status_->Text(L"已退出演示");
    }
}
void Application::PresentCursor(){
    if(!presenting_)return;
    const auto hwnd=static_cast<HWND>(window_.NativeHandle());POINT at{};GetCursorPos(&at);const auto now=GetTickCount64();
    const bool front=GetForegroundWindow()==hwnd&&!DialogActive()&&!window_.PopupActive();
    if(at.x!=cursorX_||at.y!=cursorY_||!front){
        cursorX_=at.x;cursorY_=at.y;cursorMoved_=now;
        if(cursorHidden_){ShowCursor(TRUE);cursorHidden_=false;}
    }else if(!cursorHidden_&&now-cursorMoved_>2000){ShowCursor(FALSE);cursorHidden_=true;}
}
namespace {
std::optional<FileStamp> StampOf(const fs::path& path){
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if(path.empty()||!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data))return std::nullopt;
    return FileStamp{(static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime)<<32)|data.ftLastWriteTime.dwLowDateTime,(static_cast<uint64_t>(data.nFileSizeHigh)<<32)|data.nFileSizeLow};
}
}
void Application::StampSource(){
    pendingStamp_.reset();if(!activeDocument_)return;
    if(auto stamp=StampOf(source_))stamps_[activeDocument_->id]=*stamp;else stamps_.erase(activeDocument_->id);
}
void Application::CheckExternalChange(){
    if(smoke_||!loaded_||busy_||!activeDocument_||source_.empty()||DialogActive()||window_.PopupActive()||textEditor_.Active())return;
    const auto id=activeDocument_->id;
    const auto now=StampOf(source_);
    if(!now){pendingStamp_.reset();return;}   // 暂时不存在：其它程序可能正在替换写入，下次再看
    auto known=stamps_.find(id);
    if(known==stamps_.end()){stamps_[id]=*now;return;}
    if(*now==known->second){pendingStamp_.reset();return;}
    // 连续两次读到同一个新文件戳才处理，避免在对方写到一半时载入。
    if(!pendingStamp_||pendingStamp_->first!=id||!(pendingStamp_->second==*now)){pendingStamp_={id,*now};return;}
    pendingStamp_.reset();const auto stamp=*now;
    if(settings_.autoReload&&!info_.dirty){ReloadFromDisk(id,stamp);return;}
    // 询问等用户回到窗口再弹出。
    if(GetForegroundWindow()!=static_cast<HWND>(window_.NativeHandle())){pendingStamp_={id,stamp};return;}
    DialogSpec dialog;
    dialog.title=L"“"+name_->Text()+L"”已被其它程序修改";
    dialog.message=info_.dirty?L"磁盘上的文件已更改。重新载入会放弃此标签页中未保存的修改；也可以保留当前内容，稍后另存为。"
        :L"磁盘上的文件已更改。重新载入后停留在当前阅读位置。";
    dialog.primary={info_.dirty?L"放弃修改并重新载入":L"重新载入",{}};
    dialog.close={L"保留当前",{}};
    dialog.default_button=info_.dirty?DialogCommand::Close:DialogCommand::Primary;
    dialog.cancel_button=DialogCommand::Close;
    dialog.on_result=[this,id,stamp](DialogResult result){
        if(result==DialogResult::Primary)window_.Dispatcher().Post([this,id,stamp]{ReloadFromDisk(id,stamp);});
        else stamps_[id]=stamp;   // 保留当前：同一版本不再询问
    };
    ShowDialog(std::move(dialog));
}
void Application::ReloadFromDisk(uint64_t id,FileStamp stamp){
    if(!activeDocument_||activeDocument_->id!=id||source_.empty())return;
    if(busy_||textEditor_.Active()){pendingStamp_.reset();return;}   // 稍后的检查会再次发现
    const auto path=source_;const auto view=canvas_->CurrentView();
    Task(L"重新载入 "+path.filename().wstring(),[path,identity=CacheIdentitySink()](Engine& e,const Cancel& c){
        BindCache(e,path,[&]{const auto converted=e.converter.Convert(path,{},c);CheckCancel(c);e.document.Reload(converted.pdf);e.open=true;});identity(e.cacheIdentity);
    },[this,view]{
        StampSource();auto v=view;v.page=std::clamp(v.page,0,std::max(0,static_cast<int>(info_.pages.size())-1));
        canvas_->RestoreView(v);Page(v.page,false);thumbs_->GoTo(v.page);
        status_->Text(L"已载入磁盘上的新版本，阅读位置保持不变");
    },{},[this,id,stamp](std::wstring error){stamps_[id]=stamp;Fail(L"重新载入失败，当前内容保持不变。\n"+error);});
}
void Application::FullScreen(){
    if(DialogActive())return;auto hwnd=static_cast<HWND>(window_.NativeHandle());
    if(!fullScreen_){savedWindowStyle_=GetWindowLongPtrW(hwnd,GWL_STYLE);savedWindowPlacement_.length=sizeof(savedWindowPlacement_);if(!GetWindowPlacement(hwnd,&savedWindowPlacement_))return;MONITORINFO monitor{sizeof(monitor)};if(!GetMonitorInfoW(MonitorFromWindow(hwnd,MONITOR_DEFAULTTONEAREST),&monitor))return;
        fullScreen_=true;if(frame_)frame_->Visible(false);SetWindowLongPtrW(hwnd,GWL_STYLE,savedWindowStyle_&~WS_OVERLAPPEDWINDOW);SetWindowPos(hwnd,nullptr,monitor.rcMonitor.left,monitor.rcMonitor.top,monitor.rcMonitor.right-monitor.rcMonitor.left,monitor.rcMonitor.bottom-monitor.rcMonitor.top,SWP_NOZORDER|SWP_FRAMECHANGED);
    }else{fullScreen_=false;if(frame_)frame_->Visible(true);SetWindowLongPtrW(hwnd,GWL_STYLE,savedWindowStyle_);SetWindowPlacement(hwnd,&savedWindowPlacement_);SetWindowPos(hwnd,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_FRAMECHANGED);}
}
void Application::ToggleHeader(){
    settings_.headerHidden=!settings_.headerHidden;SetBusy(busy_);SaveSettings();
    status_->Text(settings_.headerHidden?L"已隐藏顶部操作栏 · F8 或右键菜单恢复":L"已显示顶部操作栏");
}
void Application::ToggleProps(){
    settings_.propsHidden=!settings_.propsHidden;propViewport_->Visible(mode_==1&&!settings_.propsHidden);SaveSettings();
    status_->Text(settings_.propsHidden?L"已隐藏批注属性卡 · Shift+F4 恢复":L"已显示批注属性卡");
}
void Application::ReadingMode(){
    if(!loaded_||busy_||DialogActive())return;if(textEditor_.Active()){FinishText(true,[this]{ReadingMode();});return;}
    readingMode_=!readingMode_;if(readingMode_){home_=false;Mode(0);}else sidebar_->Visible(true);SetBusy(false);status_->Text(readingMode_?L"阅读模式 · Esc 或 Ctrl+H 退出":ContextHint());
}
void Application::FilterAnnotations(){
    if(!annotList_)return;const auto filter=annotationFilter_->Text();annotRows_.clear();
    for(const auto& row:allAnnotRows_){const auto text=row.annotation.author+L" "+row.annotation.text+L" "+ui::ToolName(row.annotation.type);if(filter.empty()||StrStrIW(text.c_str(),filter.c_str()))annotRows_.push_back(row);}
    const auto sort=annotationSort_->SelectedIndex();std::stable_sort(annotRows_.begin(),annotRows_.end(),[sort](const auto& a,const auto& b){if(sort==1)return a.annotation.author<b.annotation.author;if(sort==2)return a.annotation.modified>b.annotation.modified;if(sort==3)return a.annotation.type<b.annotation.type;return a.page<b.page;});annotList_->ItemCount(annotRows_.size(),false);
}
void Application::ExportAnnotationSummary(){
    if(busy_||annotRowsLoading_)return;
    wchar_t file[32768]=L"批注摘要.txt";OPENFILENAMEW dialog{sizeof(dialog)};dialog.hwndOwner=static_cast<HWND>(window_.NativeHandle());dialog.lpstrFile=file;dialog.nMaxFile=32768;dialog.lpstrFilter=L"文本摘要\0*.txt\0";dialog.lpstrDefExt=L"txt";dialog.Flags=OFN_EXPLORER|OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT;
    if(!GetSaveFileNameW(&dialog))return;const fs::path path=file;if(RecentFiles::SamePath(path,source_)){Fail(L"不能覆盖当前 PDF 原件。");return;}
    const auto rows=annotRows_;keepSearch_=true;Task(L"导出批注摘要",[path,rows](Engine&,const Cancel& cancel){std::wstring text=L"LumenPDF 批注摘要（当前筛选结果）\r\n";for(const auto& row:rows){CheckCancel(cancel);text+=L"\r\n第 "+std::to_wstring(row.page+1)+L" 页 · "+ui::ToolName(row.annotation.type)+L" · "+row.annotation.author+L"\r\n"+row.annotation.text+L"\r\n";}
        const auto utf8=std::string("\xef\xbb\xbf")+Utf8(text);const auto temp=UniquePath(path.parent_path(),L".txt");try{WriteBytes(temp,std::vector<unsigned char>(utf8.begin(),utf8.end()));CheckCancel(cancel);AtomicReplace(temp,path);}catch(...){std::error_code error;fs::remove(temp,error);throw;}
    });
}
}

#pragma once
#include <set>
#include "canvas.h"
#include "inline_editor.h"
#include "text_format_bar.h"
#include "worker.h"
#include "document_tabs.h"
#include "glass_ui.h"
#include "glass_sheet.h"
#include "glass_menu.h"
#include "merge_progress.h"
#include "recent_files.h"
#include "recent_view.h"
#include "print_job.h"
#include "clipboard_image.h"
#include "app_settings.h"
#include "status_text.h"
#include <memory>
#include "core/signature.h"
#include <array>
#include <chrono>
#include <mutex>
#include <map>
#include <optional>
#include <lg/Window.h>
#include <lg/TextBox.h>
namespace lg {class GlassHost;}
namespace lpdf {
class SpeechPlayer;
namespace ui {class DockLayer;class DockGrip;class DockSeparator;class FadeColumn;}
std::wstring FriendlyConversionError(std::wstring error);
// 外部修改检测用的文件戳：最后写入时间 + 大小。
struct FileStamp { uint64_t time{}, size{}; bool operator==(const FileStamp&) const = default; };
class Application {
public:
    Application();
    ~Application();
    int Run(const fs::path& initial={},bool smoke=false,const fs::path& mergeFile={});
    // 右键“使用 LumenPDF 合并”转来的文件：短时间内到达的文件汇总后一次加入合并列表。
    void AcceptMerge(const fs::path& path);
    // 其它进程（再次双击 PDF）转来的打开请求；路径为空时只激活窗口。
    void AcceptExternal(const fs::path& path);
private:
    void Build();
    void ApplyIcon();
    void Mode(int);
    void ChooseTool(Tool);
    // 当前界面（主页 / 阅读 / 批注 / 页面 / 合并）的默认状态栏提示。
    std::wstring ContextHint()const;
    void SetHand(bool on);
    // v3 悬浮工具坞：按当前手型 / 框选放大 / 批注工具刷新各按钮的选中态与分组按钮图标。
    void SyncDock();
    // v3 悬浮层补充交互：工具坞拖动吸附、视图条闲置淡出、颜色快捷点、状态 toast。
    void SetDockSide(int side,bool save);
    void WakeViewBar();
    void PollViewBar();
    void SyncColorDot();
    void ShowColorPalette(bool open);
    void CheckPaletteFocus();
    void QuietTips(lg::Control& root);
    void RestoreTips();
    void QuickColor(uint32_t rgb);
    void ShowStatusToast();
    void HideStatusToast(bool immediate);
    // 工具坞分组按钮（标记 / 形状）：再次点击已选中的分组时弹出组内工具菜单。
    void ToolGroupMenu(ui::PdfButton& anchor,std::initializer_list<Tool> tools);
    void ToolKey(Tool tool);
    void CycleTool(std::initializer_list<Tool> order,Tool fallback);
    void SpaceKey(bool down,bool repeat);
    void DeleteSelectedPages();
    void ShowZoomMenu();
    void SyncSearchButtons();
    void RemoveQueueItem();
    void PageSelectionHint(size_t count);
    void Open(const fs::path&,std::wstring password={});
    // 打开过程中显示加载页，代替主页（避免“先闪主页再出文档”）。
    // animate：仅在打开任务运行时转圈。持续动画会饿死 WM_TIMER（SetTimeout 不触发），
    // 所以启动首帧只显示静态加载页，等 Open() 真正开始后台任务再旋转。
    void ShowOpening(const fs::path&,bool animate=true);
    void EndOpening();
    void OpenProgress(const OperationProgress&);   // 打开阶段进度（UI 线程）
    void ShowPageSize(int page);                    // 状态栏：当前页纸张尺寸
    void ChooseOpen();
    void Save(bool as=true,std::function<void()> after={});
    void Guard(std::function<void()> action);
    void Task(std::wstring caption,std::function<void(Engine&,const Cancel&)> work,
              std::function<void()> done={},std::function<void()> password={},std::function<void(std::wstring)> failed={},std::function<void()> cancelled={});
    void Refresh(DocumentInfo,std::vector<Annotation>,int page);
    // 拖入文件到阅读区：before = 插到该页之前（0..页数）。非 PDF 先在后台转换，全部成功后才一次性改动文档（一步撤销）。
    void InsertDroppedFiles(std::vector<fs::path> files,int before);
    void Page(int,bool scroll=false);
    void LoadAnnotations(int page,uint64_t generation,bool deferred);
    void RequestLinks(PdfCanvas* canvas,int page,uint64_t generation,bool deferred);
    void CompletePageLater(int page,uint64_t generation);
    void PagesCompleted();
    void AfterFirstPaint(uint64_t generation,std::function<void(Engine&)> job);
    void FirstPaint(uint64_t generation);
    // 秒开占位图：文档就绪后从磁盘缓存取当前页整页预览先盖上（见 PdfCanvas::Placeholder）。
    void ShowPlaceholder(bool switching=false);   // switching：切换标签页（画布每次切换都会清空重画）
    // 空闲释放内存：窗口最小化 60 s 或标签页在后台 3 min 后，释放该文档引擎的缓存（见 Document::ReleaseMemory）
    // 和画布上不可见的瓦片；切回时按需重建。
    void CheckIdle();
    // 重文件首屏之后在缩略图线程用独立文档渲染当前页整页预览（及主页缩略图）存入缓存。
    void CachePreview(const fs::path& path,int page);
    void ReleaseTiles();
    struct HoldTiles {Application& app;explicit HoldTiles(Application& a):app(a){app.holdTiles_=true;}~HoldTiles(){app.ReleaseTiles();}HoldTiles(const HoldTiles&)=delete;HoldTiles& operator=(const HoldTiles&)=delete;};
    void Select(int,int);
    void SetBusy(bool,std::wstring={});
    void Fail(std::wstring);
    void Wire(PdfCanvas*);
    void BeginText(int,Annotation,std::optional<Point> caret={});
    void FormatText(TextFormat,float);
    void FitText();
    void FinishText(bool apply,std::function<void()> after={});
    void TextChanged();
    void Annotate(int,Tool,Rect,std::vector<Point>);
    void Search();
    void SearchNextPage(int page,int total,uint64_t generation,Cancel token);
    void SearchSettings();
    void PageToolsMenu();
    void CropSelectedPages();
    void PrintOptions();
    void PrintExecute();
    void PrintPreviewStep(int delta);
    void PrintPreviewRefresh(bool render=true);
    void PrintPreviewRender();
    void StartPrinterRequest(bool preferences);
    void AcceptPrintPreview(bool closeDialog);
    void PrintPreviewSmoke(const fs::path& dir,int step,int waited=0,int seen=0);
    bool PasteShortcut();
    void RotateView(int delta);          // 临时视图旋转：delta=±90 / 180；0 = 恢复
    void ApplyViewRotation();            // 按当前视图方向真正旋转全部页面（可撤销），随后视图归零
    void RotationSmoke(const fs::path& dir,int step);
    // 框选放大 / 放大镜（zoom_tools.cpp）
    bool ZoomToolsAvailable()const;
    void ToggleZoomBox();
    void ZoomBackKey();
    void ToggleMagnifier();
    std::wstring MagnifierHint()const;
    void WireZoomTools();
    void ZoomSmoke(const fs::path& dir,int step);
    // 朗读（read_aloud.cpp）
    struct Aloud {bool active{},toEnd{},selection{};int page{-1},index{-1},skipped{};uint64_t session{},ticket{},document{};std::vector<ReadingSentence> sentences;std::wstring voice;};
    Aloud aloud_;
    std::vector<int> aloudPages_;
    std::unique_ptr<SpeechPlayer> speech_;
    SpeechPlayer& Speech();
    bool CanReadAloud()const;
    void ReadAloud(bool toEnd);
    void ReadSelection();
    void ReadPage(int page);
    void ReadFetched(int page,uint64_t ticket,std::vector<ReadingSentence> sentences,const std::wstring& error);
    void ReadSentence(uint64_t session,int index,const std::wstring& voice);
    void ReadFinished(uint64_t session);
    void ReadPause();
    void ReadSkip(int delta);
    void StopReading(bool quiet=false);
    void ReadRate(int rate);
    void ReadVoice(const std::wstring& id);
    static std::wstring RateName(int rate);
    void ReadStatus();
    void ShowReadMenu();
    void SpeechSmoke(const fs::path& dir,int step,int waited=0);
    void PasteFromClipboard(PasteIntent requested);
    void ClipboardSmoke(const fs::path& dir,int step,int waited=0);
    void Hit(int);
    void ShowPageNumber(int page);
    void GoToPageText();
    void LoadRecent();
    void RememberRecent(const fs::path&);
    void RefreshRecent();
    void Home(bool show);
    void ForgetRecent(const fs::path&);
    void Copy(int,std::optional<Rect> = {});
    void Queue(std::vector<fs::path>);
    void QueueChanged();
    void QueueSelection();
    void MoveQueue(int);
    void Merge(bool exportFile);
    void SyncQueueFields();
    void RefreshQueueRows(const MergeSnapshot* progress=nullptr);
    void ResetMergeStatus();
    void BeginMergeProgress(size_t,bool,const fs::path&);
    void UpdateMergeProgress();
    void FinishMergeProgress(MergeOutcome,std::wstring);
    void RequestCancel();
    void Props();
    void BuildAnnotationProperties();
    void ShowProperties(const Annotation&,bool existing);
    void EditNote(int,Annotation,bool retry=false);
    void EditStamp(int,Annotation);
    // 填写与签名（signature_tools.cpp）：签名库、放置签名 / 日期 / ✓ / ✗。
    struct Placement { enum Kind { None, Signature, Date, Check, Cross } kind{None}; fs::path file; std::wstring text; int width{}, height{}; };
    void SignatureMenu();
    void DrawSignature();
    void TypeSignature();
    void ImportSignature();
    void ManageSignatures();
    void StoreSignature(SignatureKind kind,const Bitmap& bitmap);
    void ArmPlacement(Placement placement);
    bool PlacePending(int page,Rect r);
    fs::path SignatureFolder()const;
    void SignatureSmoke(const fs::path& output,int step);
    void FillField(int page,FormField field);
    void EditFieldText(int page,FormField field,std::wstring draft,std::wstring error={});
    void AfterDialog(std::function<void()> action,std::function<void()> fallback={},int attempt=0);
    void ApplyField(int page,FormField field,std::wstring value,bool next);
    void ResetFormFields();
    void FormSmoke(const fs::path& output,int step);
    void EnterRedaction();
    void ExitRedaction(bool discard=false);
    void RedactionStatus(std::wstring lead);
    void AddRedactions(std::vector<RedactionMark> marks,const wchar_t* what);
    void RemoveRedaction(size_t index);
    void RedactSelection(const PdfCanvas::TextSelection& selection);
    void RedactSearchHits();
    void CheckRedactionMarks();
    void ShowRedactionDialog();
    void ExportRedaction(const fs::path& dest,RedactionOptions options,std::function<void()> after={});
    void RedactionSmoke(const fs::path& output,int step);
    void ShowCompressDialog();
    void ShowSplitDialog();
    void ShowDecorateDialog();
    void AddBookmark();
    void RenameBookmark();
    void DeleteBookmark();
    void MoveBookmark(int delta);
    void IndentBookmark(int delta);
    void ShowOutlineMenu(lg::Point point);
    void CommitOutline(std::vector<OutlineItem> items,std::wstring caption,size_t select);
    size_t OutlineSelection()const;
    void DeleteAnnotation(int,int);
    void SelectCreated(int,bool keepTool);
    void PickAnnotationColor(bool fill);
    void Backup();
    void Print();
    PrintSettings printSettings_;
    std::shared_ptr<struct PrintPreviewState> printPreview_;std::optional<PaperInfo> printPaper_;
    void SavePosition();
    bool RestorePosition();
    void FollowLink(const Link& link);
    void PushHistory();
    void Navigate(int direction);
    void CopySelection(const PdfCanvas::TextSelection& selection);
    void HighlightSelection(const PdfCanvas::TextSelection& selection);
    void ShowCanvasMenu(lg::Point point);
    void RefreshDefaultApp();
    void MakeDefault();
    void WatchDefault();
    lg::Window::TimerId defaultWatch_{};
    int defaultWatchTicks_{};
    void ToggleMergeMenu();
    void RepairShell();
    void FlushMerge();
    void ClosePreview(bool backToMerge);
    bool InPreview()const;
    void UpdateTitle();
    void SetTone(PageTone tone,bool save=true);
    void ShowToneMenu();
    void ShowPageMenu(lg::Point point,int page);
    void SidePanel(int index);
    void RebuildOutline();
    void SyncOutline(int page);
    void RequestAnnotationList();
    void LoadSettings();
    void SaveSettings();
    void ApplyLayout(int layout,bool save=true);
    void ViewSwitch(lg::Panel& parent,int bar);
    void ChooseView(int view);
    void SyncViewSwitch();
    void ShowMoreMenu();
    void ShowSettings();
    // 在线升级（update_ui.cpp）
    struct UpdateSession;
    std::shared_ptr<UpdateSession> updateSession_;
    UpdateSession& Updates();
    void ScheduleUpdateCheck();
    std::wstring UpdateMenuLabel();
    void CheckForUpdates(bool manual);
    void ShowUpdateOffer(bool manual,int attempt=0);
    void StartUpdateDownload();
    void ShowUpdateProgress();
    void ConfirmUpdateInstall(int attempt=0);
    void RunPendingUpdate();
    void ShowAbout();
    void ShowSecurityDialog();
    void ExportImages();
    void ExportText();
    void DocumentProperties();
    void EditPageLabels();
    void FullScreen();
    void ReadingMode();
    void ToggleHeader();   // F8：顶部操作栏
    void ToggleProps();    // Shift+F4：批注属性卡
    void PrintPreferences();   // 打印预览：打印机驱动首选项（#13）
    // 演示（F5）：黑底全屏逐页，隐藏全部界面，鼠标静止 2 秒自动隐藏；Esc / F5 退出并恢复原来的布局。
    void Present(bool on);
    void PresentCursor();
    void SetPaged(bool on,bool save=true);
    void SetSidebarWidth(float width,bool save);
    // 外部修改：当前文件在磁盘上被其它程序改写后询问（或按设置自动）重新载入，保持阅读位置。
    void StampSource();
    void CheckExternalChange();
    void ReloadFromDisk(uint64_t id,FileStamp stamp);
    struct PresentState {bool fullScreen{};int split{};uint64_t reference{};bool sidebar{true},preview{};};
    PresentState presentState_;
    bool presenting_{},cursorHidden_{};
    long cursorX_{},cursorY_{};
    unsigned long long cursorMoved_{};
    lg::Window::TimerId presentTimer_{};
    std::map<uint64_t,FileStamp> stamps_;
    std::optional<std::pair<uint64_t,FileStamp>> pendingStamp_;
    float sidebarWidth_{260};
    void FilterAnnotations();
    void ExportAnnotationSummary();
    bool fullScreen_{},readingMode_{},autoScroll_{};
    LONG_PTR savedWindowStyle_{};
    WINDOWPLACEMENT savedWindowPlacement_{sizeof(WINDOWPLACEMENT)};
    lg::Connection autoScrollFrame_;
    lg::Column* annotationPanel_{};
    lg::TextBox* annotationFilter_{};
    ui::Choice* annotationSort_{};
    std::vector<fs::path> Pick(bool multiple=false,const wchar_t* filter=nullptr);
    fs::path Destination(std::wstring name);
    std::vector<int> SelectedPages();
    lg::App app_;
    lg::Window window_;
    std::shared_ptr<Worker> worker_;
    // “最近打开”缩略图专用线程：不能和文档引擎共用 worker_，否则正在生成的缩略图
    // （大图纸可达数秒，且无法抢占）会挡住刚双击的文档。
    std::shared_ptr<Worker> thumbWorker_;
    // 磁盘缓存读取线程：命中的侧栏缩略图不必排在文档引擎的队列后面（引擎可能正忙于正文或补全批注）。
    std::shared_ptr<Worker> cacheWorker_;
    // 各文档与磁盘文件一致时的缓存身份（引擎线程在打开 / 保存 / 重新载入后投递，先于 Refresh 到达）。
    std::map<uint64_t,std::wstring> cacheIds_;
    std::function<void(const std::wstring&)> CacheIdentitySink();
    // 最近打开缩略图正在使用的预览文档：退出时在锁内对它调用 Document::Abort()（线程安全），
    // 任务在销毁预览文档前先在锁内注销，因此 current 始终指向存活的对象。
    struct PreviewAbort {std::mutex mutex;Document* current{};bool stopped{};};
    std::shared_ptr<PreviewAbort> previewAbort_=std::make_shared<PreviewAbort>();
    ProgressSink taskProgress_;   // 由 Open() 设置，Task() 取走：Info() 与首页阶段的进度
    struct DocumentSession {
        uint64_t id{},returnTo{};
        std::shared_ptr<Worker> worker;
        DocumentInfo info;
        std::vector<Annotation> annotations;
        fs::path source,recovery,restored;
        std::shared_ptr<TempDirectory> preview;
        size_t previewFiles{};
        std::wstring title,query,lastQuery;
        std::vector<SearchHit> hits;
        SearchOptions searchOptions;
        int page{},annotation{-1},hit{-1},mode{},side{},layout{};
        bool hand{},hideAnnotations{};
        // 空闲释放内存：进入闲置（后台标签 / 主页 / 窗口最小化）的时刻，以及本次闲置是否已释放。
        std::chrono::steady_clock::time_point idleSince{},lastActivation{},protectUntil{};
        bool memoryReleased{};
        // UI owns the token; the worker only checks its cancellation flag.
        std::shared_ptr<std::atomic_bool> idleJob,trimJob;
        void Wake(){
            if(trimJob){trimJob->store(true);trimJob.reset();}
            if(idleJob){idleJob->store(true);idleJob.reset();}
            idleSince={};memoryReleased=false;
        }
        PdfCanvas::ViewState view;
        std::vector<PdfCanvas::ViewState> back,forward;
        std::shared_ptr<std::atomic_bool> backupPending=std::make_shared<std::atomic_bool>(false);
    };
    std::vector<std::shared_ptr<DocumentSession>> documents_;
    std::shared_ptr<DocumentSession> activeDocument_;
    void ReleaseIdle(const std::shared_ptr<DocumentSession>& doc,bool active);   // 见 CheckIdle
    std::set<uint64_t> formHinted_;
    std::set<int> completing_;uint64_t completingGeneration_{};
    uint64_t paintedGeneration_{~0ull},afterPaintGeneration_{~0ull};std::vector<std::function<void(Engine&)>> afterPaint_;
    bool holdTiles_{};std::vector<std::pair<bool,std::function<void(Engine&)>>> heldTiles_;
    bool redacting_{};std::vector<RedactionMark> redactMarks_;uint64_t redactDoc_{};std::vector<PageInfo> redactGeometry_;
    std::vector<std::pair<std::shared_ptr<Worker>,fs::path>> retiredWorkers_;
    uint64_t nextDocumentId_{1};
    ui::PdfTabs* documentTabs_{};
    lg::Row* documentBar_{};
    ui::PdfButton* splitButton_{};
    DocumentSplit* splitBody_{};
    lg::Column *primaryPane_{},*referencePane_{};
    ui::TextLabel* primaryCaption_{};
    // An embedded pane and each detached reader use the same controls and document worker.
    // Only the former participates in DocumentSplit layout. Each has independent view and tile lifetime.
    struct ReferenceView {
        uint64_t id{};
        int pageCount{};
        lg::Row* tools{};
        ui::PdfButton* title{};
        lg::TextBox* page{};
        ui::TextLabel* count{};
        PdfCanvas* canvas{};
        std::shared_ptr<std::atomic_uint64_t> generation=std::make_shared<std::atomic_uint64_t>(1);
        lg::GlassHost* host{};
        ui::MenuHost menus;
        std::unique_ptr<lg::Window> window;
    };
    ReferenceView reference_;
    std::vector<std::unique_ptr<ReferenceView>> readers_;
    bool syncingTabs_{},switchingDocuments_{},openDrainScheduled_{};
    int splitMode_{},pendingSplitMode_{};
    bool sidebarBeforeSplit_{};
    std::deque<fs::path> pendingOpen_;
    std::shared_ptr<DocumentSession> FindDocument(uint64_t id)const;
    void CaptureDocument();
    void TrimColdStores();
    bool BeginDocument();
    void NewDocument();
    void ActivateDocument(uint64_t id);
    void CycleDocument(int direction);
    void CloseDocument(uint64_t id);
    void DropDocument(uint64_t id);
    void SyncDocumentTabs();
    void ConfirmWorkspaceExit();
    void ConfirmWorkspaceExitAt(std::vector<uint64_t> ids,size_t index);
    void OpenFiles(std::vector<fs::path> files);
    void DrainOpenFiles();
    void ShowSplitMenu();
    void SetSplit(int mode,uint64_t reference=0);
    void BuildReference(ReferenceView& view,lg::Column& pane);
    void LoadReference(ReferenceView& view,uint64_t id,bool preserve=false);
    void SaveReferencePosition(ReferenceView& view);
    void ChooseReference(ReferenceView& view);
    void SwapReference(ReferenceView& view);
    void WireReference(ReferenceView& view);
    void CopyReference(uint64_t id,PdfCanvas::TextSelection selection);
    bool IsReference(uint64_t id)const;
    void OpenReaders(bool acrossDisplays);
    bool CreateReader(const RECT& work,bool fill,uint64_t id);
    void CloseReaders();
    void ApplyReaderTheme(ReferenceView& view);
    void WorkspaceSmokeTick();
    int workspaceSmokeStage_{},workspaceSmokeTicks_{},workspaceSmokeExit_{};
    uint64_t smokeDocumentA_{},smokeDocumentB_{};
    InlineEditor textEditor_;
    TextFormatBar textFormatBar_;
    TextFormat defaultTextFormat_;
    std::optional<Annotation> textDraft_,textOriginal_;
    int textPage_{};
    bool textSync_{},textGeometryChanged_{};
    float textMinHeight_{24};
    ui::PdfButton *finishText_{},*cancelText_{},*editText_{},*deleteText_{};
    std::shared_ptr<std::atomic_bool> alive_=std::make_shared<std::atomic_bool>(true);
    std::shared_ptr<std::atomic_uint64_t> generation_=std::make_shared<std::atomic_uint64_t>(1);
    Cancel cancel_;
    DocumentInfo info_;
    std::vector<Annotation> annotations_;
    std::vector<MergeInput> queue_;
    struct MergeRowView {InputFileKind kind{InputFileKind::Other};std::wstring title,secondary;bool failed{};};
    std::vector<MergeRowView> queueRows_;
    ptrdiff_t queueSelection_{-1};
    std::shared_ptr<MergeProgressState> mergeProgress_;
    lg::Connection mergeFrame_;
    float mergeFrameDelay_{};
    uint64_t mergeStarted_{},mergeElapsed_{},mergeRevision_{~uint64_t{}};
    bool mergeRunning_{},mergeCancelling_{},mergeExport_{};
    fs::path mergeOutput_;
    lg::Row* mergeBody_{};
    lg::Column* mergeProgressPanel_{};
    ui::TextLabel *mergeTitle_{},*mergeFileLabel_{},*mergeDetailLabel_{},*mergeElapsedLabel_{};
    ui::Bar* mergeProgressBar_{};
    ui::PdfButton *addFiles_{},*mergeCancel_{};
    std::vector<SearchHit> hits_;
    SearchOptions searchOptions_{false,false,true,false};
    Cancel searchCancel_;
    ui::VList* searchResults_{};
    lg::Column* searchPanel_{};
    fs::path source_,recoveryRoot_,recoveryFile_,restoredFile_;
    std::shared_ptr<TempDirectory> preview_;
    int mode_{},page_{},annotation_{-1},hit_{-1};
    bool busy_{},closing_{},loaded_{},queueUpdating_{},smoke_{};
    lg::Column *welcomePane_{},*propEditor_{},*propEmpty_{};
    lg::Column* openingPane_{};
    ui::TextLabel *openingTitle_{},*openingDetail_{};
    ui::Spin* openingRing_{};
    ui::Bar* openingBar_{};
    ui::TextLabel* pageSize_{};
    bool opening_{};
    // 打开耗时诊断（写入运行日志）：文档就绪、首屏图块显示。
    std::chrono::steady_clock::time_point openStarted_{};bool firstPaintPending_{};
    long OpenElapsedMs()const{return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-openStarted_).count());}
    lg::Control* propViewport_{};
    ui::PdfButton* imageRotate_{};
    ui::PdfButton *previewButton_{},*exportButton_{},*queueUp_{},*queueDown_{},*queueRemove_{};
    lg::Column *readPane_{},*mergePane_{},*properties_{};
    // v3：tools_ 是叠在画布上的悬浮层（穿透容器）；readerTools_ = 右上搜索卡，annotationTools_ = 工具坞里的批注工具组，
    // pageTools_ = 页面模式顶部居中的页面操作卡。
    lg::Panel *tools_{},*readerTools_{},*annotationTools_{},*pageTools_{};
    lg::Row* header_{};
    lg::Column *rail_{},*dock_{};   // 左侧模式栏、左侧悬浮工具坞
    lg::Row* textBar_{};
    lg::Window::TimerId spotlightResume_{};
    lg::GlassHost* glassHost_{};      // 液态玻璃宿主：工作区根（彩色背景，演示时换纯黑）
    lg::WindowFrame* frame_{};        // 玻璃标题栏（代替 LUMEN 标题栏：背景一直铺到窗口顶）
    ui::PdfButton* themeButton_{};
    lg::Control* frameSpacer_{};
    lg::Column* body_{};
    ui::Sheet* sheet_{};
    ui::MenuHost menus_;               // 玻璃菜单（整个界面包在一个 lg::ContextArea 里）           // 标题栏以下的整块界面（演示时去掉边距）
    std::wstring frameTitle_;   // 没有文档标签时把明暗切换推到右侧    // 标题栏右侧：浅色 / 深色切换
    bool dark_{};                     // 当前界面明暗（设置 theme：0 跟随系统 1 浅色 2 深色）
    void ApplyTheme();
    // 界面背景（background_picker.cpp）：动态树苗 / 内置图片 / 本机图片；选择器预览期间 previewBackground_ 优先。
    void ApplyBackdrop();
    void ShowBackgroundPicker();
    std::optional<std::string> previewBackground_;
    std::string appliedBackdrop_;     // 已交给玻璃宿主的背景（相同则不重设，免得重复解码大图）
    bool backdropWarned_{};           // “找不到背景图片”只提示一次
    // 玻璃对话框（ui::Sheet，GlassHost 最上层）：与 LUMEN 的同名窗口方法语义一致。
    void ShowDialog(lpdf::DialogSpec spec,float width=0);
    void CloseDialog();
    bool DialogActive()const;
    void Confirm(std::wstring_view title,std::wstring_view message,std::function<void(bool)> then,std::wstring_view ok={},std::wstring_view cancel={});
    void Alert(std::wstring_view title,std::wstring_view message);
    void Prompt(std::wstring_view title,std::wstring_view message,std::function<void(std::optional<std::wstring>)> then,std::wstring_view placeholder={});
    bool SystemDark()const;
    ui::DockLayer* dockLayer_{};       // 工具坞所在穿透层（决定停靠边，拖动时平移绘制）
    ui::DockGrip* dockGrip_{};
    std::vector<ui::DockSeparator*> dockSeparators_;
    lg::StackPanel *rightLayer_{},*topLayer_{};
    lg::StackPanel *colorPalettes_[2]{},*dockGroup_{};   // 色板：[0] 在坞前（停右 / 底），[1] 在坞后（停左 / 顶）
    bool colorOpen_{};
    std::vector<lg::Connection> paletteFocus_;
    std::vector<std::pair<lg::Control*,std::wstring>> quietTips_;   // 暂时清掉的提示（控件, 原文字）
    long quietTipsAt_[2]{};
    ui::ColorDot* colorDot_{};
    int dockSide_{0};                  // 0 左 1 右 2 顶 3 底
    ui::FadeColumn* viewLayer_{};      // 底部视图条外层：闲置时淡到 35%
    lg::Window::TimerId viewIdleTimer_{};
    std::chrono::steady_clock::time_point viewWoken_{};
    // 状态 toast：[0] 叠在画布底部（阅读 / 批注 / 页面），[1] 叠在工作区底部（主页 / 合并）。
    struct StatusToast {ui::FadeColumn* layer{};lg::Panel* card{};ui::TextLabel* text{};ui::PdfButton* cancel{};};
    std::array<StatusToast,2> toasts_{};
    lg::Window::TimerId toastTimer_{};            // 页内编辑文字时顶部居中的“完成 / 取消”卡片
    ui::PdfButton *selectButton_{},*zoomBoxButton_{},*markupButton_{},*shapeButton_{},*printButton_{},*copyPageButton_{};
    std::wstring windowTitle_{L"LumenPDF"};   // 完整窗口标题（任务栏 / Alt+Tab）；标签显示在标题栏时标题栏本身不再重复文件名
    PdfCanvas *canvas_{},*thumbs_{};
    ui::VList *outline_{},*queueList_{};
    ui::StatusText* status_{};
    ui::TextLabel *name_{},*pageLabel_{},*propLabel_{},*mergeStatus_{},*hitLabel_{},*titleSep_{},*pageHint_{};
    ui::PdfButton *zoomButton_{},*prevHit_{},*nextHit_{};
    std::wstring lastQuery_;
    lg::TextBox* pageBox_{};
    RecentFiles recent_;
    ReadingPositions positions_;
    std::vector<PdfCanvas::ViewState> back_,forward_;
    std::wstring statusBeforeLink_,linkStatus_;
    ui::PdfButton* defaultApp_{};
    ui::VTree* outlineTree_{};
    lg::Row* outlineBar_{};
    ui::VList* outlineEdit_{};
    ui::PdfButton* outlineArrange_{};
    bool outlineArranging_{};
    void TextDialog(std::wstring title,std::wstring message,std::wstring initial,std::wstring action,std::function<void(std::wstring)> then);
    ui::VList* annotList_{};
    ui::SideTabs* sideTabs_{};
    ui::PdfButton* toneButton_{};
    ui::TextLabel* dirtyMark_{};
    struct AnnotationRow {int page{};Annotation annotation;};
    std::vector<AnnotationRow> annotRows_,allAnnotRows_;
    uint64_t annotRowsGeneration_{~uint64_t{}};
    bool annotRowsLoading_{},outlineSync_{};
    int sidePanel_{};
    std::optional<std::pair<int,int>> pendingSelect_;
    PageTone tone_{PageTone::Normal};
    fs::path settingsFile_;
    AppSettings settings_;
    ui::PdfButton* viewButtons_[2][3]{};  // [阅读工具栏, 页面工具栏][单页, 双页, 网格]
    int lastSpread_{1};
    ui::PdfButton* moreButton_{};
    std::vector<fs::path> pendingMerge_;
    bool mergeFlushScheduled_{};
    ui::TextLabel* defaultHint_{};
    lg::Row* previewBar_{};
    ui::TextLabel* previewText_{};
    size_t previewFiles_{};
    RecentView* recentView_{};
    lg::TextBox* recentFilter_{};
    ui::TextLabel* recentCount_{};
    ui::PdfButton *homeButton_{},*clearRecent_{};
    bool home_{};
    lg::Row* viewGroup_{};
    bool keepSearch_{};
    // 下一次 Task 结束时，批注极多的当前页不同步读批注（仅打开文档时设置，见 Task）。
    bool lazyAnnotations_{};
    lg::TextBox *search_{},*content_{},*size_{},*opacity_{},*range_{},*password_{};
    ui::Choice *encoding_{},*office_{};
    lg::Column *fontGroup_{},*colorGroup_{},*strokeGroup_{},*fillGroup_{},*arrowGroup_{},*contentGroup_{};
    ui::TextLabel *propHint_{};
    lg::TextBox *color_{},*fillColor_{},*lineWidth_{};
    ui::Choice *lineStyle_{},*startEnding_{},*endEnding_{};
    ui::Check *fill_{};
    ui::PdfButton *applyProps_{};
    std::vector<std::pair<ui::ColorSwatch*,uint32_t>> colorButtons_;
    Tool currentTool_{Tool::Select},lastMarkup_{Tool::Highlight},lastDrawing_{Tool::Rectangle},lastShape_{Tool::Rectangle};
    ui::PdfButton* handButton_{};
    lg::Row* sidebar_{};         // 侧栏外壳（内容列 + 拖动条），显示 / 隐藏作用于整体
    lg::Column* sideColumn_{};   // 侧栏内容列，宽度由拖动条或设置决定
    lg::Row* footer_{};
    std::array<AnnotationStyle,ToolCount> toolStyles_{};
    std::array<float,ToolCount> toolOpacities_{1,1,1,.45f,1,1,1,1,1,1,1,1,.9f};
    float defaultFont_{12};
    ui::Check *a4_{},*bookmarks_{};
    ui::PdfButton *undo_{},*redo_{},*save_{},*cancelButton_{};
    std::vector<ui::RailButton*> modes_;
    std::vector<std::pair<ui::PdfButton*,Tool>> toolButtons_;
    Placement placement_;
    ui::PdfButton* signButton_{};
};
}

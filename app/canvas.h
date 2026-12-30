#pragma once
#include "core/document.h"
#include "page_tone.h"
#include <lg/Control.h>
#include <lg/Core.h>
#include <lg/Kit.h>
#include <d2d1_3.h>
#include <wrl/client.h>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
namespace lpdf {
struct TileKey {
    int page{}, scale{}, x{}, y{};
    int hidden{-1};          // 渲染时隐藏的批注 id（-1 为不隐藏）
    uint64_t generation{};   // 文档版本；旧版本瓦片在新瓦片到达前继续作为底图
    bool textLayer{};
    bool motionPreview{};
    auto operator<=>(const TileKey&) const = default;
};
struct TileRequest { TileKey key; float scale{}; Rect clip; uint64_t generation{}; RenderCancelToken cancelled; int hiddenAnnotation{-1}; PageTone tone{PageTone::Normal}; };
// 拖动预览：请求单个批注的外观位图。from/type 记录发起时的原始几何，避免落下后本地乐观更新造成偏移。
struct SpriteRequest { int page{-1}, id{-1}; float scale{}; uint64_t generation{}; Rect from; Tool type{}; };
// fromStart / toEnd：跨页选择的整页端点；snap：1 双击选词、2 三击选段（引擎先吸附，再按吸附后的起止点取高亮）。
struct HighlightRequest { int page{-1}; Point start,end; uint64_t generation{}; Cancel cancelled; bool fromStart{},toEnd{}; int snap{}; };
// 在引擎线程上解析高亮请求；吸附时改写 request 的起止点，回到界面后成为选择本身。
inline std::vector<Quad> ResolveHighlight(Document& document,HighlightRequest& request){
    if(request.snap){
        const auto range=document.SnapSelection(request.page,request.start,request.snap==2?SnapUnit::Paragraph:SnapUnit::Word);
        if(!range)return {};
        request.start=range->first;request.end=range->second;
    }
    return document.HighlightQuads(request.page,request.start,request.end,request.fromStart,request.toEnd);
}
class PdfCanvas final : public lg::Panel {
public:
    enum class View { Reading, Thumbnails, Pages };
    explicit PdfCanvas(View view=View::Reading);
    void DocumentPages(std::vector<PageInfo> pages,uint64_t generation);
    void Display(View view);
    void EditingTool(Tool tool);
    void DrawingStyle(AnnotationStyle style,float opacity){drawing_style_=style;drawing_opacity_=opacity;Invalidate();}
    void AcceptHighlight(HighlightRequest,std::vector<Quad>);
    std::function<void(HighlightRequest)> request_highlight;
    std::function<void(int,int)> delete_annotation;
    // provisional：正文先行的临时画面（批注稍后补上），不能据此撤掉占位图。
    void AcceptTile(TileRequest request,Bitmap bitmap,bool provisional=false,bool fast=false);
    void FailTile(TileKey key);
    // 秒开占位图：缓存的整页预览盖在该页上，直到本页当前版本的瓦片全部到齐且都不是临时画面为止；
    // 布局、色调、瓦片重置或页面重排时一并丢弃。文档被编辑时由调用方 DropPlaceholders()。
    void Placeholder(int page,Bitmap bitmap);
    void DropPlaceholders();
    // 空闲释放内存：只保留当前需要的瓦片（屏幕上可见区域、当前比例与版本，恢复窗口时立即可见），
    // 其余瓦片、放大镜局部图与占位图全部丢弃；之后按需重新请求。
    void ReleaseHiddenTiles();
    // 正文先行补全后画面不变（临时画面就是最终画面）：把该页当前版本的临时瓦片转正，占位图随之可以撤掉。
    void ConfirmTiles(int page);
    bool HasPlaceholder(int page)const{return placeholders_.contains(page);}
    void AcceptTextLayer(int page,uint64_t generation,const std::vector<Annotation>& annotations);
    void AcceptSprite(SpriteRequest request,Sprite sprite);
    void GoTo(int page);
    void Zoom(float multiplier);
    void FitPage();
    // 视图中央对应的页面坐标（页面可能不在中央：调用方自行限制到页面范围内）。
    Point ViewCenter(int page)const{return PagePoint(page,{absolute_.w*.5f,absolute_.h*.5f});}
    void FitWidth();
    void ActualSize();
    // 翻页：整页适配时一次一页，其它缩放下跳到上一页/下一页顶部。
    void StepPage(int direction);
    enum class Fit { None, Page, Width };
    Fit FitMode()const noexcept{return fit_;}
    float ActualZoom()const;
    std::function<void(float)> zoom_changed;
    void FocusText(int page,Rect bounds);
    void RepositionEditor(){PlaceEditor();}
    void Draft(std::optional<Annotation> value,int page=-1);
    std::function<void(int,int,Point)> edit_text;
    std::function<void()> commit_text;
    lg::Point ClientPoint(int page,Point p)const{auto r=ScreenRect(page,{p.x,p.y,0,0});return {r.x,r.y};}
    std::function<void(lg::Rect,lg::Rect,float,float)> editor_layout;
    std::function<void(Rect,bool)> draft_resized;
    void Selection(int page,std::vector<Annotation> annotations,int selected=-1);
    void SearchHighlight(std::optional<SearchHit> hit);
    // 全部搜索结果淡色标出，current 为当前结果（加深并描边）。
    void SearchResults(std::vector<SearchHit> hits,int current,bool reveal=true);
    void SelectedPages(std::vector<int> pages);
    std::vector<int> SelectedPages()const{return selected_pages_;}
    int CurrentPage()const{return current_page_;}
    float ZoomValue()const{return ActualZoom();}
    void Editable(bool value){editable_=value;}
    std::function<void(TileRequest)> request_tile;
    std::function<void(SpriteRequest)> request_sprite;
    std::function<void(int)> page_changed;
    // 页面视图：选中集合变化（单击 / Ctrl / Shift / Ctrl+A）与 Delete 删除选中页。
    std::function<void(size_t)> pages_selected;
    std::function<void()> delete_pages;
    std::function<void(int,Tool,Rect,std::vector<Point>)> create_annotation;
    std::function<void(int,Annotation)> update_annotation;
    std::function<void(int,int)> select_annotation;
    std::function<void(int,int)> reorder_page;
    // 网格拖动重排（页面视图与侧栏缩略图）：order[新位置]=原页码；selected / current 为移动后的选中页与当前页。
    // 返回 false 表示未接受（例如正忙），页面平滑退回原位。
    std::function<bool(std::vector<int>,std::vector<int>,int)> reorder_pages;
    // 另一视图发起重排时，本视图先按新顺序重映射页面、瓦片与选择：文档更新到达前不闪旧内容。
    void PreviewOrder(const std::vector<int>& order);
    void ResetTiles();
    void HideAnnotations(bool hide);
    bool AnnotationsHidden()const{return hide_annotations_;}
    void AutoScroll(float pixels){if(view_==View::Reading)Scroll(pixels,false);}
    bool PageDragging()const noexcept{return page_drag_.active;}
    void CancelPageDrag(){EndPageDrag(false);}
    // 页面视图：双击缩略图在阅读视图中打开。
    std::function<void(int)> open_page;
    // 页面视图缩略图大小（Ctrl+滚轮）。
    void GridZoom(float factor);
    std::function<void(std::vector<fs::path>)> files_dropped;
    // 拖入文件到阅读 / 批注 / 页面网格视图：悬停时在页与页之间显示插入线（连续阅读为横线，双页对开与网格为竖线），
    // 松手后以 before（插到该页之前，0..页数）回调。按住 Shift 松手、或未设置本回调时仍走 files_dropped（新标签打开）。
    // LUMEN 的 OnFileDrop 不带坐标，所以由 native_window 提供 HWND，画布自己用 GetCursorPos 换算光标位置。
    std::function<void(std::vector<fs::path>,int)> files_insert;
    std::function<void*()> native_window;
    // 画布局部坐标 → 拖入文件的插入点（0..页数，-1 = 无页面）；line 返回插入线（内容坐标）。公开以便测试。
    int FileInsertPoint(lg::Point local,lg::Rect* line=nullptr)const;
    std::function<void(int,Rect)> text_selection;
    // 阅读视图的文字选择：拖动时按文字流高亮，松手后保留；Ctrl+C 或右键复制。Alt 拖动为区域复制。
    // 可以跨页拖动（拖到上下边缘自动滚动）；双击选词，三击选段。
    // page/start 为起点（按下处），endPage/end 为终点；spans 按页序列出每页的范围：
    // 跨页时首页取到页尾、末页从页首取、中间页整页。quads 为起点页的高亮（单页选择时即全部）。
    struct TextSpan {int page{-1};Point start,end;bool fromStart{},toEnd{},ready{};std::vector<Quad> quads;};
    struct TextSelection {int page{-1};Point start,end;std::vector<Quad> quads;int endPage{-1};std::vector<TextSpan> spans;};
    const TextSelection& Selected()const{return text_selection_;}
    bool HasTextSelection()const;
    void ClearTextSelection();
    std::function<void(TextSelection)> copy_selection;
    std::function<void(TextSelection)> selection_changed;
    // 页面链接：可见页按需请求；悬停显示目标，单击跳转或打开外部地址。
    std::function<void(int,uint64_t)> request_links;
    void AcceptLinks(int page,uint64_t generation,std::vector<Link> links,std::vector<FormField> fields={});
    // 表单：单击可填写字段（或未签名的签名域）时回调；字段随链接一起按页请求、随文档代号失效。
    std::function<void(int,FormField)> activate_field;
    // 涂黑模式：拖动框选新增标记（redact_add），单击 / Delete 删除标记（redact_remove），Esc 退出（redact_escape）。
    // 标记由应用层持有并通过 RedactMarks 同步；画布只负责显示与命中。
    std::function<void(int,Rect)> redact_add;
    std::function<void(size_t)> redact_remove;
    std::function<void()> redact_escape;
    void RedactMode(bool on){redact_mode_=on;redact_drag_.reset();redact_hover_=-1;Invalidate();}
    bool RedactMode()const{return redact_mode_;}
    void RedactMarks(std::vector<RedactionMark> marks){redact_marks_=std::move(marks);redact_hover_=-1;Invalidate();}
    void HighlightFields(bool on){highlight_fields_=on;Invalidate();}
    bool HighlightFields()const{return highlight_fields_;}
    lg::Rect FieldScreenRect(int page,Rect r)const{return page>=0&&page<static_cast<int>(layout_.size())?ScreenRect(page,r):lg::Rect{};}
    // 把页内区域滚动到视口上部（已可见时不动）。
    void RevealRect(int page,Rect r);
    std::function<void(const Link*)> link_hover;
    std::function<void(Link)> activate_link;
    std::function<void(lg::Point)> context_menu;
    std::function<void(int)> navigate;   // Alt+←/→：返回/前进
    // 页面配色（显示层）。切换后重新请求瓦片，旧配色的瓦片不再作为底图。
    // 双页（对开）阅读：cover=true 时首页单独成行（书籍排版）。只影响阅读视图。
    void Spread(bool on,bool cover=true);
    bool Spread()const noexcept{return spread_;}
    bool SpreadCover()const noexcept{return spread_cover_;}
    void Tone(PageTone tone);
    PageTone Tone()const noexcept{return tone_;}
    // 右键：阅读视图为文字/链接菜单；页面与缩略图视图先选中光标下的页面。第二个参数为光标下页码（-1 为空白）。
    std::function<void(lg::Point,int)> page_menu;
    // 阅读位置：页码 + 页内偏移（页面坐标）+ 缩放方式，缩放变化后仍指向同一位置。
    struct ViewState {int page{};float offset{};Fit fit{Fit::Page};float zoom{1};int rotation{};};
    // 临时视图旋转（顺时针 0 / 90 / 180 / 270°）：只改变阅读视图的显示，不改文件；页面视图与缩略图不受影响。
    void ViewRotation(int degrees);
    int ViewRotation()const{return rotation_;}
    std::function<void()> rotated_edit_blocked;   // 旋转视图中尝试编辑文字（行内编辑器无法旋转）
    // 框选放大（Acrobat 的 Z）：进入后在页面上拖一个框，松开即放大到该区域；单击 = 以该点放大 2 倍；Esc 取消。一次性。
    void ZoomBox(bool on);
    bool ZoomBoxActive()const noexcept{return zoom_box_;}
    std::function<void(bool)> zoom_box_changed;
    std::function<void(float)> box_zoomed;        // 框选放大完成后的实际缩放
    void ZoomToRect(lg::Rect local);          // 把画布局部坐标中的矩形放大到铺满视口并居中（记入可返回的历史）
    bool ZoomBack();                              // 回到最近一次框选前的缩放与位置
    bool CanZoomBack()const noexcept{return !zoom_back_.empty();}
    // 放大镜：跟随指针的局部放大，高分辨率单独渲染；不影响任何工具操作。Alt+滚轮调整倍率。
    void Magnifier(bool on);
    bool MagnifierActive()const noexcept{return lens_on_;}
    float MagnifierFactor()const noexcept{return lens_factor_;}
    void MagnifierFactor(float factor);
    void MagnifierAt(lg::Point local){lens_point_=local;lens_inside_=true;RequestLens();Animate();Invalidate();}   // 自动化/冒烟用
    std::function<void(bool)> magnifier_changed;
    bool MagnifierRendered()const noexcept{return lens_tile_.has_value();}
    // 朗读跟读：高亮当前句（页面坐标的逐行框）；follow 时句子不在视口内就滚过去。page<0 清除。
    void SpeechHighlight(int page,std::vector<Rect> boxes,bool follow);
    int SpeechPage()const noexcept{return speech_page_;}
    ViewState CurrentView()const;
    void RestoreView(ViewState state);
    // 预设显示缩放（DPI/96）：画布首次绘制前也按真实清晰度请求图块，不先按 100% 白画一遍。只改缩放，不发请求。
    void DisplayScale(float scale){if(std::isfinite(scale)&&scale>0)dpi_=scale;}
    void GoToPoint(int page,float y);
    // 手型工具（与 Acrobat 相同）：H 常驻，按住空格临时启用，中键拖动也可平移。拖动同时平移纵向与横向。
    void HandTool(bool on){hand_tool_=on;if(!on)panning_=false;Invalidate();}
    // #8 单手操作（设置里开启）：右键拖动平移、按住右键滚轮缩放；右键原地单击仍弹出菜单。
    void RightMouseNav(bool on){right_nav_=on;if(!on&&right_pan_){right_pan_=false;panning_=false;}}
    // 翻页模式（非连续）：一次只显示当前一页（双页时一对），滚动到页边后整页翻过，PageDown 不会出现半页。
    void Paged(bool on);
    bool Paged()const noexcept{return paged_;}
    // 演示模式：黑底、整页居中、无边框与滚动条；单击 / 滚轮 / 方向键 / 空格翻页，右键上一页。
    void Presenting(bool on);
    void Dark(bool on){dark_=on;}         // 外壳明暗：决定阅读井、滚动条与缩略图标签的颜色
    bool Presenting()const noexcept{return presenting_;}
    std::function<void()> exit_presentation;
    bool HandTool()const noexcept{return hand_tool_;}
    void SpaceHeld(bool down){if(space_held_!=down){space_held_=down;Invalidate();}}
    bool Panning()const noexcept{return panning_;}
    // 页面网格顶部让位：返回浮在画布上方的玻璃卡（页面工具 / 合并预览条）占去的高度，首行缩略图从其下方开始排。
    std::function<float()> grid_top;
    void RefreshLayout(){LayoutPages();Invalidate();}
protected:
    lg::Size Measure(lg::Size available,const lg::Theme&) override;
    void Arrange(const lg::Rect&) override;
    void Prepare(lg::Painter&) override;
    void Draw(lg::Painter&,const lg::Theme&) override;
    bool OnAnimate(float dt) override;
    bool OnWheel(float delta) override;
    void OnMouseLeave() override;
    lg::CursorShape CursorAt(lg::Point) const override;
    bool CanPan() const noexcept override{return !draft_&&!scrollbar_drag_&&!moving_&&!page_drag_.active&&tool_==Tool::Select&&view_!=View::Pages&&!zoom_box_;}
    void PanBy(float,float dy) override{dragging_=false;Scroll(-dy,false);}
    void PanFling(float,float vy) override{Scroll(-vy*.20f);}

    bool OnHWheel(float delta) override;
    bool OnKey(uint32_t key) override;
    void OnMouseDown(lg::Point,uint32_t) override;
    void OnMouseMove(lg::Point,uint32_t) override;
    void OnMouseUp(lg::Point,uint32_t) override;
    void OnMouseDoubleClick(lg::Point) override;
    bool Focusable()const noexcept override{return true;}
    bool AcceptsFileDrop()const noexcept override{return true;}
    std::vector<std::wstring> FilterFileDrop(std::vector<std::wstring> paths)const override{return paths;}
    void OnFileDrop(std::vector<std::wstring>) override;
    void OnFileDrag(bool over) override;
    bool ShowContextMenu(lg::Point window_dip) override;
    bool PrefersDragOverPan()const noexcept override{return scrollbar_drag_||moving_.has_value()||page_drag_.active||tool_!=Tool::Select||view_==View::Pages||zoom_box_;}
private:
    friend struct CanvasTestAccess;
    struct Layout {lg::Rect rect;float scale{};std::wstring label;int row{-1};};
    struct Tile {TileRequest request;Bitmap pixels;Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;bool provisional{};};
    struct Cover {Bitmap pixels;Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;};
    std::map<int,Cover> placeholders_;
    void DropCoverIfComplete(int page);   // 本页当前版本瓦片全部到齐且都不是临时画面时撤掉占位图
    // 拖动中的批注外观：跟随鼠标绘制，瓦片同步隐藏原位内容，落下后保留到新瓦片到达为止。
    struct Ghost {SpriteRequest request;Sprite sprite;Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;};
    struct Settle {int page{-1},id{-1};Rect to;uint64_t generation{};unsigned long long deadline{};};
    void LayoutPages();
    void RequestVisible();
    void LayoutSpread();
    void FinishLayout(float height);
    void TrimTiles();
    int Hidden(int page)const;
    float TileScale(int page)const;
    void BeginGhost(int page,const Annotation&);
    void DrawGhost(lg::Painter&,int page)const;
    int Hit(lg::Point)const;
    Point PagePoint(int,lg::Point)const;
    int Rot()const{return view_==View::Reading?rotation_:0;}
    float DisplayWidth(const PageInfo& p)const{return Rot()%180?p.height:p.width;}
    float DisplayHeight(const PageInfo& p)const{return Rot()%180?p.width:p.height;}
    lg::Point Local(int page,Point p)const;   // 页面坐标 → 页面显示框内的偏移（含旋转）
    int PageHandle(int screenHandle)const;       // 屏幕上的控制点序号 → 页面坐标系中的序号
    lg::Rect ScreenRect(int,Rect)const;
    void Scroll(float,bool smooth=true,int notches=0);
    void UpdateViewport(bool verticalStep=false);
    float ScrollDirtyLeft()const;
    lg::Rect ScrollThumb()const;
    int HandleAt(const Annotation&,lg::Point)const;
    void PlaceEditor();
    void DrawSelection(lg::Painter&,const Annotation&,bool hover=false)const;
    void DrawVector(lg::Painter&,int,const Annotation&)const;
    void PrepareTextLayers(lg::Painter&);
    void DrawTextLayer(lg::Painter&,int);
    void ZoomTo(float actual);
    void RequestHighlight();
    const Link* LinkAt(int page,Point p)const;
    const FormField* FieldAt(int page,Point p)const;
    void ApplyView(const ViewState& state);
    // —— 翻页模式 / 演示模式 ——
    bool paged_{},presenting_{},dark_{true};
    unsigned long long flip_tick_{};
    int page_direction_{1};
    bool wheel_motion_{};
    bool PagedActive()const noexcept{return (paged_||presenting_)&&view_==View::Reading&&!layout_.empty();}
    void RowRange(int row,float& lo,float& hi)const;   // 当前一屏（行）允许的滚动范围
    void PagedClamp();
    bool FlipRow(int direction,bool toTop);
    float PadTop()const noexcept{return presenting_?absolute_.h:16.0f;}
    float RowGap()const noexcept{return presenting_?absolute_.h:24.0f;}
    // —— 文字选择：跨页、双击 / 三击吸附 ——
    int PageNear(lg::Point local)const;
    void UpdateSpans();
    void RequestSpans();
    void ExtendSelection(lg::Point local);
    void SnapSelect(int page,Point p,int unit);
    std::set<int> span_requested_;
    lg::Point select_mouse_{};
    unsigned long long double_tick_{},triple_tick_{};
    lg::Point double_local_{};
    // —— 网格（页面视图 / 侧栏缩略图）拖动重排 ——
    // 拖起的页面浮起跟手；其余页面按预览顺序平滑让位；松手后浮起的页面飞入空位。
    // 所有位移、浮起、悬停与滚动使用同一条缓动（kMotion），动效一致。
    struct PageDrag {bool active{};std::vector<int> group;int grabbed{-1};int insert{};lg::Point grab{},mouse{};};
    bool Grid()const noexcept{return view_!=View::Reading;}
    lg::Rect PageRect(int page)const;
    bool InDragGroup(int page)const;
    bool Lifted(int page)const;
    std::vector<int> DragOrder(int insert)const;
    int DropIndex(lg::Point content)const;
    void BeginPageDrag();
    void UpdatePageDrag();
    void EndPageDrag(bool commit);
    void DrawPageTiles(lg::Painter&,int page,bool& loading);
    void DrawGridChrome(lg::Painter&,int page,const lg::Rect& r,bool lifted)const;
    PageDrag page_drag_;
    // —— 拖入文件的插入定位 ——
    bool CanInsertFiles()const noexcept{return files_insert&&view_!=View::Thumbnails&&!presenting_&&!pages_.empty()&&layout_.size()==pages_.size();}
    bool CursorLocal(lg::Point& local)const;
    void UpdateFileDrag();
    void DrawFileInsert(lg::Painter&)const;
    bool file_drag_{};int file_insert_{-1};lg::Rect file_line_{};
    std::vector<int> order_;            // 显示顺序（拖动中为预览顺序）；空 = 原顺序
    std::vector<lg::Rect> shown_;    // 网格中每页的当前显示位置（内容坐标），缓动逼近 layout_
    std::map<int,float> hover_mix_;     // 只跟踪悬停中和正在淡出的页
    std::vector<int> lifted_;           // 浮起层：拖动中与落下飞入过程中的页面
    float lift_{};
    bool motion_{};
    int grid_columns_{1};
    float grid_cell_{},grid_zoom_{1};
    std::vector<float> grid_rows_;      // 每行顶部（内容坐标）
    bool hide_annotations_{};
    TextSelection text_selection_;
    bool area_select_{},selecting_text_{};
    std::optional<Link> press_link_;
    struct LinkPage {uint64_t generation{};std::vector<Link> links;std::vector<FormField> fields;};
    std::map<int,LinkPage> links_;
    std::set<int> links_pending_;
    int hover_link_page_{-1},hover_link_{-1};
    int hover_field_page_{-1},hover_field_{-1};   // hover_field_：字段 id
    std::optional<std::pair<int,FormField>> press_field_;
    struct RedactDrag{int page{};Point start,current;};
    bool redact_mode_{};std::vector<RedactionMark> redact_marks_;std::optional<RedactDrag> redact_drag_;int redact_hover_{-1};
    int RedactMarkAt(int page,Point p)const;
    bool highlight_fields_{true};
    std::optional<ViewState> pending_view_;
    bool defer_requests_{};   // 为 true 时 RequestVisible 不发请求（见 Arrange / ApplyView）
    PageTone tone_{PageTone::Normal};
    bool spread_{},spread_cover_{true};

    struct TextVisual { Annotation annotation; lg::TextLayout layout; Rect display; };
    struct TextPage { uint64_t generation{}; std::vector<TextVisual> items; };
    std::map<int,TextPage> text_pages_;
    Fit fit_{Fit::Page};
    bool loading_{};
    float spin_{};
    int hover_page_{-1};
    std::vector<SearchHit> search_hits_;
    int search_current_{-1};
    void DrawPageFrame(lg::Painter&,const lg::Rect&,int page)const;
    void DrawLoading(lg::Painter&,const lg::Rect&)const;
    std::optional<Annotation> draft_;
    int draft_page_{-1};
    View view_;
    Tool tool_{Tool::Select};
    std::vector<PageInfo> pages_;
    std::vector<Layout> layout_;
    bool uploads_pending_{};
    std::map<TileKey,Tile> tiles_;
    std::map<TileKey,RenderCancelToken> pending_;
    std::set<TileKey> wanted_;
    std::vector<int> visible_,selected_pages_;
    std::vector<Annotation> annotations_;
    int annotations_page_{-1},selected_annotation_{-1},current_page_{};
    uint64_t refineAt_{};
    int prefetch_direction_{};
    void TouchMotion();
    float horizontal_{},content_width_{},scroll_{},target_scroll_{},content_height_{},zoom_{1},dpi_{1};
    uint64_t generation_{};
    void* device_{};
    bool editable_{true},dragging_{},resizing_{};
    // 框选放大 / 放大镜
    struct ZoomBack_ {ViewState view;float horizontal{};};
    bool zoom_box_{};std::optional<lg::Rect> zoom_drag_;lg::Point zoom_origin_{};std::vector<ZoomBack_> zoom_back_;
    bool lens_on_{},lens_inside_{};lg::Point lens_point_{};float lens_factor_{2.5f};
    std::optional<Tile> lens_tile_;std::optional<TileRequest> lens_pending_;
    lg::Rect LensRect()const{return {lens_point_.x-150,lens_point_.y-100,300,200};}
    // 液态玻璃放大镜：一颗清透的胶囊透镜，以弹簧追指针（快移时顺速度方向拉长、落定回弹），
    // 出现时从小水滴鼓起；倍率是挂在透镜下沿、与它融在一起的一粒玻璃小珠（改倍率时鼓一下）。
    lg::Point lens_pos_{},lens_vel_{};float lens_pop_{},lens_pop_v_{},chip_pulse_{},chip_pulse_v_{};
    bool AnimateLens(float dt);
    void RequestLens();
    void DropLens();
    void DrawLens(lg::Painter& p);
    void DrawLensFallback(lg::Painter& p,const lg::Rect& glass,lg::Point origin);
    int speech_page_{-1};std::vector<Rect> speech_boxes_;
    int rotation_{};bool unrotated_{};   // unrotated_：绘制页面内容时已压入旋转变换，映射按未旋转几何
    bool hand_tool_{},space_held_{},panning_{};
    bool right_nav_{},right_pan_{},right_used_{};   // right_used_：本次右键按下期间拖动或缩放过，抬起不弹菜单
    lg::Point pan_origin_{};
    float pan_scroll_{},pan_horizontal_{};
    bool HandActive()const;
    // 横向可滚动范围只看当前屏幕上的页面：窄页在屏时不能被拖进两侧空白。
    float HorizontalLimit()const;
    void ClampHorizontal();
    bool collapse_on_up_{};
    int anchor_page_{-1},down_page_{-1},resize_handle_{-1},hover_annotation_{-1};
    bool scrollbar_drag_{},scrollbar_hover_{};
    float scroll_grab_{};
    lg::Point down_local_{};
    Point down_point_{},last_point_{};
    std::optional<Annotation> moving_;
    std::optional<Ghost> ghost_;
    std::optional<SpriteRequest> ghost_pending_;
    std::optional<Settle> settling_;
    std::vector<Point> stroke_;
    AnnotationStyle drawing_style_;
    float drawing_opacity_{1};
    bool area_highlight_{};
    Cancel highlight_cancel_;
    std::vector<Quad> highlight_preview_;
    std::optional<SearchHit> search_;
    std::optional<ViewState> before_present_;
};
// 在引擎线程上取选中文字：跨页时逐页按范围取出，页与页之间换行。
inline std::wstring SelectedText(Document& document,const PdfCanvas::TextSelection& selection){
    if(selection.spans.empty())return selection.page>=0?document.SelectionText(selection.page,selection.start,selection.end):std::wstring{};
    std::wstring text;
    for(const auto& s:selection.spans){
        auto part=document.SelectionText(s.page,s.start,s.end,s.fromStart,s.toEnd);
        if(part.empty())continue;
        if(!text.empty()&&text.back()!=L'\n')text+=L"\r\n";
        text+=part;
    }
    return text;
}
}

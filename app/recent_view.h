#pragma once
#include "menu_spec.h"
// 主页“最近打开”视图：继续阅读卡片（首页缩略图）+ 按时间分组的文件列表。
// 所有文件系统访问与 PDF 渲染由宿主通过 request_info 放到引擎线程完成，UI 线程只绘制。
#include "recent_files.h"
#include "core/document.h"
#include "core/conversion.h"
#include <lg/Control.h>
#include <lg/Core.h>
#include <d2d1_3.h>
#include <wrl/client.h>
#include <functional>
#include <optional>
namespace lpdf {
struct RecentInfo {
    enum class State { Unknown, Present, Missing };
    State state{State::Unknown};
    uint64_t bytes{};
    int pages{-1};
    bool locked{};      // 需要密码，无法生成缩略图
    Bitmap thumb;       // 首页缩略图（BGRA），可能为空
};
class RecentView final : public lg::Control {
public:
    RecentView();
    void Entries(const std::vector<RecentEntry>& entries);
    void Filter(std::wstring text);
    void AcceptInfo(const fs::path& path,int64_t opened,RecentInfo info);
    size_t VisibleCount()const noexcept{return rows_.size();}
    size_t TotalCount()const noexcept{return items_.size();}
    std::function<void(const fs::path&)> open,remove,reveal,copy_path;
    std::function<void(const fs::path&,bool)> pin;
    std::function<void(const fs::path&,int64_t)> request_info;
    std::function<void()> browse;
    std::function<bool(const lpdf::Menu&,lg::Point)> popup_menu;   // 应用的玻璃菜单   // 空状态里的“打开文档”
protected:
    lg::Size Measure(lg::Size available,const lg::Theme&) override;
    void Arrange(const lg::Rect&) override;
    void Prepare(lg::Painter&) override;
    void Draw(lg::Painter&,const lg::Theme&) override;
    bool OnAnimate(float dt) override;
    bool OnWheel(float delta) override;
    bool OnKey(uint32_t key) override;
    void OnMouseMove(lg::Point,uint32_t) override;
    void OnMouseDown(lg::Point,uint32_t) override;
    void OnMouseUp(lg::Point,uint32_t) override;
    void OnMouseLeave() override;
    bool ShowContextMenu(lg::Point window_dip) override;
    lg::CursorShape CursorAt(lg::Point) const override;
    bool Focusable()const noexcept override{return true;}
    void OnFocusChanged(bool focused) override;
private:
    friend struct RecentViewTestAccess;
    struct Item {
        RecentEntry entry; InputFileKind kind{}; std::wstring name,folder,lowered;
        RecentInfo info; bool requested{};
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
        mutable std::wstring shortFolder; mutable float shortWidth{-1};
    };
    enum class Part { None, Card, Row, Pin, Reveal, Remove, Empty };
    struct Hit { Part part{Part::None}; int item{-1}; };
    struct Slot { int item; lg::Rect rect; };
    struct Header { std::wstring text; float y; };
    void Layout();
    Hit HitTest(lg::Point local)const;
    lg::Rect ActionRect(const lg::Rect& row,int index)const;
    lg::Rect Screen(const lg::Rect& content)const{return {absolute_.x+content.x,absolute_.y+content.y-scroll_,content.w,content.h};}
    void DrawCard(lg::Painter&,const lg::Theme&,const Slot&)const;
    void DrawRow(lg::Painter&,const lg::Theme&,const Slot&)const;
    void DrawEmpty(lg::Painter&,const lg::Theme&)const;
    void Activate(int item,Part part);
    void Reveal(int row);
    void ScrollTo(float y,bool smooth=true);
    const std::wstring& ShortFolder(lg::Painter&,const Item&,float width)const;
    std::vector<Item> items_;
    std::vector<Slot> cards_,rows_;
    std::vector<Header> headers_;
    std::wstring filter_;
    float scroll_{},target_{},content_{},cardsTop_{},emptyButtonY_{};
    int64_t now_{};
    Hit hover_,pressed_;
    int selected_{-1};   // rows_ 下标（键盘焦点）
    bool focused_{};
    void* device_{};
};
std::wstring FormatBytes(uint64_t bytes);
}

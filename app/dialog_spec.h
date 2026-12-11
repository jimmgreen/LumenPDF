#pragma once
// dialog_spec.h —— 对话框内容（只是数据）：标题、正文、三个按钮、尺寸、默认 / 取消键、结果回调、自定义内容。
// 由 ui::Sheet（glass_sheet.h）画成玻璃对话框。字段与原来 lumen::DialogSpec 一致，调用点不用改；不再依赖 LUMEN 的 Dialog。
#include <cstdint>
#include <functional>
#include <string>
#include <lg/Control.h>

namespace lpdf {

enum class DialogSize : uint8_t { Compact, Standard, Wide };
enum class DialogResult : uint8_t { None, Primary, Secondary, Close };
enum class DialogCommand : uint8_t { Auto, None, Primary, Secondary, Close };

struct DialogButton {
    std::wstring label;
    std::function<void()> action;
};

struct DialogSpec {
    std::wstring title;
    std::wstring message;
    DialogButton primary;
    DialogButton secondary;
    DialogButton close;
    DialogSize size = DialogSize::Standard;
    DialogCommand default_button = DialogCommand::Auto;   // Enter：Auto = 主操作，否则关闭
    DialogCommand cancel_button = DialogCommand::Auto;    // Esc：Auto = 关闭，否则次要；无按钮时直接关
    std::function<void(DialogResult)> on_result;          // 关闭后投递
    std::function<void(lg::Panel&)> content;              // 内容区（标题、正文之下）
};

}  // namespace lpdf

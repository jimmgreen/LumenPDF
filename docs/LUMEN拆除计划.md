# LUMEN 拆除计划（2026-12 排期）

目标：LumenPDF 只依赖 LiquidGlassUI（下称 LG），LG 自己负责窗口、绘制、文字、输入、无障碍；构建里不再有 `LUMEN` / `LUMENUI` 目标，发布包不再带 `lumatext.dll`。

原则：
- 由外往里拆：先把 LumenPDF 里直接用的 LUMEN 换成 LG 的名字和控件（A 段），再把 LG 底下的别名换成自己的实现（B 段），最后删构建依赖（C 段）。
- 每一步都要能编译；**只跑和这一步相关的测试**（见每步的「测」），全量测试只在 C 段收尾时跑一次。
- 不改 `core/`（PDF 行为留在 core）；界面和动效保持现状。

## 现状（2026-12 盘点）

| 位置 | 还在用的 LUMEN |
|---|---|
| 构建 | `CMakeLists.txt:22` `add_subdirectory(LUMEN)`、`:47` `lumen_add_executable`；canvas / recent / text 测试链 `lumen::lumen` + `lumen_copy_runtime`；`installer/CMakeLists.txt:34/59` 链 `lumen::lumen lumen::main`；运行时带 `lumatext.dll` |
| LG 公开头 | `Core.h`（Color/Point/Size/Rect/Painter/Theme/TextLayout/TextRole）、`Control.h`（Control/Panel/Row/Column/ScrollViewer/Animate/Connection/自动化角色）、`Window.h`（Window/App/Clipboard）、`TextBox.h`、`Shader.h` 都是 `using X = lumen::X`；LG 的 CMake 还 `add_subdirectory(LUMENUI)` |
| LumenPDF 头 | `ui.h`、`glass_ui.h`、`glass_sheet.h`、`glass_menu.h`、`recent_view.h`、`status_text.h`、`text_format_bar.h` |
| LumenPDF 源 | `main.cpp`（Main.h）、`update_ui` / `signature_tools` / `redaction_tools` / `form_tools` / `print_preview`（Dialog、Menu）、`recent_view.cpp`、`text_format_bar.cpp`；17 个文件 `using namespace lumen` |
| 安装器 / 测试 | `installer/setup_main.cpp`（Window、Main、ImageView、文件对话框、App）、`tests/text_tests.cpp`（Window、App） |

用量最多：TextRole 139 处 / 13 个文件，`icon::k` 93 / 7，Dialog 62 / 10，Button 61 / 11，EaseTo/Animate 52 / 9，TextBox 34 / 9。

## A 段：LumenPDF 换成 LG 名字和控件（不动 LG 底层）

| 步 | 内容 | 测 |
|---|---|---|
| A1 ✅ | `window_.ShowToast`（6 处）删掉：它们和旁边的 `status_->Text` 重复，玻璃状态提示已经会弹出 | 构建 + document_workspace |
| A2 ✅ | `icon::k…`（93 处）→ `lg::Icon`；删 `ui.h` 里 `RegisterIcons()` 那套 LUMEN 图标注册（图标本来就由 `LgIcon` 映射到库） | 构建 + document_workspace + 截图 |
| A3 ✅ | `Label`（status_text.h）→ `lg::Text`；`TabControl` → `lg::Tabs` / `lg::DocTabs`；`ImageView` → `lg::Image` | 构建 + document_workspace、zoom_tools_ui |
| A4 ✅ | `Menu` / `MenuItem`（glass_menu.h、recent_view、右键菜单）→ `lg::Menu` | 构建 + recent_home、annotation_tools、clipboard_ui |
| A5 ✅ | `Dialog` / `DialogSpec`（62 处）→ `lg::Dialog` + `glass_sheet`；文件对话框 → LG 新增 `lg::FileDialog`（IFileDialog） | 构建 + signature_ui、form_ui、redaction_ui、print_preview_ui |
| A6 ✅ | `TextBox` → `lg::Input`；`Button` / `ButtonKind` → `lg::Button`；`EaseTo` / `Animate` → LG 的弹簧 | 构建 + text_editing、form_ui、canvas_interactions |
| A7 ✅ | 去掉 17 处 `using namespace lumen`，`lumen::Point/Rect/Painter…` 改写成 `lg::` 名字（底下仍是别名） | 构建 + 全部 *_ui |

A 段结束：LumenPDF 的 app / installer / tests 里不再出现 `lumen`（`main.cpp` 的入口除外，入口留到 B3）。

A 段落地记录（pdfsync 49–56，LG 同步 234–237）：
- 图标键 `lpdf::glyph::k*`（app/glyphs.h，码位不变）→ `ui::DrawGlyph` → `lg::DrawIcon`；`IconBox` 取代 IconView。
- `StatusText` 派生自 `ui::TextLabel`；旧 `DocumentTabs` 删除，`PdfTabs::AddTab(Item)`；安装器 `LogoView` 用 `lg::IconImage::FromIcoResource(2)`。
- 菜单数据 `lpdf::Menu`（app/menu_spec.h），只由玻璃 `MenuHost` 弹出；最近文件右键不再回退 LUMEN 菜单。
- 对话框数据 `lpdf::DialogSpec`（app/dialog_spec.h），只由 `ui::Sheet` 显示；`ShowDialog / CloseDialog / DialogActive` 不再回退窗口对话框。
- LG 新增 `lg::file_dialog`（include/lg/FileDialog.h，IFileDialog），安装器“更改位置”改用它。
- `lpdf::ButtonKind` 取代 `lumen::ButtonKind`；`lg::TextBox` / `lg::Input(Password)` 取代 TextBox / PasswordBox；`lg::Progress` 取代 ProgressBar。
- LG `lg::kit::EaseTo`（与原 EaseTo 数值一致）；安装器图标弹出改 `lg::kit::Spring`（ω=√300、ζ=0.433，与原刚度 300 / 阻尼 15 等价）。
- 侧栏分隔条 `ui::SeamGrip`（悬停涨出玻璃胶囊，按屏幕光标算位移）取代 LUMEN Splitter；隐藏的 LUMEN TitleBar 图标加载删除。
- LG 名字层补别名：`Thickness`、`WeakRef<T>`、`Backdrop`、`ThemeOverride`（B 段一起换成自有实现）。
- 测：14 项界面测试 + recent_home / document_workspace / form_ui / signature_ui / redaction_ui / print_preview_ui / text_editing / canvas_interactions 全过；安装器 setup_payload 过；截图核对图标、最近文件玻璃菜单、更多菜单、侧栏握柄拖动、安装器标志。

## B 段：LG 底层自己实现（每步都要过 gallery + optics + runtime 测试）

| 步 | 内容 | 难点 |
|---|---|---|
| B1 | `Core.h`：Color/Point/Size/Rect 自己的结构体；`lg::Painter` 基于 `ID2D1DeviceContext`（库实际用到约 30 个方法 + PdfCanvas 的位图和文字） | 和 B2 同时落地：控件的 `Draw(Painter&)` 签名一起换 |
| B2 | `Control.h`：控件树（Measure / Arrange / Prepare / Draw、失效与重排、指针键盘路由、焦点、捕获、动画节拍、光标）、ScrollViewer、Connection | 量最大 |
| B3 | `Window.h`：Win32 窗口、DirectComposition + flip 交换链、每显示器 DPI v2、设备丢失、计时器 / 投递、剪贴板、拖放；入口 `lg::Main` | 贴靠布局、多显示器 |
| B4 | `TextBox.h` + 文字：DirectWrite TextLayout、排版角色、字体回退；文本编辑（光标、选区、撤销、密码）；IME 先 IMM32 | 输入法只能真机验证；去掉 `lumatext.dll` |
| B5 | 无障碍：UIA 提供者（Invoke / Toggle / Value / Selection），UI 冒烟测试靠它 | 读屏要真机试 |
| B6 | `Shader.h`：MeshGradient 参数和常量搬进库 | 小 |

## C 段：删构建依赖、收尾

- LumenPDF：`add_subdirectory(LUMEN)` → 只加 LG；`lumen_add_executable` → `add_executable`；测试和安装器改链 LG；`package.ps1` 不再拷 `lumatext.dll`。
- LG：CMake 去掉 `LUMENUI`。
- 两个仓库 AGENTS.md / README 里「LUMENUI 是只读依赖」的说法改掉（已获同意，2026-12-10）。
- 这一步跑一次全量：LumenPDF 24 项 ctest、LG optics / runtime / property、打包、安装器沙箱安装。

## B、C 段落地记录（2026-12，已完成）

- 做法：LG 名字层先加 `LG_STANDALONE` 开关，逐个补 `lg::rt` 实现，LumenPDF 用 `LPDF_STANDALONE` 在 `build\standalone` 对照构建；两种模式都过以后删掉开关和 LUMEN 分支。
- B1/B2（Core、Painter、控件树）、B4（DirectWrite 文字、TextBox / IMM32）、B5（UIA）、B6（着色器背景）的实现在 LG `src/runtime/` 里；B3 新增 `rt::AppWindow`（WindowSpec、Root、快捷键、定时器、投递、模态弹出窗口）和 `lg::Main`。
- 为 LumenPDF 补的接口：`Control::Style(ThemeOverride)`、虚线画笔、`Window::DispatchKey`、`LayoutNow`、`App::Ensure`；LumenPDF / 安装程序 CMake 定义 `UNICODE`（原来由 lumen 目标带来）。
- C 段：两个仓库 CMake 都不再引用 LUMENUI；`package.ps1` 不拷 `lumatext.dll` / `licenses`；AGENTS.md、README 改成“界面只用 LiquidGlassUI”。
- 全量验证：LumenPDF 24/24 ctest；LG optics / property / runtime 全过；打包 + setup_payload 通过；沙盒静默安装后运行正常，无 luma* 模块。
- 遗留：输入法、讲述人、多显示器 DPI、设备丢失要真机试；`third_party/LUMENUI` submodule 提交时删除。

## 排期（估计）

| 轮次 | 内容 |
|---|---|
| 已完成 | A1–A7、B1–B6、C |
| 之后 6–10 轮 | B1–B6（B1+B2 一起，至少 2–3 轮） |
| 最后 1 轮 | C |

风险：B 段代码量和 LG 现在差不多；输入法、读屏、多显示器 DPI、设备丢失只能真机验证，到时需要你手动试中文输入法和讲述人。

#pragma once
// 界面背景：液态玻璃宿主折射的那张底图。三种来源——
//   动态树苗（默认，LiquidGlassUI 着色器，跟随指针）；
//   内置图片 3 张，风格各异（app/backgrounds/*.jpg，编进 exe 的 RCDATA 101–103；旧标识自动映射）；
//   本机图片文件（WIC 能解码的 JPG / PNG / BMP / WebP 等）。
// 设置里存成一个字符串：空 = 动态树苗，"builtin:<id>" = 内置，其余 = 图片的 UTF-8 路径。
#include "core/document.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lpdf::backgrounds {

struct Builtin {
    const char* id;          // 设置里的标识（"builtin:" 之后的部分）
    const wchar_t* name;     // 界面名字
    int resource;            // RCDATA 编号
    bool dark;               // 图片本身偏暗：配深色界面更易读
};

std::span<const Builtin> Builtins();
std::string KeyOf(const Builtin& builtin);
// key 是 "builtin:<id>" 且 id 存在（含旧版标识）时返回条目，否则 nullptr。
const Builtin* FindBuiltin(std::string_view key);
// 内置图片的编码字节（第一次从 exe 资源复制出来，之后共享同一份）；资源缺失时返回 nullptr。
std::shared_ptr<const std::vector<uint8_t>> BuiltinBytes(const Builtin& builtin);

// 本机图片 ↔ 设置字符串。
std::string KeyOf(const std::filesystem::path& file);
std::filesystem::path PathOf(std::string_view key);
// 界面上显示的名字：动态树苗 / 内置名 / 文件名。
std::wstring DisplayName(std::string_view key);

// 能否解码（只读文件头与第一帧尺寸，不解全图）。
bool IsImageFile(const std::filesystem::path& file);
// 解码为预乘 BGRA 缩略图：先缩放到能盖满 w×h，再居中裁切（与背景的 cover 铺法一致）。失败返回空位图。
Bitmap Thumbnail(std::span<const uint8_t> encoded, int w, int h);
Bitmap Thumbnail(const std::filesystem::path& file, int w, int h);

// 图片平均亮度（0 暗 – 1 亮，按 Rec.601 加权、在 sRGB 值上平均；解 48×30 缩略图算，按 key 缓存）。读不到返回 -1。
float Luminance(std::string_view key);
inline constexpr float kDarkBelow = 0.5f;   // 低于它视为暗图（配深色界面）

// 文件对话框过滤器（双 \0 结尾）。
inline constexpr wchar_t kImageFilter[] =
    L"图片（JPG、PNG、BMP、WebP、TIFF、GIF）\0*.jpg;*.jpeg;*.png;*.bmp;*.webp;*.tif;*.tiff;*.gif\0";

}  // namespace lpdf::backgrounds

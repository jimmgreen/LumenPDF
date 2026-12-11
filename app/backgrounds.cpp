#include "backgrounds.h"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <utility>

namespace lpdf::backgrounds {
namespace {
using Microsoft::WRL::ComPtr;

// 三张风格各异的精选图（不是同一张换颜色）：一暗两亮。
constexpr Builtin kBuiltins[] = {
    {"dunes",     L"沙丘",   101, true},    // 摄影：蓝调时刻的沙丘曲线
    {"mountains", L"山岚",   102, false},   // 水墨：晨雾里层层远山
    {"leaves",    L"叶影",   103, false},   // 摄影：午后阳光下棕榈与橄榄枝的影子
};
// 已下线的内置图标识 → 风格最接近的现有图（旧设置照常可用）。
constexpr std::pair<std::string_view, std::string_view> kRenamed[] = {
    {"silk", "dunes"}, {"indigo", "dunes"}, {"aurora", "dunes"}, {"dusk", "dunes"},
    {"mist", "mountains"}, {"lagoon", "mountains"}, {"peach", "leaves"},
};
constexpr std::string_view kPrefix = "builtin:";

std::wstring Widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(0, n)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
std::string Narrow(std::wstring_view s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(0, n)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

ComPtr<IWICImagingFactory> Factory() {
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    return wic;
}

// 第一帧 → cover 缩略图（预乘 BGRA）。
Bitmap FromFrame(IWICImagingFactory* wic, IWICBitmapFrameDecode* frame, int w, int h) {
    UINT fw = 0, fh = 0;
    if (w <= 0 || h <= 0 || FAILED(frame->GetSize(&fw, &fh)) || fw == 0 || fh == 0) return {};
    const double k = std::max(static_cast<double>(w) / fw, static_cast<double>(h) / fh);
    const UINT sw = std::max<UINT>(static_cast<UINT>(w), static_cast<UINT>(std::lround(fw * k)));
    const UINT sh = std::max<UINT>(static_cast<UINT>(h), static_cast<UINT>(std::lround(fh * k)));
    ComPtr<IWICBitmapScaler> scaler;
    if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(frame, sw, sh, WICBitmapInterpolationModeFant))) return {};
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeMedianCut))) return {};
    Bitmap out;
    out.width = w; out.height = h; out.stride = w * 4;
    out.bgra.resize(static_cast<size_t>(out.stride) * h);
    const WICRect crop{static_cast<INT>((sw - w) / 2), static_cast<INT>((sh - h) / 2), w, h};
    if (FAILED(converter->CopyPixels(&crop, static_cast<UINT>(out.stride), static_cast<UINT>(out.bgra.size()), out.bgra.data())))
        return {};
    return out;
}
}  // namespace

std::span<const Builtin> Builtins() { return kBuiltins; }

std::string KeyOf(const Builtin& builtin) { return std::string(kPrefix) + builtin.id; }

const Builtin* FindBuiltin(std::string_view key) {
    if (!key.starts_with(kPrefix)) return nullptr;
    key.remove_prefix(kPrefix.size());
    for (const auto& [from, to] : kRenamed)
        if (key == from) { key = to; break; }
    for (const auto& b : kBuiltins)
        if (key == b.id) return &b;
    return nullptr;
}

std::shared_ptr<const std::vector<uint8_t>> BuiltinBytes(const Builtin& builtin) {
    static std::mutex mutex;
    static std::map<int, std::shared_ptr<const std::vector<uint8_t>>> cache;
    std::lock_guard lock(mutex);
    if (auto it = cache.find(builtin.resource); it != cache.end()) return it->second;
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(module, MAKEINTRESOURCEW(builtin.resource), RT_RCDATA);
    if (!res) return nullptr;
    HGLOBAL mem = LoadResource(module, res);
    const auto* bytes = mem ? static_cast<const uint8_t*>(LockResource(mem)) : nullptr;
    const DWORD size = SizeofResource(module, res);
    if (!bytes || size == 0) return nullptr;
    auto data = std::make_shared<const std::vector<uint8_t>>(bytes, bytes + size);
    cache.emplace(builtin.resource, data);
    return data;
}

std::string KeyOf(const std::filesystem::path& file) { return Narrow(file.wstring()); }

std::filesystem::path PathOf(std::string_view key) {
    if (key.empty() || FindBuiltin(key)) return {};
    return std::filesystem::path(Widen(key));
}

std::wstring DisplayName(std::string_view key) {
    if (key.empty()) return L"动态树苗";
    if (const auto* b = FindBuiltin(key)) return b->name;
    const auto stem = PathOf(key).stem().wstring();
    return stem.empty() ? L"本机图片" : stem;
}

float Luminance(std::string_view key) {
    static std::mutex mutex;
    static std::map<std::string, float, std::less<>> cache;
    {
        std::lock_guard lock(mutex);
        if (auto it = cache.find(key); it != cache.end()) return it->second;
    }
    Bitmap thumb;
    if (const auto* b = FindBuiltin(key)) {
        if (auto bytes = BuiltinBytes(*b)) thumb = Thumbnail(std::span<const uint8_t>(*bytes), 48, 30);
    } else if (!key.empty()) {
        thumb = Thumbnail(PathOf(key), 48, 30);
    }
    float lum = -1.0f;
    if (!thumb.bgra.empty()) {
        double sum = 0;
        for (int y = 0; y < thumb.height; ++y) {
            const unsigned char* row = thumb.bgra.data() + static_cast<size_t>(y) * thumb.stride;
            for (int x = 0; x < thumb.width; ++x) {
                const unsigned char* p = row + x * 4;
                sum += (0.114 * p[0] + 0.587 * p[1] + 0.299 * p[2]) / 255.0;
            }
        }
        lum = static_cast<float>(sum / (static_cast<double>(thumb.width) * thumb.height));
    }
    std::lock_guard lock(mutex);
    cache.emplace(std::string(key), lum);
    return lum;
}

bool IsImageFile(const std::filesystem::path& file) {
    auto wic = Factory();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT w = 0, h = 0;
    return wic &&
           SUCCEEDED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) &&
           SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0;
}

Bitmap Thumbnail(std::span<const uint8_t> encoded, int w, int h) {
    auto wic = Factory();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!wic || encoded.empty() || FAILED(wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(encoded.data()), static_cast<DWORD>(encoded.size()))) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return {};
    return FromFrame(wic.Get(), frame.Get(), w, h);
}

Bitmap Thumbnail(const std::filesystem::path& file, int w, int h) {
    auto wic = Factory();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!wic || FAILED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return {};
    return FromFrame(wic.Get(), frame.Get(), w, h);
}

}  // namespace lpdf::backgrounds

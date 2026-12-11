// setup_payload.cpp —— 载荷读写：SHA-256（bcrypt）、LZMS（Compression API）、清单、PE 安全目录。
#include "setup_payload.h"

#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <sstream>

namespace lpdf::setup {
namespace {

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

bool ReadAt(HANDLE h, uint64_t offset, void* buffer, size_t size) {
    LARGE_INTEGER at;
    at.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(h, at, nullptr, FILE_BEGIN)) return false;
    auto* p = static_cast<uint8_t*>(buffer);
    while (size) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size, 1u << 24));
        DWORD got = 0;
        if (!ReadFile(h, p, chunk, &got, nullptr) || got == 0) return false;
        p += got;
        size -= got;
    }
    return true;
}

std::wstring LastError(std::wstring_view what) {
    return std::wstring(what) + L"（错误 " + std::to_wstring(GetLastError()) + L"）";
}

bool ReadWhole(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const auto size = static_cast<size_t>(in.tellg());
    in.seekg(0);
    out.resize(size);
    return size == 0 || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size)));
}

// PE 安全目录（文件偏移 + 大小）；不是 PE 时返回 false。
bool SecurityDirectory(const uint8_t* image, size_t size, uint32_t& entry_offset, uint32_t& va, uint32_t& length) {
    if (size < sizeof(IMAGE_DOS_HEADER)) return false;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
    const size_t nt = static_cast<size_t>(dos->e_lfanew);
    if (nt + sizeof(IMAGE_NT_HEADERS64) > size) return false;
    const auto* headers = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + nt);
    if (headers->Signature != IMAGE_NT_SIGNATURE || headers->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    const auto& dir = headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY];
    entry_offset = static_cast<uint32_t>(nt + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                         offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) +
                                         IMAGE_DIRECTORY_ENTRY_SECURITY * sizeof(IMAGE_DATA_DIRECTORY));
    va = dir.VirtualAddress;
    length = dir.Size;
    return true;
}

}  // namespace

bool Sha256(const void* data, size_t size, uint8_t out[32]) {
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (!BCRYPT_SUCCESS(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0))) return false;
    bool ok = true;
    const auto* p = static_cast<const uint8_t*>(data);
    while (ok && size) {
        const ULONG chunk = static_cast<ULONG>(std::min<size_t>(size, 1u << 28));
        ok = BCRYPT_SUCCESS(BCryptHashData(hash, const_cast<PUCHAR>(p), chunk, 0));
        p += chunk;
        size -= chunk;
    }
    ok = ok && BCRYPT_SUCCESS(BCryptFinishHash(hash, out, 32, 0));
    BCryptDestroyHash(hash);
    return ok;
}

std::string Hex(const uint8_t* data, size_t size) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s(size * 2, '0');
    for (size_t i = 0; i < size; ++i) {
        s[i * 2] = kDigits[data[i] >> 4];
        s[i * 2 + 1] = kDigits[data[i] & 15];
    }
    return s;
}

bool LzmsCompress(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out, std::wstring& error) {
    COMPRESSOR_HANDLE compressor = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &compressor)) { error = LastError(L"无法创建 LZMS 压缩器"); return false; }
    // 默认的 64 KiB 块无法复用相隔较远的字体和程序数据。缓冲模式记录块大小，解压端仍使用原有接口。
    constexpr DWORD min_block = 64u << 10;
    constexpr DWORD max_block = 32u << 20;
    const DWORD block = std::bit_ceil(static_cast<DWORD>(std::clamp<size_t>(raw.size(), min_block, max_block)));
    if (block > min_block && !SetCompressorInformation(compressor, COMPRESS_INFORMATION_CLASS_BLOCK_SIZE, &block, sizeof(block))) {
        error = LastError(L"无法设置 LZMS 压缩块大小");
        CloseCompressor(compressor);
        return false;
    }
    // 先按“略大于原文”分配，一次压完；不够时按系统给出的大小重来（LZMS 的“只问大小”同样要整段压一遍）。
    SIZE_T need = raw.size() + raw.size() / 8 + (1u << 20), got = 0;
    out.resize(need);
    BOOL ok = Compress(compressor, raw.data(), raw.size(), out.data(), out.size(), &got);
    if (!ok && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        out.resize(got);
        ok = Compress(compressor, raw.data(), raw.size(), out.data(), out.size(), &got);
    }
    CloseCompressor(compressor);
    if (!ok) { error = LastError(L"LZMS 压缩失败"); return false; }
    out.resize(got);
    return true;
}

bool LzmsDecompress(const uint8_t* data, size_t size, size_t raw_size, std::vector<uint8_t>& out, std::wstring& error) {
    DECOMPRESSOR_HANDLE decompressor = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &decompressor)) { error = LastError(L"无法创建解压器"); return false; }
    out.resize(raw_size);
    SIZE_T got = 0;
    const BOOL ok = Decompress(decompressor, data, size, out.data(), out.size(), &got);
    CloseDecompressor(decompressor);
    if (!ok || got != raw_size) { error = LastError(L"解压安装数据失败"); out.clear(); return false; }
    return true;
}

std::string ToUtf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring FromUtf8(std::string_view text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring s(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), s.data(), n);
    return s;
}

bool SafeRelativePath(std::wstring_view path) {
    if (path.empty() || path.size() > 200) return false;
    if (path.front() == L'\\' || path.front() == L'/' || path.find(L':') != std::wstring_view::npos) return false;
    if (path.find_first_of(L"<>\"|?*") != std::wstring_view::npos) return false;
    size_t start = 0;
    while (start <= path.size()) {
        const size_t end = std::min(path.find(L'\\', start), path.size());
        const std::wstring_view part = path.substr(start, end - start);
        if (part.empty() || part == L"." || part == L"..") return false;
        start = end + 1;
    }
    return true;
}

// 清单：首行 “LumenPDF-Setup 1”，第二行 “version x.y.z”，之后每行 “file <字节> <sha256> <相对路径>”。
std::string FormatManifest(const Manifest& manifest) {
    std::ostringstream out;
    out << "LumenPDF-Setup 1\nversion " << manifest.version << "\n";
    for (const auto& f : manifest.files) out << "file " << f.size << ' ' << f.sha256 << ' ' << ToUtf8(f.path) << "\n";
    return out.str();
}

bool ParseManifest(std::string_view text, Manifest& manifest, std::wstring& error) {
    manifest = {};
    size_t at = 0;
    int line_no = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++line_no;
        if (line.empty()) continue;
        if (line_no == 1) {
            if (line != "LumenPDF-Setup 1") { error = L"安装数据格式不受支持"; return false; }
        } else if (line.rfind("version ", 0) == 0) {
            manifest.version = std::string(line.substr(8));
        } else if (line.rfind("file ", 0) == 0) {
            line.remove_prefix(5);
            const size_t a = line.find(' '), b = a == std::string_view::npos ? a : line.find(' ', a + 1);
            if (b == std::string_view::npos) { error = L"安装清单损坏"; return false; }
            PayloadFile f;
            f.size = std::strtoull(std::string(line.substr(0, a)).c_str(), nullptr, 10);
            f.sha256 = std::string(line.substr(a + 1, b - a - 1));
            f.path = FromUtf8(line.substr(b + 1));
            if (f.sha256.size() != 64 || !SafeRelativePath(f.path)) { error = L"安装清单含有不安全的路径"; return false; }
            f.offset = manifest.total;
            manifest.total += f.size;
            manifest.files.push_back(std::move(f));
        }
    }
    if (manifest.version.empty() || manifest.files.empty()) { error = L"安装清单不完整"; return false; }
    return true;
}

uint64_t LogicalEnd(const std::vector<uint8_t>& head, uint64_t file_size, std::wstring& error) {
    uint32_t entry = 0, va = 0, length = 0;
    if (!SecurityDirectory(head.data(), head.size(), entry, va, length)) { error = L"安装程序文件不是有效的 Windows 程序"; return 0; }
    // 已签名：证书表必须正好挂在文件末尾，载荷尾部在证书表之前。
    if (va && length && static_cast<uint64_t>(va) + length == file_size) return va;
    return file_size;
}

bool Payload::Open(const fs::path& exe, std::wstring& error) {
    exe_ = exe;
    present_ = false;
    File file;
    file.h = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) { error = LastError(L"无法读取安装程序自身"); return false; }
    LARGE_INTEGER size{};
    GetFileSizeEx(file.h, &size);
    const uint64_t file_size = static_cast<uint64_t>(size.QuadPart);
    std::vector<uint8_t> head(static_cast<size_t>(std::min<uint64_t>(file_size, 4096)));
    if (!ReadAt(file.h, 0, head.data(), head.size())) { error = LastError(L"无法读取安装程序自身"); return false; }
    const uint64_t end = LogicalEnd(head, file_size, error);
    if (!end) return false;
    stub_size_ = end;
    if (end < sizeof(Trailer)) return true;
    // 尾部前面最多补了 7 个 0：魔数就在 end - 80。
    if (!ReadAt(file.h, end - sizeof(Trailer), &trailer_, sizeof(Trailer))) return true;
    if (std::memcmp(trailer_.magic, kMagic, sizeof kMagic) != 0) return true;   // 没有载荷：卸载程序
    if (trailer_.manifest_off + trailer_.manifest_size != trailer_.data_off || trailer_.data_off + trailer_.data_size > end - sizeof(Trailer) ||
        trailer_.manifest_size > (16u << 20)) {
        error = L"安装程序已损坏（尾部信息不一致），请重新下载。";
        return false;
    }
    std::string text(trailer_.manifest_size, '\0');
    if (!ReadAt(file.h, trailer_.manifest_off, text.data(), text.size())) { error = LastError(L"无法读取安装清单"); return false; }
    if (!ParseManifest(text, manifest_, error)) return false;
    if (manifest_.total != trailer_.raw_size) { error = L"安装程序已损坏（大小不一致），请重新下载。"; return false; }
    stub_size_ = trailer_.manifest_off;
    present_ = true;
    return true;
}

bool Payload::Load(std::wstring& error) {
    if (!present_) { error = L"这个程序里没有安装数据"; return false; }
    if (loaded_) return true;
    File file;
    file.h = CreateFileW(exe_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) { error = LastError(L"无法读取安装程序自身"); return false; }
    // 清单 + 压缩数据一整段读出：一次校验 SHA-256。
    const size_t span = static_cast<size_t>(trailer_.manifest_size + trailer_.data_size);
    std::vector<uint8_t> block(span);
    if (!ReadAt(file.h, trailer_.manifest_off, block.data(), block.size())) { error = LastError(L"读取安装数据失败"); return false; }
    uint8_t digest[32]{};
    if (!Sha256(block.data(), block.size(), digest) || std::memcmp(digest, trailer_.sha256, 32) != 0) {
        error = L"安装程序已损坏（校验和不符），请重新下载。";
        return false;
    }
    if (!LzmsDecompress(block.data() + trailer_.manifest_size, static_cast<size_t>(trailer_.data_size), static_cast<size_t>(trailer_.raw_size), raw_, error))
        return false;
    loaded_ = true;
    return true;
}

bool Payload::WriteStub(const fs::path& destination, std::wstring& error) const {
    File file;
    file.h = CreateFileW(exe_.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) { error = LastError(L"无法读取安装程序自身"); return false; }
    std::vector<uint8_t> stub(static_cast<size_t>(stub_size_));
    if (!ReadAt(file.h, 0, stub.data(), stub.size())) { error = LastError(L"无法读取安装程序自身"); return false; }
    uint32_t entry = 0, va = 0, length = 0;
    if (SecurityDirectory(stub.data(), stub.size(), entry, va, length) && (va || length)) {
        std::memset(stub.data() + entry, 0, sizeof(IMAGE_DATA_DIRECTORY));
    }
    std::ofstream out(destination, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(stub.data()), static_cast<std::streamsize>(stub.size()));
    out.close();
    if (!out) { error = L"写入卸载程序失败：" + destination.wstring(); return false; }
    return true;
}

// ---------------------------------------------------------------- 打包

bool Pack(const fs::path& stub_path, const fs::path& source, const std::string& version, const fs::path& output, PackStats& stats,
          std::wstring& error) {
    std::vector<uint8_t> stub;
    if (!ReadWhole(stub_path, stub) || stub.size() < 4096) { error = L"读不到引导程序：" + stub_path.wstring(); return false; }
    {
        std::wstring ignored;
        if (!LogicalEnd(stub, stub.size(), ignored)) { error = L"引导程序不是有效的 PE 文件"; return false; }
        if (stub.size() >= sizeof(Trailer) && std::memcmp(stub.data() + stub.size() - sizeof(Trailer), kMagic, sizeof kMagic) == 0) {
            error = L"引导程序里已经带着载荷";
            return false;
        }
        uint32_t entry = 0, va = 0, length = 0;
        if (SecurityDirectory(stub.data(), stub.size(), entry, va, length) && length) { error = L"引导程序已签名：请先打包再签名"; return false; }
    }
    std::error_code ec;
    if (!fs::is_directory(source, ec)) { error = L"源目录不存在：" + source.wstring(); return false; }
    // 文件按“可执行在前、同类相邻”排序：LZMS 的窗口能共享 exe / dll 之间的公共代码。
    std::vector<fs::path> paths;
    for (auto it = fs::recursive_directory_iterator(source, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) paths.push_back(it->path());
    if (ec) { error = L"遍历源目录失败：" + FromUtf8(ec.message()); return false; }
    auto rank = [](const fs::path& p) {
        auto ext = p.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        return ext == L".exe" ? 0 : ext == L".dll" ? 1 : 2;
    };
    std::sort(paths.begin(), paths.end(), [&](const fs::path& a, const fs::path& b) {
        const int ra = rank(a), rb = rank(b);
        return ra != rb ? ra < rb : a.wstring() < b.wstring();
    });
    Manifest manifest;
    manifest.version = version;
    std::vector<uint8_t> raw;
    for (const auto& p : paths) {
        std::vector<uint8_t> bytes;
        if (!ReadWhole(p, bytes)) { error = L"读取失败：" + p.wstring(); return false; }
        PayloadFile f;
        f.path = fs::relative(p, source, ec).wstring();
        std::replace(f.path.begin(), f.path.end(), L'/', L'\\');
        if (!SafeRelativePath(f.path)) { error = L"路径不适合安装：" + f.path; return false; }
        f.size = bytes.size();
        uint8_t digest[32]{};
        Sha256(bytes.data(), bytes.size(), digest);
        f.sha256 = Hex(digest, 32);
        f.offset = raw.size();
        raw.insert(raw.end(), bytes.begin(), bytes.end());
        manifest.total += f.size;
        manifest.files.push_back(std::move(f));
    }
    if (manifest.files.empty()) { error = L"源目录是空的"; return false; }
    bool has_exe = false;
    for (const auto& f : manifest.files) has_exe |= _wcsicmp(f.path.c_str(), L"LumenPDF.exe") == 0;
    if (!has_exe) { error = L"源目录里没有 LumenPDF.exe"; return false; }
    std::vector<uint8_t> packed;
    if (!LzmsCompress(raw, packed, error)) return false;
    const std::string text = FormatManifest(manifest);

    Trailer t{};
    std::memcpy(t.magic, kMagic, sizeof kMagic);
    t.manifest_off = stub.size();
    t.manifest_size = static_cast<uint32_t>(text.size());
    t.data_off = t.manifest_off + text.size();
    t.data_size = packed.size();
    t.raw_size = raw.size();
    std::vector<uint8_t> block(text.begin(), text.end());
    block.insert(block.end(), packed.begin(), packed.end());
    Sha256(block.data(), block.size(), t.sha256);
    const uint64_t body = stub.size() + block.size();
    const size_t pad = static_cast<size_t>((8 - (body + sizeof(Trailer)) % 8) % 8);

    fs::create_directories(output.parent_path(), ec);
    const fs::path temp = output.wstring() + L".part";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(stub.data()), static_cast<std::streamsize>(stub.size()));
        out.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(block.size()));
        static const char zeros[8]{};
        out.write(zeros, static_cast<std::streamsize>(pad));
        out.write(reinterpret_cast<const char*>(&t), sizeof t);
        out.close();
        if (!out) { error = L"写入失败：" + temp.wstring(); return false; }
    }
    fs::rename(temp, output, ec);
    if (ec) { error = L"无法生成：" + output.wstring(); return false; }
    stats.files = manifest.files.size();
    stats.raw = raw.size();
    stats.compressed = packed.size();
    stats.output = body + pad + sizeof(Trailer);
    return true;
}

}  // namespace lpdf::setup

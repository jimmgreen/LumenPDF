#pragma once
// setup_payload.h —— LumenPDF 自写安装程序的载荷格式（参考 Pulse 的 pack_installer：引导 exe 末尾追加载荷）。
//
//   [引导程序 LumenPDFSetup.exe][清单 UTF-8][LZMS 压缩的文件数据][0–7 个 0 字节][尾部 80 字节]（[Authenticode 签名]）
//
//   尾部（小端）：
//     char[8]  magic         "LPDFPK01"
//     uint64   manifest_off  清单在文件里的偏移（= 引导程序大小，卸载程序就是这一段）
//     uint32   manifest_size
//     uint32   reserved      0
//     uint64   data_off      压缩数据偏移（紧跟清单）
//     uint64   data_size
//     uint64   raw_size      解压后大小（各文件按清单顺序首尾相接）
//     byte[32] sha256        清单 + 压缩数据（一整段）的 SHA-256
//
//   清单不压缩：欢迎页立即拿到版本号与所需空间；点“安装”时才校验并解压数据。
//   签名后证书表追加在尾部之后：读取时按 PE 的安全目录找到证书表起点，尾部就在它前面（打包时补齐到 8 字节）。
//   压缩用系统自带的 Compression API（cabinet.dll，LZMS）：打包器与安装程序同一份代码，零第三方依赖。
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace lpdf::setup {
namespace fs = std::filesystem;

inline constexpr char kMagic[8] = {'L', 'P', 'D', 'F', 'P', 'K', '0', '1'};

#pragma pack(push, 1)
struct Trailer {
    char magic[8];
    uint64_t manifest_off;
    uint32_t manifest_size;
    uint32_t reserved;
    uint64_t data_off;
    uint64_t data_size;
    uint64_t raw_size;
    uint8_t sha256[32];
};
#pragma pack(pop)
static_assert(sizeof(Trailer) == 80);

struct PayloadFile {
    std::wstring path;     // 相对安装目录，反斜杠分隔
    uint64_t size = 0;
    std::string sha256;    // 小写十六进制
    uint64_t offset = 0;   // 在解压数据里的偏移
};

struct Manifest {
    std::string version;
    std::vector<PayloadFile> files;
    uint64_t total = 0;
};

// ---- 通用 ----
bool Sha256(const void* data, size_t size, uint8_t out[32]);
std::string Hex(const uint8_t* data, size_t size);
bool LzmsCompress(const std::vector<uint8_t>& raw, std::vector<uint8_t>& out, std::wstring& error);
bool LzmsDecompress(const uint8_t* data, size_t size, size_t raw_size, std::vector<uint8_t>& out, std::wstring& error);
std::string ToUtf8(std::wstring_view text);
std::wstring FromUtf8(std::string_view text);
std::string FormatManifest(const Manifest& manifest);
bool ParseManifest(std::string_view text, Manifest& manifest, std::wstring& error);
// 相对路径是否安全（不含盘符 / 根 / “..” / 非法字符）。
bool SafeRelativePath(std::wstring_view path);
// 文件末尾可能挂着 Authenticode 证书表：返回载荷尾部应在的“逻辑文件末尾”。
uint64_t LogicalEnd(const std::vector<uint8_t>& head, uint64_t file_size, std::wstring& error);

// ---- 读取（安装程序读自己） ----
class Payload {
public:
    // 定位尾部并读出清单（很快）；没有载荷（卸载程序）时返回 true 且 Present() 为 false。
    bool Open(const fs::path& exe, std::wstring& error);
    bool Present() const noexcept { return present_; }
    const Manifest& Info() const noexcept { return manifest_; }
    // 读出压缩数据、校验 SHA-256、解压。之后 Data() 可用。
    bool Load(std::wstring& error);
    bool Loaded() const noexcept { return !raw_.empty() || (present_ && manifest_.total == 0 && loaded_); }
    const uint8_t* Data(const PayloadFile& file) const { return raw_.data() + file.offset; }
    void Release() { raw_.clear(); raw_.shrink_to_fit(); loaded_ = false; }
    // 写出“引导程序”那一段（= 卸载程序），并清掉 PE 安全目录（截断后的签名已不完整）。
    bool WriteStub(const fs::path& destination, std::wstring& error) const;

private:
    fs::path exe_;
    bool present_ = false;
    bool loaded_ = false;
    Trailer trailer_{};
    uint64_t stub_size_ = 0;
    Manifest manifest_;
    std::vector<uint8_t> raw_;
};

// ---- 打包（lpdf_pack） ----
struct PackStats {
    size_t files = 0;
    uint64_t raw = 0;
    uint64_t compressed = 0;
    uint64_t output = 0;
};
bool Pack(const fs::path& stub, const fs::path& source, const std::string& version, const fs::path& output, PackStats& stats,
          std::wstring& error);

}  // namespace lpdf::setup

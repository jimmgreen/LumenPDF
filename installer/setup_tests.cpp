// setup_tests —— 自写安装程序的离线自测：打包 → 读取 → 校验 → 解压往返、卸载程序截取、签名尾部、损坏检测、
// 路径规则，以及沙盒里的完整安装 / 升级 / 卸载（不写文件关联，卸载登记用 “-sandbox” 键名）。
//   setup_tests <LumenPDFSetup.exe> <工作目录>
#include "setup_engine.h"
#include "setup_payload.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace lpdf::setup;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL %s\n", what);
    }
}
void Write(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
std::string Read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string Noise(size_t n, unsigned seed) {
    std::string s(n, '\0');
    for (size_t i = 0; i < n; ++i) {
        seed = seed * 1103515245u + 12345u;
        s[i] = static_cast<char>((i % 64 < 40) ? 'A' + (i % 23) : (seed >> 16) & 0xff);
    }
    return s;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::printf("usage: setup_tests <LumenPDFSetup.exe> <work dir>\n");
        return 64;
    }
    const fs::path stub = fs::path(argv[1]).make_preferred(), work = fs::path(argv[2]).make_preferred().lexically_normal();
    std::error_code ec;
    fs::remove_all(work, ec);
    const fs::path src = work / L"src";
    const std::string exe_bytes = Noise(300000, 7), dll_bytes = Noise(120000, 9), cn_bytes = "你好，LumenPDF\n";
    Write(src / L"LumenPDF.exe", exe_bytes);
    Write(src / L"lumatext.dll", dll_bytes);
    Write(src / L"licenses" / L"许可.txt", cn_bytes);
    Write(src / L"empty.txt", "");

    // 重复数据相隔 256 KiB，必须跨越 Windows 默认的 64 KiB 压缩块才能共享。
    {
        const auto pattern = Noise(256u << 10, 123);
        std::vector<uint8_t> raw, compressed, restored;
        for (int i = 0; i < 8; ++i) raw.insert(raw.end(), pattern.begin(), pattern.end());
        std::wstring error;
        Check(LzmsCompress(raw, compressed, error) && compressed.size() < raw.size() / 4,
              "lzms shares data across default block boundaries");
        Check(LzmsDecompress(compressed.data(), compressed.size(), raw.size(), restored, error) && restored == raw,
              "larger lzms blocks roundtrip in buffer mode");
    }

    // ---- 打包
    PackStats stats;
    std::wstring error;
    const fs::path setup = work / L"LumenPDF-9.9.9-setup.exe";
    Check(Pack(stub, src, "9.9.9", setup, stats, error), "pack");
    Check(stats.files == 4 && stats.raw == exe_bytes.size() + dll_bytes.size() + cn_bytes.size(), "pack stats");
    Check(stats.compressed < stats.raw, "lzms compresses");
    Check(fs::file_size(setup) % 8 == 0, "output padded to 8 bytes");
    Check(!Pack(setup, src, "9.9.9", work / L"twice.exe", stats, error), "refuse stub that already has payload");

    // ---- 读取 + 往返
    Payload p;
    Check(p.Open(setup, error) && p.Present(), "open payload");
    Check(p.Info().version == "9.9.9" && p.Info().files.size() == 4, "manifest");
    Check(p.Info().files[0].path == L"LumenPDF.exe", "exe sorted first");
    Check(p.Load(error), "load + sha + decompress");
    for (const auto& f : p.Info().files) {
        const std::string expect = Read(src / f.path);
        Check(expect.size() == f.size && (f.size == 0 || std::memcmp(p.Data(f), expect.data(), expect.size()) == 0), "roundtrip bytes");
    }

    // ---- 卸载程序 = 引导程序那一段，没有载荷
    const fs::path un = work / L"uninstall.exe";
    Check(p.WriteStub(un, error), "write stub");
    Check(fs::file_size(un) == fs::file_size(stub), "stub size");
    Payload u;
    Check(u.Open(un, error) && !u.Present(), "uninstaller has no payload");

    // ---- 模拟签名：证书表挂在尾部之后，安全目录指向它
    {
        std::string bytes = Read(setup);
        const uint64_t at = bytes.size();
        bytes.append(16, '\x5a');
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(bytes.data());
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(bytes.data() + dos->e_lfanew);
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY] = {static_cast<DWORD>(at), 16};
        const fs::path signed_path = work / L"signed.exe";
        Write(signed_path, bytes);
        Payload s;
        Check(s.Open(signed_path, error) && s.Present() && s.Load(error), "payload found before certificate table");
        const fs::path un2 = work / L"uninstall2.exe";
        Check(s.WriteStub(un2, error), "stub from signed");
        std::string ub = Read(un2);
        const auto* dos2 = reinterpret_cast<const IMAGE_DOS_HEADER*>(ub.data());
        const auto* nt2 = reinterpret_cast<const IMAGE_NT_HEADERS64*>(ub.data() + dos2->e_lfanew);
        Check(nt2->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].Size == 0, "stub security directory cleared");
    }

    // ---- 损坏：改一个字节，SHA-256 必须拒绝
    {
        std::string bytes = Read(setup);
        bytes[bytes.size() - sizeof(Trailer) - 100] ^= 0x40;
        const fs::path bad = work / L"bad.exe";
        Write(bad, bytes);
        Payload b;
        Check(b.Open(bad, error) && b.Present() && !b.Load(error), "corruption rejected");
    }

    // ---- 路径规则
    Check(SafeRelativePath(L"licenses\\a.txt") && !SafeRelativePath(L"..\\evil.dll") && !SafeRelativePath(L"C:\\x") &&
              !SafeRelativePath(L"\\root") && !SafeRelativePath(L"a\\..\\b") && !SafeRelativePath(L"a\\\\b"),
          "safe relative path");
    Check(NormalizePickedDir(L"D:\\Tools") == fs::path(L"D:\\Tools\\LumenPDF"), "picked dir gets LumenPDF");
    Check(NormalizePickedDir(L"D:\\Apps\\LumenPDF") == fs::path(L"D:\\Apps\\LumenPDF"), "picked LumenPDF kept");
    Check(!CheckInstallDir(L"relative\\dir", 1).empty() && !CheckInstallDir(L"\\\\server\\share\\x", 1).empty(), "reject odd locations");
    Check(CheckInstallDir(work / L"target" / L"LumenPDF", 1024).empty(), "writable location accepted");
    Check(!fs::exists(work / L"target"), "check creates nothing");

    // ---- 沙盒完整安装 → 升级（删掉旧文件）→ 卸载
    SetSandbox(true);
    const fs::path dir = work / L"target" / L"LumenPDF";
    auto quiet = [](float, const std::wstring&) {};
    Options o;
    o.dir = dir;
    o.desktop = false;
    Write(dir / L"unins000.exe", "legacy");   // 假装是 Inno 装的
    Payload i1;
    Check(i1.Open(setup, error), "reopen");
    Outcome r = Install(i1, o, quiet);
    Check(r.status == Status::Ok, "sandbox install");
    if (r.status != Status::Ok) std::printf("  %s\n", ToUtf8(r.message).c_str());
    Check(Read(dir / L"LumenPDF.exe") == exe_bytes && fs::exists(dir / L"licenses" / L"许可.txt") && fs::exists(dir / kUninstaller), "files placed");
    Check(!fs::exists(dir / L"unins000.exe"), "legacy uninstaller removed");
    Check(fs::exists(dir / kFileList), "file list written");
    Check(FindExisting().found && FindExisting().version == L"9.9.9", "uninstall entry readable");
    // 第二版少了 lumatext.dll、LumenPDF.exe 变了
    fs::remove(src / L"lumatext.dll");
    Write(src / L"LumenPDF.exe", exe_bytes + "v2");
    const fs::path setup2 = work / L"v2.exe";
    Check(Pack(stub, src, "9.9.10", setup2, stats, error), "pack v2");
    Payload i2;
    Check(i2.Open(setup2, error), "open v2");
    r = Install(i2, o, quiet);
    Check(r.status == Status::Ok, "sandbox upgrade");
    Check(Read(dir / L"LumenPDF.exe") == exe_bytes + "v2", "exe upgraded");
    Check(!fs::exists(dir / L"lumatext.dll"), "stale file removed on upgrade");
    bool leftovers = false;
    for (auto& e : fs::recursive_directory_iterator(dir)) leftovers |= e.path().extension() == L".lpdf-new" || e.path().extension() == L".lpdf-old";
    Check(!leftovers, "no staging leftovers");
    Write(dir / L"mine.txt", "user file");   // 用户自己放进来的文件不该被删
    r = Uninstall(dir, false, quiet);
    Check(r.status == Status::Ok, "sandbox uninstall");
    Check(!fs::exists(dir / L"LumenPDF.exe") && !fs::exists(dir / kUninstaller) && !fs::exists(dir / L"licenses"), "files removed");
    Check(fs::exists(dir / L"mine.txt"), "foreign file kept");
    Check(!FindExisting().found, "uninstall entry removed");

    std::printf("%s %d/%d\n", failures ? "SETUP TESTS FAILED" : "SETUP TESTS ALL PASS", checks - failures, checks);
    return failures ? 1 : 0;
}

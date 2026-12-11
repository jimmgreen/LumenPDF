// lpdf_pack —— 把便携目录打进自写安装程序（参考 Pulse 的 tools/pack_installer）。
//   lpdf_pack --stub LumenPDFSetup.exe --source dist\LumenPDF-0.4.0-win-x64 --version 0.4.0 --out dist\LumenPDF-0.4.0-setup.exe
// 载荷格式见 setup_payload.h。签名请在打包之后做（证书表追加在尾部之后，安装程序能识别）。
#include "setup_payload.h"

#include <cstdio>
#include <string>

int wmain(int argc, wchar_t** argv) {
    using namespace lpdf::setup;
    fs::path stub, source, out;
    std::string version;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::wstring key = argv[i];
        if (key == L"--stub") stub = argv[i + 1];
        else if (key == L"--source") source = argv[i + 1];
        else if (key == L"--out") out = argv[i + 1];
        else if (key == L"--version") version = ToUtf8(argv[i + 1]);
    }
    if (stub.empty() || source.empty() || out.empty() || version.empty()) {
        std::fwprintf(stderr, L"用法：lpdf_pack --stub <LumenPDFSetup.exe> --source <目录> --version <x.y.z> --out <setup.exe>\n");
        return 64;
    }
    PackStats stats;
    std::wstring error;
    if (!Pack(stub, source, version, out, stats, error)) {
        std::fwprintf(stderr, L"PACK FAILED: %ls\n", error.c_str());
        return 1;
    }
    std::wprintf(L"PACKED %ls files=%zu raw=%llu compressed=%llu (%.1f%%) output=%llu\n", out.c_str(), stats.files,
                 static_cast<unsigned long long>(stats.raw), static_cast<unsigned long long>(stats.compressed),
                 stats.raw ? 100.0 * static_cast<double>(stats.compressed) / static_cast<double>(stats.raw) : 0.0,
                 static_cast<unsigned long long>(stats.output));
    return 0;
}

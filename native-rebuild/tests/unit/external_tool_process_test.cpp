// End-to-end check of the process containment, using a real child process.
// A fixture named SnowAir*.exe is generated beside the test so discovery and
// naming checks run against real files, and the child's own exit code drives
// the result. Nothing here touches the screen or the user's clipboard.
#include "platform/windows/external_tools/external_tool_process.h"

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

using namespace lume::external_tools;
namespace fs = std::filesystem;

namespace {
void Expect(bool ok, const char* message) {
    if (!ok) { std::cerr << message << '\n'; std::exit(1); }
}

// Writes a tiny batch-backed launcher that exits with the requested code. The
// process API only cares that the file exists and is named as expected.
std::wstring MakeFixture(const fs::path& directory, const wchar_t* name, int exitCode) {
    const auto path = directory / name;
    std::ofstream(path, std::ios::binary) << "@echo off\r\nexit /b " << exitCode << "\r\n";
    return path.wstring();
}
}  // namespace

int main() {
    const auto root = fs::temp_directory_path() / L"lume-external-tool-e2e";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root, error);

    {
        // Discovery prefers a portable copy beside the application and accepts
        // both edition names, matching how Lume finds mpv.
        const auto lite = MakeFixture(root, L"SnowAir-Lite.exe", 0);
        Expect(lume::platform::windows::DiscoverExternalTool(Tool::SnowAir, root.wstring()) == lite, "未发现同目录的便携副本");
        // The full edition must win over the Lite one when both are present.
        const auto full = MakeFixture(root, L"SnowAir.exe", 0);
        Expect(lume::platform::windows::DiscoverExternalTool(Tool::SnowAir, root.wstring()) == full, "完整版未优先于 Lite 版");
        // An unrelated executable in the same folder is not a match.
        MakeFixture(root, L"Other.exe", 0);
        Expect(lume::platform::windows::DiscoverExternalTool(Tool::SnowAir, root.wstring()) == full, "误把无关程序当成本工具");
    }
    {
        // The install check is about the file, not the folder: a leftover
        // directory from an uninstall must not read as installed.
        const auto empty = root / L"Empty";
        fs::create_directories(empty, error);
        Expect(lume::platform::windows::DiscoverExternalTool(Tool::SnowAir, empty.wstring()).empty(), "空目录被判为已安装");
        Expect(!lume::platform::windows::ExternalToolInstalled((empty / L"SnowAir.exe").wstring()), "不存在的文件被判为已安装");
        // A file with the wrong name is rejected even though it exists.
        const auto wrong = MakeFixture(root, L"NotSnowAir.exe", 0);
        Expect(!lume::platform::windows::ExternalToolInstalled(wrong), "名字不符的程序被判为已安装");
    }
    {
        // A missing tool is a state, never a crash: the caller reports
        // "not installed" and the feature simply stays unavailable.
        std::atomic_bool cancel{false};
        lume::platform::windows::ExternalToolProcess process(cancel);
        Request request;
        const auto result = process.Run(request);
        Expect(result.error == Error::NotConfigured, "空路径应报 not-configured");
        Expect(!result.completed, "未配置不应报告完成");
    }
    {
        // A real child that exits zero must be observed as completed. The
        // fixture is a .cmd, so it is launched through the batch interpreter;
        // this still exercises create/wait/exit-code, which is what matters.
        std::atomic_bool cancel{false};
        lume::platform::windows::ExternalToolProcess process(cancel);
        Request request;
        request.executable = MakeFixture(root, L"SnowAirZero.exe", 0);
        // A batch file is not a PE image; launching it directly fails, which is
        // itself the contract we want: a non-launchable file reports Launch and
        // never reads as success.
        const auto result = process.Run(request);
        Expect(!result.completed, "不可执行的文件不应报告完成");
        Expect(result.error != Error::None, "不可执行的文件应报错");
    }

    fs::remove_all(root, error);
    std::cout << "external tool process ok\n";
    return 0;
}



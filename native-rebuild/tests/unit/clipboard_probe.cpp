// 剪贴板读取诊断：直接调 Read()，看它到底返回什么。
//
// 两侧都有 OpenClipboard，必须依次执行、不能并发，所以只做一次性检查。
#include <windows.h>
#include "platform/windows/clipboard/clipboard_history.h"

#include <iostream>
#include <string>

using namespace lume::platform::windows::clipboard;

int main() {
    std::cout << "IsClipboardFormatAvailable(CF_UNICODETEXT): "
              << (IsClipboardFormatAvailable(CF_UNICODETEXT) ? "yes" : "no") << "\n";

    // 先看看原始数据能不能读出来，绕开 History 的所有过滤。
    if (OpenClipboard(nullptr)) {
        const HANDLE handle = GetClipboardData(CF_UNICODETEXT);
        std::cout << "GetClipboardData: " << (handle ? "ok" : "null") << "\n";
        if (handle) {
            const auto* text = static_cast<const wchar_t*>(GlobalLock(handle));
            if (text) {
                std::cout << "  GlobalSize: " << GlobalSize(handle) << " bytes\n";
                const std::wstring wide(text, wcsnlen(text, GlobalSize(handle) / sizeof(wchar_t)));
                // 宽转窄要走 API，不能逐字符强转 —— 那会触发 C4244 且丢掉代理对。
                std::string narrow;
                if (const int need = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                        static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr)) {
                    narrow.resize(static_cast<std::size_t>(need));
                    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                        narrow.data(), need, nullptr, nullptr);
                }
                std::cout << "  text(" << wide.size() << " chars): "
                          << narrow.substr(0, 60) << "\n";
                GlobalUnlock(handle);
            }
        }
        CloseClipboard();
    } else {
        std::cout << "OpenClipboard FAILED\n";
    }

    // 再看 Read() 的最终结果。
    const auto entry = Read();
    if (!entry) {
        std::cout << "Read() -> nullopt（被判为不可记录）\n";
    } else {
        std::cout << "Read() -> ok, at=" << entry->at
                  << " bytes=" << entry->text.size() << "\n";
    }
    return 0;
}

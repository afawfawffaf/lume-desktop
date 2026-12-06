// 字段表对拍：ui/application-settings-fields.js 是唯一事实源。
// 本测试断言 cpp 解析器接受表里的每个字段、拒绝表外的字段名。
// 加设置时：改 fields.js，再在这里加一行（故意的重复，让漂移在测试期可见）。
#include "core/ui/application_settings_page_protocol.h"
#include <iostream>
#include <string>
#include <utility>

using lume::ui::ParseApplicationSettingsPageJson;

namespace {
void Check(bool ok, const char* why) {
    if (!ok) { std::cerr << "FAIL: " << why << '\n'; std::exit(1); }
}
std::wstring Command(const std::string& action, const std::string& valueLiteral) {
    const std::wstring wide(action.begin(), action.end());
    const std::wstring value(valueLiteral.begin(), valueLiteral.end());
    return L"{\"version\":1,\"scope\":\"app-settings\",\"action\":\"" + wide +
        L"\",\"value\":" + value + L"}";
}
}

int main() {
    // 与 ui/application-settings-fields.js 的 APPLICATION_SETTINGS_FIELDS 一一对应。
    const std::pair<const char*, const char*> booleanFields[] = {
        {"balancedMode","true"},{"autostart","true"},{"dynamicWallpaper","false"}};
    for (const auto& [name, value] : booleanFields) {
        const auto parsed = ParseApplicationSettingsPageJson(Command(name, value));
        Check(parsed.has_value(), name);
        Check(parsed->flag == (std::string(value) == "true"), name);
    }
    const auto language = ParseApplicationSettingsPageJson(Command("language", "\"en\""));
    Check(language.has_value() && language->language == "en", "language");
    const auto scale = ParseApplicationSettingsPageJson(Command("interfaceScale", "60"));
    Check(scale.has_value() && scale->scalePercent == 60, "interfaceScale");
    // 表外字段必须被拒：这行保证"JS 加了字段但 cpp 没跟上"立刻失败。
    Check(!ParseApplicationSettingsPageJson(Command("nonexistentField", "true")).has_value(),
        "unknown field rejected");
    std::cout << "application settings fields cross-check passed\n";
}

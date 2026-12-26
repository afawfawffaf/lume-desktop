#pragma once
#include "core/music/music_library.h"
#include <functional>
#include <map>

namespace lume::music {
struct RecordingVersion {
    std::string preferred;
    std::string label;
};
using RecordingGroups = std::map<std::string, RecordingVersion>;
std::wstring RecordingKey(std::string_view text);
RecordingGroups FindRecordings(const std::vector<LibraryEntry>&, const std::function<bool()>& cancelled);
}

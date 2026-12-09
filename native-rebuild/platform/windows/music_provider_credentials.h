#pragma once
#include "core/music/music_provider_account.h"
#include <filesystem>
#include <string_view>

namespace lume::music::auth {
// Each provider uses a separate, path-bound current-user DPAPI file.
Json LoadCredentials(const std::filesystem::path& root, Provider);
void SaveCredentials(const std::filesystem::path& root, Provider, const Json&);
void ClearCredentials(const std::filesystem::path& root, Provider);

// The same storage keyed by a plain label, for a credential that is not a music
// provider. Bilibili's MV session uses this: it shares the container format and
// DPAPI protection without widening the `Provider` enum the account page asserts.
// Failures throw, matching the provider overloads.
Json LoadCredentials(const std::filesystem::path& root, std::string_view label);
void SaveCredentials(const std::filesystem::path& root, std::string_view label, const Json&);
void ClearCredentials(const std::filesystem::path& root, std::string_view label);
}  // namespace lume::music::auth

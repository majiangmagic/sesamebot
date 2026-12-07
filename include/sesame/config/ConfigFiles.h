#pragma once

#include <filesystem>

#include <nlohmann/json.hpp>

namespace sesame
{
    std::filesystem::path ConfigDirectory();
    nlohmann::json ReadConfigObject(const std::filesystem::path& file);
    nlohmann::json LoadPluginConfig(const char* name, const char* legacyFile = nullptr);
}

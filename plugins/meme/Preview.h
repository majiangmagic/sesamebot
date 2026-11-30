#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace meme
{
    std::string Base64(const std::string& bytes);
    std::string Thumbnail(const std::filesystem::path& path);
    std::string ContactSheet(const std::vector<std::pair<int, std::filesystem::path>>& tiles);
}

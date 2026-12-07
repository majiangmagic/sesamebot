#include "sesame/config/ConfigFiles.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

#include <nlohmann/json.hpp>
#include <windows.h>

#include "sesame/config/ConfigManager.h"

namespace sesame
{
    namespace
    {
        namespace fs = std::filesystem;
        using Json = nlohmann::json;

        void ApplyPluginOverrides(Json& config, const Json& overrides)
        {
            for (const auto& field : overrides.items())
            {
                if (field.value().is_null()) continue;
                if (field.value().is_object())
                {
                    auto& section = config[field.key()];
                    if (!section.is_object()) section = Json::object();
                    ApplyPluginOverrides(section, field.value());
                }
                else
                {
                    config[field.key()] = field.value();
                }
            }
        }

        Json ReadPluginFile(const fs::path& file)
        {
            try
            {
                return ReadConfigObject(file);
            }
            catch (const std::exception& error)
            {
                std::cerr << error.what() << '\n';
                return nullptr;
            }
        }
    }

    std::filesystem::path ConfigDirectory()
    {
        const auto configured = ConfigManager::ReadEnvironment("SESAME_CONFIG_DIRECTORY", "");
        if (!configured.empty()) return fs::absolute(fs::u8path(configured));

        std::wstring executable(32768, L'\0');
        const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                                static_cast<DWORD>(executable.size()));
        if (length == 0 || length >= executable.size()) return fs::absolute("config");

        executable.resize(length);
        const auto runtime = fs::path(executable).parent_path();
        const auto build = runtime.parent_path();
        if (runtime.filename() == L"bin" && build.filename() == L"build")
        {
            const auto project = build.parent_path() / "config";
            if (fs::is_regular_file(project / "framework.json")) return project;
        }
        return runtime / "config";
    }

    nlohmann::json ReadConfigObject(const std::filesystem::path& file)
    {
        std::ifstream input(file, std::ios::binary);
        if (!input)
        {
            if (!fs::exists(file)) return nullptr;
            throw std::runtime_error("Cannot read configuration file " + file.u8string());
        }
        auto config = Json::parse(input, nullptr, false);
        if (!config.is_object())
            throw std::runtime_error("Expected a JSON object in " + file.u8string());
        return config;
    }

    nlohmann::json LoadPluginConfig(const char* name, const char* legacyFile)
    {
        const auto directory = ConfigDirectory();
        const auto file = std::string(name) + ".json";
        const auto current = directory / "plugins" / file;
        const auto runtime = fs::absolute("config");
        auto config = ReadPluginFile(directory / file);
        if (config.is_null() && directory != runtime)
            config = ReadPluginFile(runtime / file);
        if (config.is_null() && legacyFile)
        {
            config = ReadPluginFile(directory / "legacy" / legacyFile);
            if (config.is_null() && directory != runtime)
                config = ReadPluginFile(runtime / "legacy" / legacyFile);
        }
        if (config.is_null()) config = Json::object();
        const auto overrides = ReadPluginFile(current);
        if (overrides.is_object()) ApplyPluginOverrides(config, overrides);
        return config;
    }
}

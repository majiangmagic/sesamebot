#pragma once

#include <filesystem>
#include <map>
#include <mutex>

#include <nlohmann/json.hpp>

#include "sesame/config/ConfigManager.h"
#include "sesame/contract/ILlmClient.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    struct ModelRouting
    {
        std::shared_ptr<ILlmClient> chat;
        std::shared_ptr<ILlmClient> vision;
        std::map<std::string, std::shared_ptr<ILlmClient>> plugins;
        std::string chatProvider;
        bool chatReady = false;

        std::shared_ptr<ILlmClient> ForPlugin(const std::string& name, bool image) const;
    };

    class ModelProviders
    {
    public:
        ModelProviders(const RuntimeConfig& config, std::filesystem::path file,
                       std::shared_ptr<ILogger> logger);

        ModelRouting Snapshot() const;
        nlohmann::json Settings() const;
        nlohmann::json Save(const nlohmann::json& request);

    private:
        ModelRouting Build(const nlohmann::json& settings) const;
        nlohmann::json PublicSettings() const;

        const RuntimeConfig m_config;
        const std::filesystem::path m_file;
        const std::shared_ptr<ILogger> m_logger;
        mutable std::mutex m_mutex;
        nlohmann::json m_settings;
        ModelRouting m_routing;
        std::uint64_t m_revision = 0;
    };
}

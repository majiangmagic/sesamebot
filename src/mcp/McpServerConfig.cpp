#include "sesame/mcp/McpServerConfig.h"

#include <nlohmann/json.hpp>

namespace
{
    // 取字符串字段，缺失或类型不对时返回空串
    std::string ReadString(const nlohmann::json& node, const char* key)
    {
        const auto iterator = node.find(key);
        if (iterator == node.end() || !iterator->is_string())
        {
            return std::string();
        }
        return iterator->get<std::string>();
    }

    // 取整数字段，缺失或类型不对时用后备值
    int ReadInteger(const nlohmann::json& node, const char* key, int fallback)
    {
        const auto iterator = node.find(key);
        if (iterator == node.end() || !iterator->is_number_integer())
        {
            return fallback;
        }
        return iterator->get<int>();
    }

    // 取布尔字段，缺失或类型不对时用后备值
    bool ReadBoolean(const nlohmann::json& node, const char* key, bool fallback)
    {
        const auto iterator = node.find(key);
        if (iterator == node.end() || !iterator->is_boolean())
        {
            return fallback;
        }
        return iterator->get<bool>();
    }

    // 取字符串数组字段，非数组时返回空
    std::vector<std::string> ReadStringArray(const nlohmann::json& node, const char* key)
    {
        std::vector<std::string> items;
        const auto iterator = node.find(key);
        if (iterator == node.end() || !iterator->is_array())
        {
            return items;
        }
        for (const auto& item : *iterator)
        {
            if (item.is_string())
            {
                items.push_back(item.get<std::string>());
            }
        }
        return items;
    }

    std::string ReadHostArguments(const nlohmann::json& node, sesame::McpServerConfig& server)
    {
        const auto bindings = node.find("hostArguments");
        if (bindings == node.end())
        {
            return {};
        }
        if (!bindings->is_object())
        {
            return "hostArguments must be an object";
        }
        for (const auto& tool : bindings->items())
        {
            if (tool.key().empty() || !tool.value().is_object() || tool.value().empty())
            {
                return "hostArguments requires a named tool and a non-empty argument map";
            }
            auto& arguments = server.workspaceArguments[tool.key()];
            for (const auto& argument : tool.value().items())
            {
                if (argument.key().empty() || argument.value() != "sessionWorkspace")
                {
                    return "tool " + tool.key() + " has invalid host argument binding for '" +
                           argument.key() + "' (expected sessionWorkspace)";
                }
                arguments.push_back(argument.key());
            }
        }
        return {};
    }
}

namespace sesame
{
    std::vector<McpServerConfig> McpServerConfig::ParseList(const std::string& jsonText,
                                                            std::string& failureReason)
    {
        std::vector<McpServerConfig> servers;
        if (jsonText.empty())
        {
            return servers;
        }

        nlohmann::json root;
        try
        {
            root = nlohmann::json::parse(jsonText);
        }
        catch (const std::exception& error)
        {
            failureReason = std::string("invalid json: ") + error.what();
            return servers;
        }

        if (!root.is_array())
        {
            failureReason = "SESAME_MCP_SERVERS must be a json array";
            return servers;
        }

        int index = 0;
        for (const auto& item : root)
        {
            ++index;
            if (!item.is_object())
            {
                continue;
            }

            McpServerConfig server;
            server.command = ReadString(item, "command");
            if (server.command.empty())
            {
                // 没有命令行就没有可启动的东西，直接跳过这一条
                continue;
            }

            server.name = ReadString(item, "name");
            if (server.name.empty())
            {
                server.name = "server" + std::to_string(index);
            }
            server.workingDirectory = ReadString(item, "cwd");
            server.prefix = ReadString(item, "prefix");
            server.skipTools = ReadStringArray(item, "skip");
            server.timeoutSeconds = ReadInteger(item, "timeoutSeconds", 120);
            server.enabled = ReadBoolean(item, "enabled", true);
            const std::string error = ReadHostArguments(item, server);
            if (!error.empty())
            {
                if (!failureReason.empty())
                {
                    failureReason += "\n";
                }
                failureReason += "server " + server.name + " skipped: " + error;
                continue;
            }
            servers.push_back(std::move(server));
        }
        return servers;
    }
}

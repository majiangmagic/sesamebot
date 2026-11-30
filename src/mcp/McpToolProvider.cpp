#include "sesame/mcp/McpToolProvider.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "sesame/mcp/McpSession.h"
#include "sesame/storage/SessionWorkspace.h"

namespace
{
    // 描述截断长度，避免超长说明吃掉上下文
    const std::size_t kDescriptionLimit = 1600;

    // 工具名总长度上限
    const std::size_t kToolNameLimit = 64;

    // 提示里最多点名多少个工具
    const std::size_t kHintToolLimit = 16;

    // 截断长文本
    std::string Truncate(const std::string& text, std::size_t limit)
    {
        if (text.size() <= limit)
        {
            return text;
        }
        return text.substr(0, limit) + "...";
    }

    // 工具名清洗：只留小写字母、数字、下划线，首字符必须是字母
    std::string SanitizeToolName(const std::string& source)
    {
        std::string result;
        result.reserve(source.size());
        for (char character : source)
        {
            const unsigned char code = static_cast<unsigned char>(character);
            if (isalnum(code) != 0)
            {
                result.push_back(static_cast<char>(tolower(code)));
            }
            else if (character == '-' || character == '_' || character == '.')
            {
                result.push_back('_');
            }
        }
        if (result.empty())
        {
            return std::string("tool");
        }
        if (isalpha(static_cast<unsigned char>(result[0])) == 0)
        {
            result.insert(result.begin(), 'x');
        }
        if (result.size() > kToolNameLimit)
        {
            result.resize(kToolNameLimit);
        }
        return result;
    }

    // 把一个远端 MCP 工具包成本地工具
    class RemoteTool final : public sesame::ITool
    {
    public:
        // 以会话、本地名、远端名、描述与 Schema 构造
        RemoteTool(sesame::McpSession* session, std::string name, std::string remoteName,
                   std::string description, std::string parametersJson,
                   std::vector<std::string> workspaceArguments)
            : m_session(session), m_name(std::move(name)), m_remoteName(std::move(remoteName)),
              m_description(std::move(description)),
              m_parametersJson(std::move(parametersJson)),
              m_workspaceArguments(std::move(workspaceArguments))
        {
        }

        // 返回本地工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 返回服务器给的描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // 返回服务器给的参数 Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 转发给服务器，并把结果摊平成文本与图片
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            if (m_session == nullptr)
            {
                return sesame::ToolResult::Failure("mcp session is not bound");
            }

            std::string effectiveArguments = argumentsJson;
            if (!m_workspaceArguments.empty())
            {
                try
                {
                    nlohmann::json arguments = nlohmann::json::parse(
                        argumentsJson.empty() ? "{}" : argumentsJson);
                    if (!arguments.is_object())
                    {
                        return sesame::ToolResult::Failure(
                            "video download arguments must be a JSON object");
                    }
                    const auto workspace = sesame::EnsureSessionWorkspace(context.GetTarget()).u8string();
                    for (const std::string& name : m_workspaceArguments)
                    {
                        arguments[name] = workspace;
                    }
                    effectiveArguments = arguments.dump();
                }
                catch (const std::exception& exception)
                {
                    return sesame::ToolResult::Failure(
                        std::string("cannot prepare MCP workspace arguments: ") + exception.what());
                }
            }

            sesame::McpCallResult callResult;
            std::string failureReason;
            if (!m_session->CallTool(m_remoteName, effectiveArguments, callResult, failureReason,
                                     m_workspaceArguments))
            {
                return sesame::ToolResult::Failure("mcp call failed: " + failureReason);
            }

            if (callResult.failed)
            {
                return sesame::ToolResult::Failure(callResult.text);
            }

            sesame::ToolResult result = sesame::ToolResult::Success(callResult.text);
            for (const std::string& uri : callResult.imageUrls)
            {
                result.AddImageUrl(uri);
            }
            return result;
        }

    private:
        // 所属会话
        sesame::McpSession* m_session = nullptr;

        // 本地工具名
        std::string m_name;

        // 远端工具名
        std::string m_remoteName;

        // 面向模型的描述
        std::string m_description;

        // 参数 Schema
        std::string m_parametersJson;

        std::vector<std::string> m_workspaceArguments;
    };
}

namespace sesame
{
    McpToolProvider::McpToolProvider(std::vector<McpServerConfig> servers,
                                     std::shared_ptr<ILogger> logger)
        : m_servers(std::move(servers)), m_logger(std::move(logger))
    {
    }

    McpToolProvider::~McpToolProvider()
    {
        Stop();
    }

    bool McpToolProvider::Conflicts(ToolRegistry& registry, const std::string& name)
    {
        return registry.Contains(name);
    }

    std::size_t McpToolProvider::StartAndRegister(ToolRegistry& registry)
    {
        for (const McpServerConfig& server : m_servers)
        {
            if (!server.enabled)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info,
                                    "mcp", "server " + server.name + " disabled by config");
                }
                continue;
            }

            auto session = std::make_unique<McpSession>(server.command, server.workingDirectory,
                                                        server.timeoutSeconds);
            std::string failureReason;
            if (!session->Start(failureReason))
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn,
                                    "mcp", "server " + server.name + " start failed: " +
                                               failureReason);
                }
                continue;
            }

            std::vector<McpToolDescriptor> descriptors;
            if (!session->ListTools(descriptors, failureReason))
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn,
                                    "mcp", "server " + server.name +
                                               " tools/list failed: " + failureReason);
                }
                session->Stop();
                continue;
            }

            const std::string prefix = server.prefix.empty() ? (server.name + "_")
                                                             : server.prefix;
            if (m_logger)
            {
                for (const auto& binding : server.workspaceArguments)
                {
                    const auto found = std::find_if(descriptors.begin(), descriptors.end(),
                        [&binding](const McpToolDescriptor& tool) { return tool.name == binding.first; });
                    if (found == descriptors.end())
                    {
                        m_logger->Write(LogLevel::Warn, "mcp", "server " + server.name +
                            " tools/list did not return configured tool " + binding.first);
                    }
                }
            }
            std::size_t registered = 0;
            for (const McpToolDescriptor& descriptor : descriptors)
            {
                if (std::find(server.skipTools.begin(), server.skipTools.end(),
                              descriptor.name) != server.skipTools.end())
                {
                    continue;
                }

                const std::string localName = SanitizeToolName(prefix + descriptor.name);
                if (Conflicts(registry, localName))
                {
                    if (m_logger)
                    {
                        m_logger->Write(LogLevel::Warn,
                                        "mcp", "tool name conflict, skipped: " + localName);
                    }
                    continue;
                }

                std::string description = descriptor.description;
                if (description.empty())
                {
                    description = "MCP tool " + descriptor.name;
                }

                const auto binding = server.workspaceArguments.find(descriptor.name);
                std::vector<std::string> workspaceArguments;
                if (binding != server.workspaceArguments.end())
                {
                    workspaceArguments = binding->second;
                    description = "文件输出目录由框架设为当前会话工作区。\n" + description;
                }
                const std::string schema = descriptor.BuildModelParameters(workspaceArguments, failureReason);
                if (schema.empty())
                {
                    if (m_logger)
                    {
                        m_logger->Write(LogLevel::Warn, "mcp", "server " + server.name +
                            " skipped tool: " + failureReason);
                    }
                    continue;
                }
                m_tools.push_back(std::make_unique<RemoteTool>(
                    session.get(), localName, descriptor.name,
                    Truncate(description, kDescriptionLimit), schema, std::move(workspaceArguments)));
                registry.Register(m_tools.back().get());
                m_toolNames.push_back(localName);
                ++registered;
            }

            if (m_logger)
            {
                m_logger->Write(LogLevel::Info,
                                "mcp", "server " + server.name + " tools=" +
                                           std::to_string(registered) + "/" +
                                           std::to_string(descriptors.size()) +
                                           " prefix=" + prefix);
            }
            m_sessions.push_back(std::move(session));
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info,
                            "mcp", "servers=" + std::to_string(m_sessions.size()) +
                                       " tools=" + std::to_string(m_tools.size()));
        }
        return m_tools.size();
    }

    std::size_t McpToolProvider::GetToolCount() const
    {
        return m_tools.size();
    }

    const std::vector<std::string>& McpToolProvider::GetToolNames() const
    {
        return m_toolNames;
    }

    std::string McpToolProvider::BuildHint() const
    {
        if (m_tools.empty())
        {
            return std::string();
        }

        std::string hint = "能用 MCP 接进来的外部能力（工具名带前缀）：";
        const std::size_t count = std::min(m_toolNames.size(), kHintToolLimit);
        for (std::size_t index = 0; index < count; ++index)
        {
            if (index > 0)
            {
                hint += "、";
            }
            hint += m_toolNames[index];
        }
        if (m_toolNames.size() > count)
        {
            hint += " 等 " + std::to_string(m_toolNames.size()) + " 个";
        }
        return hint;
    }

    void McpToolProvider::Stop()
    {
        for (const std::unique_ptr<McpSession>& session : m_sessions)
        {
            session->Stop();
        }
    }
}

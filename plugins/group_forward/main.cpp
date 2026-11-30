// SesameBot 插件：群消息转发与跨群广播。
//
// 对应原 Python 插件 astrbot_plugin_sesame_group_forward 的核心能力，
// 重构为两个模型工具：
//   forward_message_to_group  把指定 message_id 的原消息转发到目标群
//   broadcast_content_to_group   向目标群发送新内容
//
// 该插件只依赖头文件与 nlohmann/json（header-only），不链接宿主库。

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "sesame/plugin/PluginAbi.h"
#include "sesame/tools/ITool.h"

namespace
{
    // 从参数 JSON 中取出整数，缺失或非法时返回 0
    std::int64_t ReadIntegerArgument(const nlohmann::json& arguments, const char* key)
    {
        const auto iterator = arguments.find(key);
        if (iterator == arguments.end())
        {
            return 0;
        }
        if (iterator->is_number_integer())
        {
            return iterator->get<std::int64_t>();
        }
        if (iterator->is_string())
        {
            try
            {
                return std::stoll(iterator->get<std::string>());
            }
            catch (...)
            {
                return 0;
            }
        }
        return 0;
    }

    using nlohmann::json;

    std::string StringField(const json& object, const char* key)
    {
        const auto value = object.find(key);
        return value != object.end() && value->is_string() ? value->get<std::string>() : "";
    }

    std::string MediaSource(const json& segment)
    {
        const auto url = StringField(segment, "url");
        if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0)
        {
            return url;
        }
        auto path = StringField(segment, "path");
        if (path.empty()) path = StringField(segment, "file");
        if (path.empty() || path.rfind("file://", 0) == 0) return path;
        const std::string absolutePath =
            std::filesystem::absolute(std::filesystem::u8path(path)).generic_u8string();
        std::string encodedPath;
        encodedPath.reserve(absolutePath.size());
        constexpr char hex[] = "0123456789ABCDEF";
        for (const unsigned char character : absolutePath)
        {
            const bool unreserved =
                (character >= 'a' && character <= 'z') ||
                (character >= 'A' && character <= 'Z') ||
                (character >= '0' && character <= '9') ||
                character == '-' || character == '_' || character == '.' || character == '~';
            if (unreserved || character == '/' || character == ':')
            {
                encodedPath.push_back(static_cast<char>(character));
            }
            else
            {
                encodedPath.push_back('%');
                encodedPath.push_back(hex[character >> 4]);
                encodedPath.push_back(hex[character & 0x0F]);
            }
        }
        return "file:///" + encodedPath;
    }

    struct BroadcastPayload
    {
        std::string action = "send_group_msg";
        json params = json::object();
    };

    BroadcastPayload BuildBroadcast(const json& arguments)
    {
        BroadcastPayload payload;
        json message = json::array();
        const auto content = arguments.find("content");
        if (content == arguments.end())
        {
            const auto text = StringField(arguments, "text");
            if (text.empty()) throw std::invalid_argument("text or content is required");
            message.push_back({{"type", "text"}, {"data", {{"text", text}}}});
            payload.params["message"] = std::move(message);
            return payload;
        }
        if (!content->is_array() || content->empty() || content->size() > 20)
        {
            throw std::invalid_argument("content must contain 1 to 20 message segments");
        }
        for (const auto& segment : *content)
        {
            if (!segment.is_object()) throw std::invalid_argument("message segment must be an object");
            const auto type = StringField(segment, "type");
            if (type == "text" || type == "plain")
            {
                const auto text = StringField(segment, "text");
                if (!text.empty()) message.push_back({{"type", "text"}, {"data", {{"text", text}}}});
            }
            else if (type == "image" || type == "picture" || type == "photo" || type == "video")
            {
                const auto source = MediaSource(segment);
                if (source.empty()) throw std::invalid_argument(type + " requires path or url");
                message.push_back({{"type", type == "video" ? "video" : "image"},
                                   {"data", {{"file", source}}}});
            }
            else if (type == "card" || type == "json")
            {
                const auto card = segment.value("data", segment.value("json", json()));
                if (!(card.is_object() || card.is_string()))
                {
                    throw std::invalid_argument("card requires JSON in data");
                }
                const auto data = card.is_string() ? card.get<std::string>() : card.dump();
                if (!json::parse(data, nullptr, false).is_object())
                {
                    throw std::invalid_argument("card data must be a JSON object");
                }
                message.push_back({{"type", "json"}, {"data", {{"data", data}}}});
            }
            else if (type == "forward")
            {
                if (const auto nodes = segment.find("nodes"); nodes != segment.end())
                {
                    if (content->size() != 1 || !nodes->is_array() || nodes->empty())
                    {
                        throw std::invalid_argument("forward nodes must be a nonempty array in a standalone segment");
                    }
                    for (const auto& node : *nodes)
                    {
                        if (!node.is_object() || StringField(node, "type") != "node" ||
                            !node.contains("data") || !node["data"].is_object())
                        {
                            throw std::invalid_argument("forward nodes must be OneBot node objects with data");
                        }
                    }
                    payload.action = "send_group_forward_msg";
                    payload.params["messages"] = *nodes;
                    return payload;
                }
                auto id = StringField(segment, "id");
                if (id.empty()) id = StringField(segment, "res_id");
                if (id.empty()) throw std::invalid_argument("forward requires id or nodes");
                message.push_back({{"type", "forward"}, {"data", {{"id", id}}}});
            }
            else
            {
                throw std::invalid_argument("unsupported message segment: " + type);
            }
        }
        if (message.empty()) throw std::invalid_argument("content has no sendable segments");
        payload.params["message"] = std::move(message);
        return payload;
    }

    // 把已有消息转发到目标群
    class ForwardMessageTool final : public sesame::ITool
    {
    public:
        // 构造时准备名称、描述与参数 Schema
        ForwardMessageTool()
        {
            m_name = "forward_message_to_group";
            m_description =
                "Forward an existing message (by its message_id) into another group.\n"
                "Use this when the user asks to forward/转一条已有消息到别的群。\n"
                "The original message keeps its author and content; nothing is rewritten.\n"
                "Args:\n"
                "    group_id(integer): target group number, digits only\n"
                "    message_id(integer): the message id to forward, can be negative";
            m_parametersJson =
                R"({"type":"object","properties":{"group_id":{"type":"integer","description":"Target group number"},"message_id":{"type":"integer","description":"Message id to forward"}},"required":["group_id","message_id"]})";
        }

        // 绑定宿主上下文，用于调用 OneBot 动作
        void BindContext(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 返回工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 返回面向模型的描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // 返回参数 Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 执行转发
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            nlohmann::json arguments;
            try
            {
                arguments = nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(std::string("invalid arguments json: ") +
                                                   error.what());
            }

            const std::int64_t groupId = ReadIntegerArgument(arguments, "group_id");
            const std::int64_t messageId = ReadIntegerArgument(arguments, "message_id");

            if (groupId <= 0)
            {
                return sesame::ToolResult::Failure("group_id must be a positive number");
            }
            if (messageId == 0)
            {
                return sesame::ToolResult::Failure("message_id is required");
            }

            nlohmann::json params;
            params["group_id"] = groupId;
            params["message_id"] = messageId;

            const std::string data =
                m_context->CallAction("forward_group_single_msg", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "forward failed: " + m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("forwarded to group " + std::to_string(groupId));
        }

    private:
        // 宿主上下文
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 工具描述
        std::string m_description;

        // 参数 Schema
        std::string m_parametersJson;
    };

    // 向目标群发送一段新文本
    class BroadcastContentTool final : public sesame::ITool
    {
    public:
        // 构造时准备名称、描述与参数 Schema
        BroadcastContentTool()
        {
            m_name = "broadcast_content_to_group";
            m_description =
                "Send new content to one QQ group. "
                "Use text for plain text, or content for ordered segments: "
                "{type:text,text}, {type:image|video,path or direct media URL}, {type:card,data}. "
                "For a Bilibili or Douyin page, download the video first, then use the returned "
                "file path, e.g. content:[{\"type\":\"video\",\"path\":\"D:/media/clip.mp4\"}]. "
                "Send a text link only when the user asks for a link. Also supports "
                "{type:forward,id} for an existing chat record or {type:forward,nodes} "
                "alone for a new merged record. Nodes are OneBot objects with type=node and data.";
            m_parametersJson =
                R"json({"type":"object","properties":{"group_id":{"type":"integer"},"text":{"type":"string"},"content":{"type":"array","items":{"type":"object"},"maxItems":20}},"required":["group_id"]})json";
        }

        // 绑定宿主上下文
        void BindContext(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 返回工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 返回面向模型的描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // 返回参数 Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 执行发送
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            nlohmann::json arguments;
            try
            {
                arguments = nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(std::string("invalid arguments json: ") +
                                                   error.what());
            }

            const std::int64_t groupId = ReadIntegerArgument(arguments, "group_id");

            if (groupId <= 0)
            {
                return sesame::ToolResult::Failure("group_id must be a positive number");
            }
            BroadcastPayload payload;
            try
            {
                payload = BuildBroadcast(arguments);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(error.what());
            }

            payload.params["group_id"] = groupId;
            const auto data = m_context->CallAction(payload.action, payload.params.dump());
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "send failed: " + m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("sent to group " + std::to_string(groupId));
        }

    private:
        // 宿主上下文
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 工具描述
        std::string m_description;

        // 参数 Schema
        std::string m_parametersJson;
    };

    // 从参数 JSON 中取出一组群号，返回去重后的正整数列表
    std::vector<std::int64_t> ReadGroupList(const nlohmann::json& arguments)
    {
        std::vector<std::int64_t> groups;
        const auto iterator = arguments.find("group_ids");
        if (iterator == arguments.end() || !iterator->is_array())
        {
            return groups;
        }

        for (const auto& item : *iterator)
        {
            std::int64_t value = 0;
            if (item.is_number_integer())
            {
                value = item.get<std::int64_t>();
            }
            else if (item.is_string())
            {
                try
                {
                    value = std::stoll(item.get<std::string>());
                }
                catch (...)
                {
                    value = 0;
                }
            }

            if (value > 0 && std::find(groups.begin(), groups.end(), value) == groups.end())
            {
                groups.push_back(value);
            }
        }
        return groups;
    }

    // 把一条消息转发到多个群
    class ForwardMessageToGroupsTool final : public sesame::ITool
    {
    public:
        // 构造时准备名称、描述与参数 Schema
        ForwardMessageToGroupsTool()
        {
            m_name = "forward_message_to_groups";
            m_description =
                "Forward one existing message into several groups at once.\n"
                "Use this when the user names multiple target groups for the same message.\n"
                "Partial success is reported per group; do not retry the groups that succeeded.\n"
                "Args:\n"
                "    group_ids(array of integer): target group numbers\n"
                "    message_id(integer): the message id to forward";
            m_parametersJson =
                R"({"type":"object","properties":{"group_ids":{"type":"array","items":{"type":"integer"},"description":"Target group numbers"},"message_id":{"type":"integer","description":"Message id to forward"}},"required":["group_ids","message_id"]})";
        }

        // 绑定宿主上下文
        void BindContext(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 返回工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 返回面向模型的描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // 返回参数 Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 逐个目标执行转发
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            nlohmann::json arguments;
            try
            {
                arguments = nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(std::string("invalid arguments json: ") +
                                                   error.what());
            }

            const std::vector<std::int64_t> groups = ReadGroupList(arguments);
            const std::int64_t messageId = ReadIntegerArgument(arguments, "message_id");

            if (groups.empty())
            {
                return sesame::ToolResult::Failure("group_ids must contain at least one group");
            }
            if (messageId == 0)
            {
                return sesame::ToolResult::Failure("message_id is required");
            }

            std::string report;
            std::size_t succeeded = 0;

            for (const std::int64_t groupId : groups)
            {
                nlohmann::json params;
                params["group_id"] = groupId;
                params["message_id"] = messageId;

                const std::string data =
                    m_context->CallAction("forward_group_single_msg", params.dump(-1, ' ', false));
                if (data.empty())
                {
                    report += "group " + std::to_string(groupId) +
                              " failed: " + m_context->GetLastActionError() + "; ";
                }
                else
                {
                    report += "group " + std::to_string(groupId) + " ok; ";
                    ++succeeded;
                }
            }

            if (succeeded == 0)
            {
                return sesame::ToolResult::Failure("all targets failed: " + report);
            }

            return sesame::ToolResult::Success(std::to_string(succeeded) + "/" +
                                               std::to_string(groups.size()) + " -> " + report);
        }

    private:
        // 宿主上下文
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 工具描述
        std::string m_description;

        // 参数 Schema
        std::string m_parametersJson;
    };

    // 把一段新文本广播到多个群
    class BroadcastContentToGroupsTool final : public sesame::ITool
    {
    public:
        // 构造时准备名称、描述与参数 Schema
        BroadcastContentToGroupsTool()
        {
            m_name = "broadcast_content_to_groups";
            m_description =
                "Send new content to several QQ groups. Each result reports per-group success; retry only failed targets. "
                "Use text for plain text, or content for ordered segments: "
                "{type:text,text}, {type:image|video,path or direct media URL}, {type:card,data}. "
                "For a video page, download first and use the returned local path in a video segment. "
                "Also supports "
                "{type:forward,id} for an existing chat record or {type:forward,nodes} "
                "alone for a new merged record. Nodes are OneBot objects with type=node and data.";
            m_parametersJson =
                R"json({"type":"object","properties":{"group_ids":{"type":"array","items":{"type":"integer"}},"text":{"type":"string"},"content":{"type":"array","items":{"type":"object"},"maxItems":20}},"required":["group_ids"]})json";
        }

        // 绑定宿主上下文
        void BindContext(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 返回工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 返回描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // 返回 Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 逐个目标发送
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            nlohmann::json arguments;
            try
            {
                arguments = nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(std::string("invalid arguments json: ") +
                                                   error.what());
            }

            const std::vector<std::int64_t> groups = ReadGroupList(arguments);

            if (groups.empty())
            {
                return sesame::ToolResult::Failure("group_ids must contain at least one group");
            }
            BroadcastPayload payload;
            try
            {
                payload = BuildBroadcast(arguments);
            }
            catch (const std::exception& error)
            {
                return sesame::ToolResult::Failure(error.what());
            }

            std::string report;
            std::size_t succeeded = 0;
            for (const std::int64_t groupId : groups)
            {
                payload.params["group_id"] = groupId;
                const auto data = m_context->CallAction(payload.action, payload.params.dump());
                if (data.empty())
                {
                    report += "group " + std::to_string(groupId) +
                              " failed: " + m_context->GetLastActionError() + "; ";
                }
                else
                {
                    report += "group " + std::to_string(groupId) + " ok; ";
                    ++succeeded;
                }
            }

            if (succeeded == 0)
            {
                return sesame::ToolResult::Failure("all targets failed: " + report);
            }

            return sesame::ToolResult::Success(std::to_string(succeeded) + "/" +
                                               std::to_string(groups.size()) + " -> " + report);
        }

    private:
        // 宿主上下文
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 插件实现，加载时把四个工具注册给宿主
    class GroupForwardPlugin final : public sesame::IPlugin
    {
    public:
        // 构造时填充静态描述
        GroupForwardPlugin()
        {
            m_manifest.name = "group_forward";
            m_manifest.version = "0.1.0";
            m_manifest.author = "sesamebot";
            m_manifest.description = "Forward messages and broadcast content across groups";
        }

        // 返回静态描述
        const sesame::PluginManifest& GetManifest() const override
        {
            return m_manifest;
        }

        // 加载时绑定上下文并注册工具
        void OnLoad(sesame::IBotContext& context) override
        {
            m_forwardTool.BindContext(&context);
            m_broadcastTool.BindContext(&context);
            m_forwardGroupsTool.BindContext(&context);
            m_broadcastGroupsTool.BindContext(&context);

            context.RegisterTool(&m_forwardTool);
            context.RegisterTool(&m_broadcastTool);
            context.RegisterTool(&m_forwardGroupsTool);
            context.RegisterTool(&m_broadcastGroupsTool);

            // 目标群号必须让模型知道，否则它没有可填的参数
            context.RegisterPromptHint(
                "能跨群转发与广播：forward_message_to_group(s) 转发已有消息，"
                "broadcast_content_to_group(s) 发文字、图片、视频、卡片和聊天记录。当前群号见消息元信息的 session 字段，"
                "其他群号由用户提供或从上下文推断");

            if (sesame::ILogger* logger = context.GetLogger())
            {
                logger->Write(sesame::LogLevel::Info, "plugin",
                              m_manifest.name + " loaded, tools=4");
            }
        }

        // 卸载时无需额外动作
        void OnUnload() override
        {
        }

    private:
        // 静态描述
        sesame::PluginManifest m_manifest;

        // 转发工具
        ForwardMessageTool m_forwardTool;

        // 广播工具
        BroadcastContentTool m_broadcastTool;

        // 多群转发工具
        ForwardMessageToGroupsTool m_forwardGroupsTool;

        // 多群广播工具
        BroadcastContentToGroupsTool m_broadcastGroupsTool;
    };
}

// 导出接口版本
SESAME_PLUGIN_EXPORT int SesamePluginApiVersion()
{
    return sesame::PLUGIN_API_VERSION;
}

// 导出静态描述
SESAME_PLUGIN_EXPORT const sesame::PluginManifest* SesamePluginManifest()
{
    static const sesame::PluginManifest manifest = []() {
        sesame::PluginManifest value;
        value.name = "group_forward";
        value.version = "0.1.0";
        value.author = "sesamebot";
        value.description = "Forward messages and broadcast content across groups";
        return value;
    }();
    return &manifest;
}

// 创建插件实例
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext* context)
{
    (void)context;
    return new GroupForwardPlugin();
}

// 销毁插件实例
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin)
{
    delete plugin;
}


// SesameBot 插件：QQ 空间。
//
// 对齐原 Python 插件 astrbot_plugin_sesame_qzone 的六个工具：
//   qzone_post         发说说
//   qzone_list         看自己最近发过的说说
//   qzone_detail       看某条说说的详情（含评论）
//   qzone_delete       删说说
//   qzone_set_privacy  改可见范围
//   qzone_rewrite      改正文（空间不支持编辑，只能删了重发）
//
// 协议端动作：send_qzone_msg / get_qzone_msg_list / get_qzone_msg_detail /
//             delete_qzone_msg / set_qzone_msg_right
//
// 只依赖头文件与 nlohmann/json。

#include <string>

#include <nlohmann/json.hpp>

#include "sesame/plugin/PluginAbi.h"
#include "sesame/tools/ITool.h"

namespace
{
    // 解析动作返回的 data 段，失败返回空对象
    nlohmann::json ParseActionData(const std::string& raw)
    {
        if (raw.empty())
        {
            return nlohmann::json();
        }
        try
        {
            return nlohmann::json::parse(raw);
        }
        catch (...)
        {
            return nlohmann::json();
        }
    }

    // 把隐私级别转成协议端需要的取值
    std::string NormalizePrivacy(const std::string& raw)
    {
        std::string value = raw;
        for (char& character : value)
        {
            if (character >= 'A' && character <= 'Z')
            {
                character = static_cast<char>(character - 'A' + 'a');
            }
        }
        if (value == "friends" || value == "private" || value == "public")
        {
            return value;
        }
        return std::string();
    }

    // 发说说
    class QzonePostTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzonePostTool()
        {
            m_name = "qzone_post";
            m_description =
                "Post a QQ Zone entry (说说).\n"
                "Only post when you actually have something to say; at most a few per day.\n"
                "Default visibility is public; pass friends or private to narrow it.\n"
                "Args:\n"
                "    content(string): the text\n"
                "    images(string): image urls, comma separated, optional\n"
                "    privacy(string): public / friends / private, optional";
            m_parametersJson =
                R"json({"type":"object","properties":{"content":{"type":"string","description":"Text of the entry"},"images":{"type":"string","description":"Image urls, comma separated"},"privacy":{"type":"string","description":"public / friends / private"}},"required":["content"]})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 发送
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
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            const std::string content = arguments.value("content", std::string());
            if (content.empty())
            {
                return sesame::ToolResult::Failure("content must not be empty");
            }

            nlohmann::json params;
            params["content"] = content;

            const std::string images = arguments.value("images", std::string());
            if (!images.empty())
            {
                nlohmann::json list = nlohmann::json::array();
                std::string piece;
                for (const char character : images)
                {
                    if (character == ',' || character == '，')
                    {
                        if (!piece.empty())
                        {
                            list.push_back(piece);
                            piece.clear();
                        }
                    }
                    else if (character != ' ')
                    {
                        piece.push_back(character);
                    }
                }
                if (!piece.empty())
                {
                    list.push_back(piece);
                }
                if (!list.empty())
                {
                    params["images"] = list;
                }
            }

            const std::string privacy =
                NormalizePrivacy(arguments.value("privacy", std::string()));
            if (!privacy.empty())
            {
                params["privacy"] = privacy;
            }

            const std::string data = m_context->CallAction("send_qzone_msg", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "post failed: " + m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("posted to Qzone: " + content.substr(
                0, std::min<std::size_t>(content.size(), 40)));
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 列说说
    class QzoneListTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzoneListTool()
        {
            m_name = "qzone_list";
            m_description =
                "List your own recent Qzone entries.\n"
                "Args:\n"
                "    count(integer): how many, 1-20, default 5";
            m_parametersJson =
                R"json({"type":"object","properties":{"count":{"type":"integer","description":"How many entries, 1-20"}}})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 读取
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            int count = 5;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                if (arguments.contains("count") && arguments["count"].is_number_integer())
                {
                    count = arguments["count"].get<int>();
                }
            }
            catch (...)
            {
                count = 5;
            }
            count = std::max(1, std::min(20, count));

            nlohmann::json params;
            params["pos"] = 0;

            const std::string data =
                m_context->CallAction("get_qzone_msg_list", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "list failed: " + m_context->GetLastActionError());
            }

            const nlohmann::json parsed = ParseActionData(data);
            if (!parsed.is_object() || !parsed.contains("msglist") ||
                !parsed["msglist"].is_array())
            {
                return sesame::ToolResult::Success("空间里还没有发过说说。");
            }

            std::string report;
            int index = 0;
            for (const auto& item : parsed["msglist"])
            {
                if (++index > count)
                {
                    break;
                }
                const std::string tid = item.value("tid", std::string());
                const std::string content = item.value("content", std::string());
                const int comments = item.value("comment_num", 0);
                const bool isPrivate = item.value("is_private", false);

                report += std::to_string(index) + ". [" + tid + "] " + content;
                if (comments > 0)
                {
                    report += "  (" + std::to_string(comments) + " 评论)";
                }
                if (isPrivate)
                {
                    report += "  [私密]";
                }
                report += "\n";
            }

            if (report.empty())
            {
                return sesame::ToolResult::Success("空间里还没有发过说说。");
            }
            return sesame::ToolResult::Success(report);
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 说说详情
    class QzoneDetailTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzoneDetailTool()
        {
            m_name = "qzone_detail";
            m_description =
                "Show one Qzone entry with its comments.\n"
                "Args:\n"
                "    tid(string): the tid from qzone_list";
            m_parametersJson =
                R"json({"type":"object","properties":{"tid":{"type":"string","description":"Entry tid"}},"required":["tid"]})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 读取详情
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            std::string tid;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                tid = arguments.value("tid", std::string());
            }
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            if (tid.empty())
            {
                return sesame::ToolResult::Failure("tid is required");
            }

            nlohmann::json params;
            params["tid"] = tid;
            params["pos"] = 0;

            const std::string data =
                m_context->CallAction("get_qzone_msg_detail", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "detail failed: " + m_context->GetLastActionError());
            }

            // 原样回给模型，字段随协议端变化，不强行解析
            return sesame::ToolResult::Success(data);
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 删说说
    class QzoneDeleteTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzoneDeleteTool()
        {
            m_name = "qzone_delete";
            m_description =
                "Delete one Qzone entry. It is gone for good, so do not delete casually.\n"
                "Args:\n"
                "    tid(string): the tid to delete";
            m_parametersJson =
                R"json({"type":"object","properties":{"tid":{"type":"string","description":"Entry tid"}},"required":["tid"]})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 删除
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            std::string tid;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                tid = arguments.value("tid", std::string());
            }
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            if (tid.empty())
            {
                return sesame::ToolResult::Failure("tid is required");
            }

            nlohmann::json params;
            params["tid"] = tid;

            const std::string data =
                m_context->CallAction("delete_qzone_msg", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "delete failed: " + m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("deleted " + tid);
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 改可见范围
    class QzoneSetPrivacyTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzoneSetPrivacyTool()
        {
            m_name = "qzone_set_privacy";
            m_description =
                "Change the visibility of one Qzone entry. Only permissions change, not the "
                "text.\n"
                "Args:\n"
                "    tid(string): the tid\n"
                "    privacy(string): public / friends / private";
            m_parametersJson =
                R"json({"type":"object","properties":{"tid":{"type":"string","description":"Entry tid"},"privacy":{"type":"string","description":"public / friends / private"}},"required":["tid","privacy"]})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 修改
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            std::string tid;
            std::string privacy;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                tid = arguments.value("tid", std::string());
                privacy = NormalizePrivacy(arguments.value("privacy", std::string()));
            }
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            if (tid.empty())
            {
                return sesame::ToolResult::Failure("tid is required");
            }
            if (privacy.empty())
            {
                return sesame::ToolResult::Failure(
                    "privacy must be public, friends or private");
            }

            nlohmann::json params;
            params["tid"] = tid;
            params["privacy"] = privacy;

            const std::string data =
                m_context->CallAction("set_qzone_msg_right", params.dump(-1, ' ', false));
            if (data.empty())
            {
                return sesame::ToolResult::Failure(
                    "set privacy failed: " + m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("set " + tid + " to " + privacy);
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 改正文
    class QzoneRewriteTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        QzoneRewriteTool()
        {
            m_name = "qzone_rewrite";
            m_description =
                "Replace the text of an entry. Qzone has no edit, so this deletes and reposts; "
                "the old likes and comments are lost.\n"
                "You must pass confirm=\"true\", otherwise it only warns you.\n"
                "Args:\n"
                "    tid(string): the tid to replace\n"
                "    content(string): the new text\n"
                "    confirm(string): must be true to actually do it";
            m_parametersJson =
                R"json({"type":"object","properties":{"tid":{"type":"string","description":"Entry tid"},"content":{"type":"string","description":"New text"},"confirm":{"type":"string","description":"Must be true"}},"required":["tid","content"]})json";
        }

        // 绑定宿主
        void Bind(sesame::IBotContext* context)
        {
            m_context = context;
        }

        // 工具名
        const std::string& GetName() const override
        {
            return m_name;
        }

        // 描述
        const std::string& GetDescription() const override
        {
            return m_description;
        }

        // Schema
        const std::string& GetParametersJson() const override
        {
            return m_parametersJson;
        }

        // 删除并重发
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            (void)context;

            if (m_context == nullptr)
            {
                return sesame::ToolResult::Failure("plugin context is not bound");
            }

            std::string tid;
            std::string content;
            std::string confirm;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                tid = arguments.value("tid", std::string());
                content = arguments.value("content", std::string());
                confirm = arguments.value("confirm", std::string());
            }
            catch (...)
            {
                return sesame::ToolResult::Failure("invalid arguments json");
            }

            if (tid.empty() || content.empty())
            {
                return sesame::ToolResult::Failure("tid and content are required");
            }

            if (confirm != "true" && confirm != "1" && confirm != "yes")
            {
                return sesame::ToolResult::Failure(
                    "这会删掉原说说（赞和评论一起没），确认的话把 confirm 传 true");
            }

            nlohmann::json deleteParams;
            deleteParams["tid"] = tid;
            if (m_context->CallAction("delete_qzone_msg", deleteParams.dump(-1, ' ', false)).empty())
            {
                return sesame::ToolResult::Failure(
                    "delete before repost failed: " + m_context->GetLastActionError());
            }

            nlohmann::json postParams;
            postParams["content"] = content;
            if (m_context->CallAction("send_qzone_msg", postParams.dump(-1, ' ', false)).empty())
            {
                return sesame::ToolResult::Failure(
                    "repost failed after deleting the original: " +
                    m_context->GetLastActionError());
            }

            return sesame::ToolResult::Success("replaced " + tid + " with new text");
        }

    private:
        // 宿主
        sesame::IBotContext* m_context = nullptr;

        // 工具名
        std::string m_name;

        // 描述
        std::string m_description;

        // Schema
        std::string m_parametersJson;
    };

    // 插件实现
    class QzonePlugin final : public sesame::IPlugin
    {
    public:
        // 构造时填充描述
        QzonePlugin()
        {
            m_manifest.name = "qzone";
            m_manifest.version = "0.1.0";
            m_manifest.author = "sesamebot";
            m_manifest.description = "QQ Zone: post, list, detail, delete, privacy, rewrite";
        }

        // 返回描述
        const sesame::PluginManifest& GetManifest() const override
        {
            return m_manifest;
        }

        // 注册六个工具与提示
        void OnLoad(sesame::IBotContext& context) override
        {
            QzonePostTool* post = &m_postTool;
            QzoneListTool* list = &m_listTool;
            QzoneDetailTool* detail = &m_detailTool;
            QzoneDeleteTool* remove = &m_deleteTool;
            QzoneSetPrivacyTool* privacy = &m_privacyTool;
            QzoneRewriteTool* rewrite = &m_rewriteTool;

            post->Bind(&context);
            list->Bind(&context);
            detail->Bind(&context);
            remove->Bind(&context);
            privacy->Bind(&context);
            rewrite->Bind(&context);

            context.RegisterTool(post);
            context.RegisterTool(list);
            context.RegisterTool(detail);
            context.RegisterTool(remove);
            context.RegisterTool(privacy);
            context.RegisterTool(rewrite);

            // 让模型知道自己有空间可发
            context.RegisterPromptHint(
                "你有 QQ 空间：qzone_post 发说说、qzone_list 看自己发过的、qzone_detail 看详情、"
                "qzone_delete 删、qzone_set_privacy 改权限、qzone_rewrite 改正文"
                "（改正文会删掉原说说重发）。没什么真想说的事就别发");

            if (sesame::ILogger* logger = context.GetLogger())
            {
                logger->Write(sesame::LogLevel::Info, "plugin",
                              m_manifest.name + " loaded, tools=6");
            }
        }

        // 卸载时无需动作
        void OnUnload() override
        {
        }

    private:
        // 静态描述
        sesame::PluginManifest m_manifest;

        // 六个工具
        QzonePostTool m_postTool;
        QzoneListTool m_listTool;
        QzoneDetailTool m_detailTool;
        QzoneDeleteTool m_deleteTool;
        QzoneSetPrivacyTool m_privacyTool;
        QzoneRewriteTool m_rewriteTool;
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
        value.name = "qzone";
        value.version = "0.1.0";
        value.author = "sesamebot";
        value.description = "QQ Zone: post, list, detail, delete, privacy, rewrite";
        return value;
    }();
    return &manifest;
}

// 创建插件实例
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext* context)
{
    (void)context;
    return new QzonePlugin();
}

// 销毁插件实例
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin)
{
    delete plugin;
}

// SesameBot 插件：沉默权。
//
// 对齐原 Python 插件 astrbot_plugin_sesame_window_chat 的核心工具：
//   stay_silent(reason)  模型判断这条消息不是冲自己来的，放弃这一轮
//
// 原版靠 on_llm_response 钩子清空回复、发送前丢弃消息链；
// 这里改由宿主支持：工具标记沉默后，Agent 立即停止并把回复留空，上层不发送。
//
// 只依赖头文件。

#include <string>

#include <nlohmann/json.hpp>

#include "sesame/plugin/PluginAbi.h"
#include "sesame/tools/ITool.h"

namespace
{
    // 沉默工具
    class StaySilentTool final : public sesame::ITool
    {
    public:
        // 构造时准备描述
        StaySilentTool()
        {
            m_name = "stay_silent";
            m_description =
                "按 <silence_check> 判断是否跳过本轮。群友在彼此聊天、单纯分享，"
                "或只是顺带提及你时，可以调用此工具。\n"
                "先结合当前消息和最近几句判断对方在跟谁说话。"
                "对方在叫你、问你或接你的话时，短句也可以自然回复。\n"
                "调用后结束本轮，reason 用一句话记录判断依据。";
            m_parametersJson =
                R"({"type":"object","properties":{"reason":{"type":"string","description":"Why you skip, one line"}}})";
        }

        // 绑定宿主上下文
        void Bind(sesame::IBotContext* context)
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

        // 标记本轮沉默
        sesame::ToolResult Execute(const sesame::ToolContext& context,
                                   const std::string& argumentsJson) override
        {
            std::string reason;
            try
            {
                const nlohmann::json arguments =
                    nlohmann::json::parse(argumentsJson.empty() ? "{}" : argumentsJson);
                reason = arguments.value("reason", std::string());
            }
            catch (...)
            {
                reason.clear();
            }

            context.MarkSilent();

            if (m_context != nullptr)
            {
                if (sesame::ILogger* logger = m_context->GetLogger())
                {
                    logger->Write(sesame::LogLevel::Info, "plugin",
                                  "model chose silence: " +
                                      (reason.empty() ? "(no reason given)" : reason));
                }
            }

            return sesame::ToolResult::Success("已放弃这一轮，不要再输出任何内容。");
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

    // 插件实现
    class WindowChatPlugin final : public sesame::IPlugin
    {
    public:
        // 构造时填充描述
        WindowChatPlugin()
        {
            m_manifest.name = "window_chat";
            m_manifest.version = "0.1.0";
            m_manifest.author = "sesamebot";
            m_manifest.description = "Let the model decide to stay silent in a window";
        }

        // 返回描述
        const sesame::PluginManifest& GetManifest() const override
        {
            return m_manifest;
        }

        // 注册工具与提示
        void OnLoad(sesame::IBotContext& context) override
        {
            m_tool.Bind(&context);
            context.RegisterTool(&m_tool);

            // 关键：判断规则必须贴在用户消息末尾（距模型输出最近），
            // 放在系统提示开头时模型经常整段忽略，表现就是"什么都回"
            context.RegisterUserHint(
                "window_chat.gate",
                [](const sesame::ToolContext&) -> std::string {
                    return std::string(
                        "<silence_check>\n"
                        "结合当前消息和最近几句，判断发言者在跟谁说话。\n"
                        "对方在叫你、问你、请你帮忙，或自然接着你刚说的内容，就顺着话题回。"
                        "「在吗」可以回「在，怎么啦？」，跟着你的话问「然后呢」就接着讲。"
                        "接话可以很短，也可以没有问号。\n"
                        "把 @ 和点名当作线索，结合正文判断。"
                        "「@你 这图怎么看」是在请你回应；「@你」出现在转述里，"
                        "或整句话明显在跟另一个群友说时，调用 stay_silent。"
                        "如果只收到元信息和空白正文，可能是对方单独叫你；"
                        "上下文没有指向别人时，可以简短问一句「怎么啦？」。\n"
                        "群友互聊、自言自语、单纯分享图片或链接、用简短反应结束话题时，"
                        "调用 stay_silent。有人在继续跟你聊时，同样的短句或图片也可以接。"
                        "确实分不清在跟谁说话时，让群聊继续。"
                        "群里有明显错误、会误导别人，而你知道正确答案时，可以简短纠正。\n"
                        "</silence_check>");
                });

            if (sesame::ILogger* logger = context.GetLogger())
            {
                logger->Write(sesame::LogLevel::Info, "plugin",
                              m_manifest.name + " loaded, tools=1");
            }
        }

        // 卸载时无需动作
        void OnUnload() override
        {
        }

    private:
        // 静态描述
        sesame::PluginManifest m_manifest;

        // 沉默工具
        StaySilentTool m_tool;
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
        value.name = "window_chat";
        value.version = "0.1.0";
        value.author = "sesamebot";
        value.description = "Let the model decide to stay silent in a window";
        return value;
    }();
    return &manifest;
}

// 创建插件实例
SESAME_PLUGIN_EXPORT sesame::IPlugin* SesamePluginCreate(sesame::IBotContext* context)
{
    (void)context;
    return new WindowChatPlugin();
}

// 销毁插件实例
SESAME_PLUGIN_EXPORT void SesamePluginDestroy(sesame::IPlugin* plugin)
{
    delete plugin;
}

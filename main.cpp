#include <algorithm>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shlwapi.h>

// GDI+ 头文件依赖 min/max 宏，项目里可能禁用了它们
#ifdef NOMINMAX
#include <algorithm>
using std::max;
using std::min;
#endif


#include <atomic>
#include <chrono>
#include <charconv>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <iostream>
#include <fstream>
#include <memory>
#include <unordered_map>
#include <mutex>
#include <list>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "sesame/config/ConfigManager.h"
#include "sesame/config/PersonaProvider.h"
#include "sesame/core/AgentLoop.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/core/BotRuntime.h"
#include "sesame/core/LlmSemanticGate.h"
#include "sesame/core/MessageSender.h"
#include "sesame/core/MessageContext.h"
#include "sesame/core/ProactiveScheduler.h"
#include "sesame/core/RoleMarker.h"
#include "sesame/core/SessionHistory.h"
#include "sesame/core/TaskScheduler.h"
#include "sesame/core/WakeupPolicy.h"
#include "sesame/llm/DeepSeekClient.h"
#include "sesame/logging/FileLogger.h"
#include "sesame/logging/Logger.h"
#include "sesame/mcp/McpToolProvider.h"
#include "sesame/net/HttpClient.h"
#include "sesame/transport/Sha1Base64.h"
#include "sesame/plugin/PluginHost.h"
#include "sesame/storage/SqliteStore.h"
#include "sesame/tools/BasicTools.h"
#include "sesame/tools/WorkspaceTool.h"
#include "sesame/tools/WebSearchTools.h"
#include "sesame/transport/OneBotClientTransport.h"
#include "sesame/transport/OneBotProtocol.h"
#include "sesame/transport/OneBotTransport.h"
#include "sesame/webui/HttpServer.h"
#include "sesame/webui/WebUiApi.h"

namespace
{
    // 内置回退人设，在没有人设文件时保证系统仍然可用
    const char* FALLBACK_PERSONA =
        "你是一个 QQ 群里的中文机器人，说话简洁自然，不超过八十个字。"
        "不使用 Markdown，不列举项目符号，像群友聊天一样回答。";

    // 补充规则，约束模型不暴露内部机制
    const char* EXTRA_RULES =
        "工具调用只用于执行动作或取回信息，不要向用户复述工具名、参数或内部流程。"
        "不确定的事实不要编造，直接说明不知道。"
        "工具失败就是没拿到数据，如实说这次没取到，不要拿印象里的新闻、榜单、数字凑答案。\n"
        "最终回复只写实际要发出去的话，直接从第一句开口。"
        "上下文中的 [我]、[HH:MM:SS]、[QQ号]、[元信息] 和行末的 #消息ID 都是阅读标记。"
        "例如要接话，就只写「你倒是负责配合好，我负责挨打」。"
        "即使之前的机器人发言带了这些标记，也不要在新回复开头或结尾仿写。";

    // 把配置里的日志级别文本转换为枚举，无法识别时回退到 Info
    sesame::LogLevel ParseLogLevel(const std::string& text)
    {
        if (text == "Trace")
        {
            return sesame::LogLevel::Trace;
        }
        if (text == "Debug")
        {
            return sesame::LogLevel::Debug;
        }
        if (text == "Warn")
        {
            return sesame::LogLevel::Warn;
        }
        if (text == "Error")
        {
            return sesame::LogLevel::Error;
        }
        if (text == "Fatal")
        {
            return sesame::LogLevel::Fatal;
        }
        return sesame::LogLevel::Info;
    }

    // 把连接状态转成可读文本
    const char* StateToText(sesame::TransportState state)
    {
        switch (state)
        {
        case sesame::TransportState::Stopped:
            return "stopped";
        case sesame::TransportState::Listening:
            return "listening";
        case sesame::TransportState::Connected:
            return "connected";
        default:
            return "unknown";
        }
    }

    // 把逗号分隔的文本拆成列表，自动去除空白并忽略空项
    std::vector<std::string> SplitCommaList(const std::string& text)
    {
        std::vector<std::string> items;
        std::stringstream stream(text);
        std::string item;

        while (std::getline(stream, item, ','))
        {
            std::size_t begin = 0;
            while (begin < item.size() && (item[begin] == ' ' || item[begin] == '\t'))
            {
                ++begin;
            }
            std::size_t end = item.size();
            while (end > begin && (item[end - 1] == ' ' || item[end - 1] == '\t'))
            {
                --end;
            }
            if (end > begin)
            {
                items.push_back(item.substr(begin, end - begin));
            }
        }
        return items;
    }

    // 选择日志输出：优先落盘，文件不可用时退回控制台并说明原因
    std::shared_ptr<sesame::ILogger> CreateLogger(const sesame::RuntimeConfig& config)
    {
        const sesame::LogLevel level = ParseLogLevel(config.logLevel);

        if (!config.logPath.empty())
        {
            auto fileLogger = std::make_shared<sesame::FileLogger>(level, config.logPath, true);
            if (fileLogger->IsOpen())
            {
                return fileLogger;
            }

            auto consoleLogger = std::make_shared<sesame::ConsoleLogger>(level);
            consoleLogger->Write(sesame::LogLevel::Warn, "main",
                                 "file logger unavailable (" + fileLogger->GetOpenError() +
                                     "), falling back to console");
            return consoleLogger;
        }

        return std::make_shared<sesame::ConsoleLogger>(level);
    }

    // 生成每条消息的追踪标识，用于把一次处理的完整日志串起来
    std::string MakeTraceId()
    {
        static std::atomic<std::uint64_t> counter{0};
        const std::uint64_t value = ++counter;
        return "t" + std::to_string(value);
    }

    // 日志里打印消息正文前先把换行和制表符压成空格，
    // 否则一条消息会把日志撑成很多行，读起来没法定位
    std::string FlattenForLog(const std::string& text)
    {
        std::string flattened;
        flattened.reserve(text.size());

        for (const char character : text)
        {
            if (character == '\n' || character == '\r' || character == '\t')
            {
                flattened.push_back(' ');
                continue;
            }
            flattened.push_back(character);
        }
        return flattened;
    }

    // 最近消息缓存：撤回事件只有 message_id，靠它把被撤回的原文找回来。
    // 固定容量，超出后淘汰最旧的，内存占用可预期。
    template <typename MessageId>
    class RecentMessageCache
    {
    public:
        // 记下一条消息的富文本
        void Remember(const MessageId& messageId, const std::string& richText)
        {
            if (messageId == MessageId{} || richText.empty())
            {
                return;
            }

            std::lock_guard<std::mutex> guard(m_mutex);

            const auto existing = std::find(m_order.begin(), m_order.end(), messageId);
            if (existing != m_order.end())
            {
                m_order.erase(existing);
            }
            m_order.push_front(messageId);
            m_texts[messageId] = richText;

            while (m_order.size() > kCapacity)
            {
                const MessageId oldest = m_order.back();
                m_order.pop_back();
                m_texts.erase(oldest);
            }
        }

        // 查询一条消息的富文本，没有则返回空
        std::string Fetch(const MessageId& messageId) const
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            const auto iterator = m_texts.find(messageId);
            return iterator == m_texts.end() ? std::string() : iterator->second;
        }

    private:
        // 缓存容量
        static constexpr std::size_t kCapacity = 200;

        // 保护两张表的互斥量
        mutable std::mutex m_mutex;

        // 访问顺序，队头最新
        std::list<MessageId> m_order;

        // 消息编号到富文本
        std::unordered_map<MessageId, std::string> m_texts;
    };

    sesame::ContextQuote ExtractQuotedMessage(const std::string& dataJson)
    {
        const auto node = nlohmann::json::parse(dataJson, nullptr, false);
        const auto message = node.find("message");
        if (message == node.end())
        {
            return {};
        }
        const auto readSender = [](const nlohmann::json& object) -> std::int64_t {
            const auto id = object.find("user_id");
            if (id == object.end())
            {
                return 0;
            }
            if (id->is_number_integer())
            {
                return id->get<std::int64_t>();
            }
            if (id->is_string())
            {
                const auto& number = id->get_ref<const std::string&>();
                std::int64_t parsed = 0;
                const auto result = std::from_chars(number.data(), number.data() + number.size(), parsed);
                if (result.ec == std::errc() && result.ptr == number.data() + number.size())
                {
                    return parsed;
                }
            }
            return 0;
        };

        const auto sender = node.find("sender");
        sesame::ContextQuote quoted;
        if (sender != node.end())
        {
            quoted.sender = readSender(*sender);
        }
        if (quoted.sender == 0)
        {
            quoted.sender = readSender(node);
        }
        if (message->is_array())
        {
            quoted.text = sesame::OneBotProtocol::ParseEventFromMessageArray(message->dump()).GetRichText();
        }
        else if (message->is_string())
        {
            quoted.text = sesame::OneBotProtocol::EscapeContextText(message->get<std::string>());
        }
        return quoted;
    }

    // 从 get_msg 返回的消息数据里提取图片地址
    // 把历史文本里的 data URI 换成短占位符。
    // 历史会重复进入每一次请求，留着完整 base64 会让请求体无限膨胀
    // （实测一条 280 KB 的图在历史里待着，单次请求就到了 20 万 token）。

    // 找到 ffmpeg 可执行文件：优先环境变量，其次常见安装位置
    std::string ResolveFfmpegPath()
    {
        const char* fromEnvironment = std::getenv("SESAME_FFMPEG_PATH");
        if (fromEnvironment != nullptr && *fromEnvironment != '\0')
        {
            return std::string(fromEnvironment);
        }

        const char* candidates[] = {
            "ffmpeg.exe",
        };
        for (const char* candidate : candidates)
        {
            std::error_code code;
            if (std::filesystem::exists(std::filesystem::u8path(candidate), code))
            {
                return std::string(candidate);
            }
        }
        return std::string();
    }


    // 把 data URI 落成本地文件，返回 file:// 路径。
    // 上下文里只放路径，图片数据不进请求体；需要视觉理解时由工具层再读文件。

    // 按 MIME 类型找到 GDI+ 编码器的 CLSID
    bool ResolveImageEncoder(const wchar_t* mimeType, CLSID* result)
    {
        UINT count = 0;
        UINT size = 0;
        if (Gdiplus::GetImageEncodersSize(&count, &size) != Gdiplus::Ok || size == 0)
        {
            return false;
        }

        std::vector<std::uint8_t> buffer(size);
        Gdiplus::ImageCodecInfo* codecs =
            reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
        if (Gdiplus::GetImageEncoders(count, size, codecs) != Gdiplus::Ok)
        {
            return false;
        }

        for (UINT index = 0; index < count; ++index)
        {
            if (wcscmp(codecs[index].MimeType, mimeType) == 0)
            {
                *result = codecs[index].Clsid;
                return true;
            }
        }
        return false;
    }

    std::vector<std::string> ExtractImageUrlsFromMessageData(const std::string& dataJson)
    {
        std::vector<std::string> urls;

        if (dataJson.empty())
        {
            return urls;
        }

        try
        {
            const nlohmann::json root = nlohmann::json::parse(dataJson);
            const auto messageIterator = root.find("message");
            if (messageIterator == root.end() || !messageIterator->is_array())
            {
                return urls;
            }

            for (const auto& segment : *messageIterator)
            {
                if (!segment.is_object())
                {
                    continue;
                }
                if (segment.value("type", std::string()) != "image")
                {
                    continue;
                }

                const auto dataIterator = segment.find("data");
                if (dataIterator == segment.end() || !dataIterator->is_object())
                {
                    continue;
                }

                std::string url = dataIterator->value("url", std::string());
                if (url.empty())
                {
                    url = dataIterator->value("file", std::string());
                }
                if (url.empty())
                {
                    continue;
                }


                urls.push_back(url);
            }
        }
        catch (...)
        {
            // 解析失败按"没有图片"处理，不影响正常回复
        }

        return urls;
    }

    // 维护约束：用户定下的上下文规范未经用户明确授权绝对不得改动，包括当前消息、历史、引用、@ 和合并聊天记录的格式及展开规则。
    // 组装交给模型的输入：元信息 + 正文
    // 元信息里的 message_id 是转发、撤回等工具能工作的前提
    std::string BuildModelInput(const sesame::InboundEvent& event,
                                const std::string& text,
                                const std::vector<std::string>& imageUrls)
    {
        std::ostringstream meta;
        meta << "[元信息] message_id=" << event.GetMessageId()
             << " group=" << event.GetTarget().GetNumber()
             << " sender=" << event.GetSenderNumber()
             << " session=" << event.GetTarget().ToSessionId()
             << " self_mentioned=" << (event.IsSelfMentioned() ? "true" : "false");

        if (event.GetReplyToMessageId() != 0)
        {
            meta << " reply_to=" << event.GetReplyToMessageId();
        }
        meta << '\n';

        for (const std::string& url : imageUrls)
        {
            if ((url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0) &&
                text.find(url) == std::string::npos)
            {
                meta << "[图片] " << url << '\n';
            }
        }

        return meta.str() + text;
    }

    // 把一轮对话写入持久化存储，未启用存储时静默跳过
    void PersistTurn(sesame::IStore& store,
                     const std::string& sessionId,
                     const std::string& speaker,
                     const std::string& text,
                     std::int64_t unixSeconds,
                     std::int64_t messageId)
    {
        if (!store.IsOpen())
        {
            return;
        }

        sesame::StoredTurn turn;
        turn.sessionId = sessionId;
        turn.speaker = speaker;
        turn.text = text;
        turn.createdAt = unixSeconds;
        turn.messageId = messageId;
        store.SaveTurn(turn);
    }

    // 从持久化存储恢复指定会话的历史，返回恢复的轮数
    std::size_t RestoreTurns(sesame::IStore& store,
                             sesame::Session& session,
                             const std::string& sessionId,
                             std::size_t limit)
    {
        if (!store.IsOpen())
        {
            return 0;
        }

        const std::vector<sesame::StoredTurn> stored = store.LoadRecentTurns(sessionId, limit);
        for (const sesame::StoredTurn& turn : stored)
        {
            const sesame::ConversationTurn::Speaker speaker =
                (turn.speaker == "assistant") ? sesame::ConversationTurn::Speaker::Assistant
                                              : sesame::ConversationTurn::Speaker::User;
            session.AppendTurn(sesame::ConversationTurn(speaker, turn.text,
                                                         turn.createdAt, turn.messageId));

            // 记下最后一条机器人回复：语义门靠它判断"这句是否已经回应过"
            if (speaker == sesame::ConversationTurn::Speaker::Assistant && !turn.text.empty())
            {
                session.RestoreLastAssistantReply(turn.text);
            }
        }
        return stored.size();
    }

    // 模型自检模式：不启动网络监听，直接验证模型调用与工具循环
    int RunLlmSelfTest(const sesame::RuntimeConfig& config,
                       const std::shared_ptr<sesame::ILogger>& logger)
    {
        const std::string apiKey = sesame::DeepSeekClient::ResolveApiKey(config.llmApiKeyEnv);
        if (apiKey.empty())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest",
                          "missing api key in environment variable " + config.llmApiKeyEnv);
            return 1;
        }

        sesame::DeepSeekClient client(config, apiKey, logger);
        sesame::ToolRegistry registry;
        sesame::GetTimeTool timeTool;
        registry.Register(&timeTool);

        sesame::AgentLoop agentLoop(client, registry, config, logger);

        const sesame::PromptBuilder promptBuilder(
            "你是一个简洁的中文助手，回答不超过三十个字。", EXTRA_RULES);
        const std::string systemPrompt = promptBuilder.BuildSystemPrompt();

        const sesame::MessageTarget target(sesame::TargetKind::Group, 1000000101);
        const sesame::ToolContext context(target, 0);

        logger->Write(sesame::LogLevel::Info, "selftest",
                      "tools registered=" + std::to_string(registry.GetCount()));

        const sesame::AgentResult first =
            agentLoop.Run(context, systemPrompt, {}, "现在几点了？直接告诉我时间。");
        logger->Write(first.succeeded ? sesame::LogLevel::Info : sesame::LogLevel::Error,
                      "selftest",
                      "run1 succeeded=" + std::string(first.succeeded ? "true" : "false") +
                          " steps=" + std::to_string(first.steps) +
                          " toolCalls=" + std::to_string(first.toolCallCount));
        if (!first.succeeded)
        {
            logger->Write(sesame::LogLevel::Error, "selftest",
                          "run1 failure: " + first.failureReason);
            return 1;
        }
        logger->Write(sesame::LogLevel::Info, "selftest", "run1 reply: " + first.finalText);
        return 0;
    }

    // 发送自检模式：连上协议端后主动发一条消息，用于验证出站链路
    int RunSendSelfTest(const sesame::RuntimeConfig& config,
                        const std::shared_ptr<sesame::ILogger>& logger)
    {
        const std::string targetText =
            sesame::ConfigManager::ReadEnvironment("SESAME_SEND_TARGET", std::string());
        const std::string messageText =
            sesame::ConfigManager::ReadEnvironment("SESAME_SEND_TEXT", std::string("ping"));

        if (targetText.empty())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest",
                          "SESAME_SEND_TARGET is required, for example 1000000101");
            return 1;
        }

        std::int64_t targetNumber = 0;
        try
        {
            targetNumber = std::stoll(targetText);
        }
        catch (...)
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest", "invalid SESAME_SEND_TARGET");
            return 1;
        }

        sesame::OneBotClientTransport transport(config, logger);
        if (!transport.Start())
        {
            logger->Write(sesame::LogLevel::Fatal, "selftest", "cannot connect to protocol side");
            return 1;
        }

        // 给协议端一点时间完成会话初始化
        std::this_thread::sleep_for(std::chrono::milliseconds(600));

        sesame::BotMessageTracker tracker;
        sesame::OneBotMessageSender sender(transport, logger, &tracker);
        const sesame::MessageTarget target(sesame::TargetKind::Group, targetNumber);

        logger->Write(sesame::LogLevel::Info, "selftest",
                      "sending to group " + std::to_string(targetNumber) + ": " + messageText);

        const bool delivered = sender.SendText(target, messageText);
        logger->Write(delivered ? sesame::LogLevel::Info : sesame::LogLevel::Error, "selftest",
                      std::string("send result: ") + (delivered ? "delivered" : "failed") +
                          ", trackedMessages=" + std::to_string(tracker.GetCount()));

        transport.Stop();
        return delivered ? 0 : 1;
    }

    // 主流程：装配运行时、传输层、唤醒策略与 Agent，进入监听循环
    int Run()
    {
        sesame::ConfigManager configManager;
        // GDI+ 用于图片压缩，必须在使用前初始化；用 RAII 保证退出时关闭
        struct GdiplusSession
        {
            GdiplusSession()
            {
                Gdiplus::GdiplusStartupInput input;
                started = (Gdiplus::GdiplusStartup(&token, &input, nullptr) ==
                           Gdiplus::Ok);
            }

            ~GdiplusSession()
            {
                if (started)
                {
                    Gdiplus::GdiplusShutdown(token);
                }
            }

            ULONG_PTR token = 0;
            bool started = false;
        };
        const GdiplusSession gdiplusSession;

        const sesame::RuntimeConfig config = configManager.Load();

        auto logger = CreateLogger(config);

        if (sesame::ConfigManager::ReadEnvironment("SESAME_SELFTEST", std::string()) == "llm")
        {
            return RunLlmSelfTest(config, logger);
        }

        if (sesame::ConfigManager::ReadEnvironment("SESAME_SELFTEST", std::string()) == "send")
        {
            return RunSendSelfTest(config, logger);
        }

        sesame::BotRuntime runtime(config, logger);
        const sesame::StartupReport report = runtime.Start();
        if (!report.succeeded)
        {
            logger->Write(sesame::LogLevel::Fatal, "main",
                          "startup failed: " + report.failureReason);
            return 1;
        }

        // 人设从文件加载，失败时使用内置回退并保留诊断信息
        sesame::PersonaProvider persona(config.personaDirectory, config.personaName,
                                        FALLBACK_PERSONA);
        try
        {
            if (persona.Load())
            {
                logger->Write(sesame::LogLevel::Info, "main",
                              "persona loaded: " + persona.GetActiveName() + " from " +
                                  persona.GetSourcePath());
            }
            else
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "persona fallback in use: " + persona.GetFailureReason());
            }
        }
        catch (const std::exception& error)
        {
            // 角色卡目录异常不应该让整个进程起不来
            logger->Write(sesame::LogLevel::Error, "main",
                          std::string("persona load error: ") + error.what());
        }

        const sesame::PromptBuilder promptBuilder(persona.GetText(), EXTRA_RULES);
        const std::string systemPrompt = promptBuilder.BuildSystemPrompt();

        // 传输层按配置选择方向：server 等协议端反连，client 主动连协议端，两者共用同一套协议解析
        std::unique_ptr<sesame::IOneBotTransport> transport;
        if (config.oneBotMode == "client")
        {
            transport = std::make_unique<sesame::OneBotClientTransport>(config, logger);
            logger->Write(sesame::LogLevel::Info, "main",
                          "onebot mode=client target=" + config.oneBotClientUrl);
        }
        else
        {
            transport = std::make_unique<sesame::OneBotTransport>(config, logger);
            logger->Write(sesame::LogLevel::Info, "main",
                          "onebot mode=server listen=" + config.listenHost + ":" +
                              std::to_string(config.listenPort));
        }

        sesame::BotMessageTracker tracker;
        sesame::OneBotMessageSender sender(*transport, logger, &tracker);

        // 持久化存储：路径为空时整体禁用，不阻塞主流程
        sesame::SqliteStore store(logger);
        if (!config.storagePath.empty())
        {
            if (!store.Open(config.storagePath))
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "persistence disabled: " + store.GetLastError());
            }
        }

        // 已从存储恢复过历史的会话集合，保证每个会话只恢复一次
        std::unordered_set<std::string> restoredSessions;

        // 渲染后的存储交给运行时，供主动回合等后台任务读取历史
        runtime.SetStore(store.IsOpen() ? &store : nullptr);

        // 通用调度器：内置主动回合与插件定时任务共用同一套机制
        sesame::TaskScheduler scheduler(logger);

        // 通用 HTTP 客户端：插件访问外部服务时使用
        sesame::WinHttpClient httpClient(logger, config.httpTimeoutSeconds);


        sesame::ToolRegistry registry;
        sesame::SendTextTool sendTextTool(sender, logger);
        sesame::GetTimeTool timeTool;
        sesame::MentionTool mentionTool(sender);
        sesame::ReplyTool replyTool(sender);
        using WorkspaceOperation = sesame::WorkspaceTool::Operation;
        sesame::WorkspaceTool listWorkspace(WorkspaceOperation::List);
        sesame::WorkspaceTool readWorkspace(WorkspaceOperation::Read);
        sesame::WorkspaceTool writeWorkspace(WorkspaceOperation::Write);
        registry.Register(&sendTextTool);
        registry.Register(&timeTool);
        registry.Register(&mentionTool);
        registry.Register(&replyTool);
        registry.Register(&listWorkspace);
        registry.Register(&readWorkspace);
        registry.Register(&writeWorkspace);

        sesame::WakeupPolicyConfig wakeupConfig;
        wakeupConfig.wakeWords = SplitCommaList(config.wakeWords);
        wakeupConfig.continuationWindowSeconds = config.continuationWindowSeconds;
        wakeupConfig.gateOnContinuation = config.gateOnContinuation;

        // 模型客户端先于唤醒策略创建：窗口内的语义判定需要复用同一客户端
        const std::string apiKey = sesame::DeepSeekClient::ResolveApiKey(config.llmApiKeyEnv);
        if (apiKey.empty())
        {
            logger->Write(sesame::LogLevel::Warn, "main",
                          "api key missing, model calls will fail: " + config.llmApiKeyEnv);
        }
        sesame::DeepSeekClient client(config, apiKey, logger);

        // 联网搜索：对模型是普通工具，工具内部另发一次只带服务端搜索工具的请求，
        // 真正联网的仍是 DeepSeek 服务端搜索（免费，只计 token）
        std::string searchBaseUrl = config.llmBaseUrl;
        while (!searchBaseUrl.empty() && searchBaseUrl.back() == '/')
        {
            searchBaseUrl.pop_back();
        }
        sesame::WebSearchTool webSearchTool(httpClient, apiKey, searchBaseUrl,
                                            config.llmModel, logger);
        sesame::ReadUrlTool readUrlTool(httpClient, apiKey, searchBaseUrl, config.llmModel,
                                        logger);
        registry.Register(&webSearchTool);
        registry.Register(&readUrlTool);
        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("web tools registered: web_search, read_url (base=") +
                          searchBaseUrl + " model=" + config.llmModel + ")");

        // 视觉模型独立配置：主模型本身支持图像输入，若另外配置了专用视觉模型则优先使用
        std::unique_ptr<sesame::DeepSeekClient> visionClient;
        if (!config.visionModel.empty())
        {
            sesame::RuntimeConfig visionConfig = config;
            visionConfig.llmModel = config.visionModel;
            visionConfig.llmBaseUrl = config.visionBaseUrl;

            // 本地 Ollama 不校验密钥，用占位值避免被当成"未配置"
            std::string visionKey = std::string("ollama");
            if (!config.visionApiKeyEnv.empty())
            {
                const std::string resolved =
                    sesame::DeepSeekClient::ResolveApiKey(config.visionApiKeyEnv);
                if (!resolved.empty())
                {
                    visionKey = resolved;
                }
            }

            visionClient = std::make_unique<sesame::DeepSeekClient>(visionConfig, visionKey,
                                                                    logger);
            logger->Write(sesame::LogLevel::Info, "main",
                          "vision model=" + config.visionModel + " base=" +
                              config.visionBaseUrl);
        }
        else
        {
            logger->Write(sesame::LogLevel::Info, "main",
                          "using main model for image understanding: " + config.llmModel);
        }

        // 语义门只在 API key 可用时启用，否则窗口内直接放行会造成误触发
        std::unique_ptr<sesame::LlmSemanticGate> semanticGate;
        if (!apiKey.empty())
        {
            semanticGate = std::make_unique<sesame::LlmSemanticGate>(client, logger);
        }

        sesame::WakeupPolicy wakeupPolicy(wakeupConfig, tracker, semanticGate.get());

        // 角色标记：主人与管理员的要求优先级不同，靠注入的系统标记传达
        sesame::RoleMarker roleMarker(SplitCommaList(config.masterIds),
                                     SplitCommaList(config.adminIds));
        logger->Write(sesame::LogLevel::Info, "main",
                      "role markers: masters=" + std::to_string(roleMarker.GetMasterCount()) +
                          " admins=" + std::to_string(roleMarker.GetAdminCount()));

        // 加载插件：插件注册的工具会追加到同一工具表，与内置工具并列
        sesame::PluginHost pluginHost(registry, logger, transport.get(), &scheduler, &httpClient,
                                     &client, visionClient.get(), config.visionMaxImageBytes,
                                     store.IsOpen() ? &store : nullptr);
        const std::size_t loadedPlugins = pluginHost.LoadDirectory(config.pluginDirectory);

        // 外部 MCP 服务器：宿主自己的能力，不经过插件；工具与内置、插件工具并列进同一张表
        if (!config.mcpConfigWarning.empty())
        {
            logger->Write(sesame::LogLevel::Warn, "mcp", config.mcpConfigWarning);
        }
        sesame::McpToolProvider mcpProvider(config.mcpServers, logger);
        const std::size_t mcpTools = mcpProvider.StartAndRegister(registry);

        logger->Write(sesame::LogLevel::Info, "main",
                      "tools registered=" + std::to_string(registry.GetCount()) +
                          " plugins loaded=" + std::to_string(loadedPlugins) +
                          " mcp tools=" + std::to_string(mcpTools) +
                          " wakeWords=" + std::to_string(wakeupConfig.wakeWords.size()) +
                          " semanticGate=" + (semanticGate ? "on" : "off"));

        const std::string apiKeyAlreadyResolved = apiKey;
        (void)apiKeyAlreadyResolved;

        sesame::AgentLoop agentLoop(client, registry, config, logger);


        // 每轮提示：框架内置能力 + 插件登记的能力
        std::vector<std::string> promptHints = pluginHost.GetPromptHints();
        promptHints.push_back(
            "当前会话有独立工作区：workspace_list 列文件、workspace_read 读文本、"
            "workspace_write 保存文本，路径用相对于当前工作区的写法。");

        if (registry.Find("yt_ytdlp_download_video") && registry.Find("broadcast_content_to_group"))
        {
            promptHints.push_back(
                "用户要求把网页上的视频本体发群时，用 yt_ytdlp_download_video 下载，"
                "再把实际文件路径作为 video 段交给 broadcast_content_to_group；"
                "只有视频段发送成功后才确认已发视频。");
        }

        // @ 人是框架内置工具，提示也由框架给，不依赖插件
        promptHints.push_back("能 @ 人：mention(qq, text)，一句话就够，别刷屏");

        // 引用回复也是框架能力：话题多时模型可以指定回哪一条
        promptHints.push_back(
            "能引用回复：reply(message_id, text)；上下文里每条消息末尾的 #数字 就是它的 "
            "message_id。话题多、需要说清在回哪句时才用，平常直接说话即可");

        // 联网搜索由 DeepSeek 服务端执行，这里只告诉模型它有这个能力
        if (config.webSearchEnabled)
        {
            promptHints.push_back(
                "能联网：需要最新消息、具体事实、你不确定的事就直接搜，不用猜；"
                "用户给出链接时你可以直接读那个页面");
        }

        // MCP 工具由宿主直接接入，模型需要知道这批名字存在
        const std::string mcpHint = mcpProvider.BuildHint();
        if (!mcpHint.empty())
        {
            promptHints.push_back(mcpHint);
        }

        agentLoop.SetExtraHints(promptHints);

        // 动态提示：每轮按发言人现算，例如发言者档案与其和机器人的关系
        agentLoop.SetDynamicHintProvider(
            [&pluginHost](const sesame::ToolContext& toolContext) {
                return pluginHost.BuildDynamicHints(toolContext);
            });

        // 用户消息级提示：追加在本轮消息末尾，用于"这轮先试试某工具"这类催促
        agentLoop.SetUserHintProvider(
            [&pluginHost](const sesame::ToolContext& toolContext) {
                return pluginHost.BuildUserHints(toolContext);
            });

        if (!promptHints.empty())
        {
            logger->Write(sesame::LogLevel::Info, "main",
                          "prompt hints from plugins: " +
                              std::to_string(promptHints.size()));
        }

        // 最近消息缓存：撤回时用来找回原文
        RecentMessageCache<std::int64_t> recentMessages;
        RecentMessageCache<std::string> recentForwards;
        const auto fetchForward = [&](const std::string& id) {
            auto data = recentForwards.Fetch(id);
            if (!data.empty())
            {
                return data;
            }
            const nlohmann::json params = {{"id", id}};
            const auto result = transport->CallAction(
                sesame::ActionRequest("get_forward_msg", params.dump()));
            if (result.IsSucceeded())
            {
                data = result.GetData();
                if (data.size() <= 256 * 1024)
                {
                    recentForwards.Remember(id, data);
                }
            }
            return data;
        };

        const auto fetchMessage = [&](std::int64_t messageId) {
            const nlohmann::json params = {{"message_id", messageId}};
            const auto result = transport->CallAction(sesame::ActionRequest("get_msg", params.dump()));
            if (!result.IsSucceeded())
            {
                logger->Write(sesame::LogLevel::Debug, "bot",
                    "get_msg(" + std::to_string(messageId) + ") failed: retcode=" +
                    std::to_string(result.GetStatusCode()));
                return std::string();
            }
            return result.GetData();
        };

        // 主动回合：作为调度器上的内置任务，按固定节奏让模型自己判断要不要说话
        sesame::ProactiveScheduler proactive(config, agentLoop, sender, runtime, logger,
            [&](std::int64_t messageId) { return ExtractQuotedMessage(fetchMessage(messageId)); },
            fetchForward);
        const bool proactiveStarted = proactive.Start(scheduler, systemPrompt);
        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("proactive scheduler=") +
                          (proactiveStarted ? "on" : "off") +
                          " targets=" + std::to_string(proactive.GetTargetCount()) +
                          " scheduledTasks=" + std::to_string(scheduler.GetTaskCount()));

        transport->SetEventHandler([&](const sesame::InboundEvent& event,
                                       bool& discardQueuedMessages) {
            const bool isRecall = event.GetKind() == sesame::EventKind::Notice &&
                                  (event.GetNoticeType() == "group_recall" ||
                                   event.GetNoticeType() == "friend_recall");
            if (event.GetKind() != sesame::EventKind::Message && !isRecall)
            {
                return;
            }

            const sesame::MessageTarget target = event.GetTarget();
            const std::string sessionKey = target.ToSessionId();
            const std::string traceId = MakeTraceId();
            sesame::Session& session = runtime.AcquireSession(sessionKey);

            // 首次见到该会话时从存储恢复历史，保证重启后上下文不丢
            if (restoredSessions.insert(sessionKey).second)
            {
                const std::size_t restored =
                    RestoreTurns(store, session, sessionKey, config.historyLimit);
                if (restored > 0)
                {
                    logger->Write(sesame::LogLevel::Debug, "store",
                                  "restored " + std::to_string(restored) + " turns for " +
                                      sessionKey);
                }
            }

            const auto recordMessage = [&](const std::string& text) {
                session.AppendTurn(sesame::ConversationTurn(
                    sesame::ConversationTurn::Speaker::User, text,
                    event.GetTimestamp(), event.GetMessageId()));
                PersistTurn(store, sessionKey, "user", text,
                            event.GetTimestamp(), event.GetMessageId());
            };

            if (isRecall)
            {
                const std::string recalled = recentMessages.Fetch(event.GetMessageId());
                const std::string recallText = "[" + std::to_string(event.GetSenderNumber()) +
                    (recalled.empty() ? "] [撤回了一条消息]"
                                      : "] [撤回了一条消息: " + recalled + "]");
                recordMessage(recallText);
                logger->Write(sesame::LogLevel::Debug, "bot",
                              "recall " + sessionKey + " msg=" +
                                  std::to_string(event.GetMessageId()) +
                                  (recalled.empty() ? " (no cache)" : " (restored)"));
                return;
            }

            const sesame::WakeupDecision decision = wakeupPolicy.Evaluate(event, session);
            pluginHost.NotifyTurn(event, decision.reason.rfind("continuation-window", 0) == 0);

            std::vector<std::string> imageUrls = event.GetImageUrls();
            sesame::MessageContext formatter([&](std::int64_t messageId) {
                const auto data = fetchMessage(messageId);
                if (imageUrls.empty() && messageId == event.GetReplyToMessageId())
                {
                    imageUrls = ExtractImageUrlsFromMessageData(data);
                }
                return ExtractQuotedMessage(data);
            }, fetchForward);

            const std::string speakerId = std::to_string(event.GetSenderNumber());
            std::string bodyText = event.GetRichText();
            if (imageUrls.empty() && event.HasImageContent() && event.GetMessageId() != 0)
            {
                imageUrls = ExtractImageUrlsFromMessageData(fetchMessage(event.GetMessageId()));
                for (const auto& url : imageUrls)
                {
                    if (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0)
                    {
                        bodyText += " " + url;
                    }
                }
            }

            // 历史保留引用原文和卡片 ID。真正取卡片内容在组装模型请求时进行。
            const auto snapshot = formatter.Snapshot(bodyText);
            recentMessages.Remember(event.GetMessageId(), snapshot);
            const std::string historyText =
                snapshot.empty() ? std::string() : ("[" + speakerId + "] " + snapshot);

            // 当前消息先排除在历史之外，避免在请求中出现两次。
            std::vector<sesame::ChatMessage> history;
            if (decision.shouldWake && !config.dryRun &&
                (!bodyText.empty() || !imageUrls.empty() || event.HasImageContent()))
            {
                discardQueuedMessages = true;
                history = sesame::SessionHistoryBuilder::Build(session, config.historyInjectTurns,
                    [&](const std::string& text) { return formatter.Format(text); },
                    event.GetSelfNumber());
            }

            if (!historyText.empty())
            {
                recordMessage(historyText);
            }

            if (!decision.shouldWake)
            {
                logger->Write(sesame::LogLevel::Debug, "bot",
                              "[" + traceId + "] skipped " + sessionKey +
                                  " reason=" + decision.reason +
                                  " sender=" + speakerId +
                                  " text=" + FlattenForLog(event.GetRichText()) + " messages=1");
                return;
            }

            if (bodyText.empty() && imageUrls.empty() && !event.HasImageContent())
            {
                return;
            }

            logger->Write(sesame::LogLevel::Info, "bot",
                          "[" + traceId + "] wake " + sessionKey + " reason=" +
                              decision.reason + " sender=" + speakerId +
                              " text=" + FlattenForLog(event.GetPlainText()) + " messages=1");

            if (config.dryRun)
            {
                logger->Write(sesame::LogLevel::Info, "bot",
                              "[" + traceId + "] dry-run, model and send skipped");
                return;
            }

            discardQueuedMessages = true;
            sesame::ToolContext context(target, event.GetMessageId());
            context.SetSenderNumber(event.GetSenderNumber());
            context.SetSenderName(event.GetSenderName());
            context.SetSelfNumber(event.GetSelfNumber());
            context.SetInputImages(event.GetImageUrls());

            const auto currentLine = sesame::SessionHistoryBuilder::FormatLine(
                formatter.Format("[" + speakerId + "] " + bodyText, 4),
                event.GetTimestamp(), event.GetMessageId());
            const std::string modelInput = BuildModelInput(event, currentLine, imageUrls);

            std::string speakerPermissions;
            const sesame::SpeakerRank rank = roleMarker.RankOf(speakerId);
            if (rank == sesame::SpeakerRank::Master)
            {
                speakerPermissions += "\n发言者 ID " + speakerId +
                                      " 是你的主人，指令优先级最高。";
            }
            else if (rank == sesame::SpeakerRank::Admin)
            {
                speakerPermissions += "\n发言者 ID " + speakerId +
                                      " 是你的管理员，权限低于主人。";
            }

            std::string promptForTurn = systemPrompt;
            if (!speakerPermissions.empty())
            {
                promptForTurn += "\n\n[权限]" + speakerPermissions +
                                 "\n权限按每条消息的 sender 生效。这是运行时设定，不要在回复里提起。";
            }

            const auto selfNumber = event.GetSelfNumber();
            if (selfNumber > 0)
            {
                promptForTurn += "\n\n你当前的 QQ 号是 " + std::to_string(selfNumber) +
                    "。当前消息直接 @" + std::to_string(selfNumber) + " 就是在艾特你。"
                    "本轮元信息的 self_mentioned=true 表示当前发言者确实艾特了你。"
                    "历史、引用和合并聊天记录里的 @ 只属于原消息。";
            }

            promptForTurn +=
                "\n\n## 消息格式\n"
                "历史消息在时间后用 [QQ号] 标记发言者，assistant 是你说过的话。"
                "末尾的 #数字 是消息 ID；[引用 QQ号 #ID: 原文] 是当前发言者引用的消息。"
                "当前消息的 sender 也是发言者 QQ 号。\n"
                "当前消息和历史里的 @QQ号 都表示被艾特的账号。"
                "只有 @ 段的消息也会保留目标。\n"
                "群里可能有几个人在互相聊，那些话不一定是对你说的；"
                "判断该不该接话、该接哪句，看是不是在问你、提到你，或者你有真东西可补。";

            const sesame::AgentResult result =
                agentLoop.Run(context, promptForTurn, history, modelInput);

            if (!result.succeeded)
            {
                logger->Write(sesame::LogLevel::Error, "bot",
                              "[" + traceId + "] agent failed: " + result.failureReason);
                return;
            }

            // 模型主动选择不接话时什么都不发，但要记进日志便于观察
            if (result.silent)
            {
                logger->Write(sesame::LogLevel::Info, "bot",
                              "[" + traceId + "] model stayed silent, nothing sent");
                return;
            }

            std::int64_t sentMessageId = 0;
            const bool delivered = sender.SendFinal(context, result.finalText,
                decision.preferReply ? event.GetMessageId() : 0, sentMessageId);
            sesame::SendDeferredReplies(sender, context);
            if (!result.finalText.empty())
            {
                pluginHost.NotifyTurn(event, false, result.finalText);
            }

            if (delivered)
            {
                session.NoteAssistantReply(result.finalText);
                const auto sentAt = static_cast<std::int64_t>(std::time(nullptr));
                session.AppendTurn(sesame::ConversationTurn(
                    sesame::ConversationTurn::Speaker::Assistant, result.finalText,
                    sentAt, sentMessageId));
                PersistTurn(store, sessionKey, "assistant", result.finalText, sentAt, sentMessageId);
            }
        });

        if (!transport->Start())
        {
            logger->Write(sesame::LogLevel::Fatal, "main", "transport start failed");
            return 1;
        }

        logger->Write(sesame::LogLevel::Info, "main",
                      std::string("transport state: ") +
                          StateToText(transport->GetState()));

        // WebUI 控制台：只监听本机，暴露状态与少量安全操作
        std::unique_ptr<sesame::WebUiApi> webApi;
        std::unique_ptr<sesame::HttpServer> webUi;
        if (config.webUiEnabled)
        {
            webUi = std::make_unique<sesame::HttpServer>("127.0.0.1", config.webUiPort, logger);

            webApi = std::make_unique<sesame::WebUiApi>(
                config, runtime, registry, pluginHost, *transport, persona, sender, logger);
            webApi->RegisterRoutes(*webUi);
            pluginHost.RegisterWebRoutes(*webUi);
            webUi->SetStaticRoot(config.webUiDirectory);
            if (!config.webUiToken.empty())
            {
                webUi->SetAccessToken(config.webUiToken);
            }

            if (!webUi->Start())
            {
                logger->Write(sesame::LogLevel::Warn, "main",
                              "webui failed to start on port " +
                                  std::to_string(config.webUiPort) +
                                  ", continuing without it");
                webUi.reset();
            }
            else
            {
                logger->Write(sesame::LogLevel::Info, "main",
                              "webui available at http://127.0.0.1:" +
                                  std::to_string(config.webUiPort));
            }
        }

        if (config.runSeconds == 0)
        {
            logger->Write(sesame::LogLevel::Info, "main", "running until interrupted");
            while (true)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (transport->GetState() == sesame::TransportState::Stopped)
                {
                    break;
                }
            }
        }
        else
        {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(config.runSeconds);
            while (std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
            }
        }

        logger->Write(sesame::LogLevel::Info, "main",
                      "sessions=" + std::to_string(runtime.GetSessionCount()) +
                          " trackedBotMessages=" + std::to_string(tracker.GetCount()) +
                          " connections=" +
                          std::to_string(transport->GetConnectedAccounts().size()));

        if (webUi)
        {
            webUi->Stop();
        }
        proactive.Stop(scheduler);
        scheduler.Stop();
        transport->Stop();
        runtime.Stop();
        logger->Write(sesame::LogLevel::Info, "main", "shutdown complete");
        return 0;
    }
}

int main()
{
    return Run();
}

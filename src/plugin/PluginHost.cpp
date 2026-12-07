#include "sesame/media/ImageProcessor.h"
#include "sesame/plugin/PluginHost.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include <windows.h>

#include "sesame/plugin/PluginAbi.h"
#include "sesame/llm/ModelProviders.h"
#include "sesame/transport/platform/Sha1Base64.h"

namespace sesame
{
    void PluginContext::RegisterTurnObserver(TurnObserver observer)
    {
        m_turnObservers.push_back(std::move(observer));
    }

    const std::vector<IBotContext::TurnObserver>& PluginContext::GetTurnObservers() const
    {
        return m_turnObservers;
    }

    void PluginContext::RegisterWebRoute(const std::string& path, HttpServer::Handler handler)
    {
        m_webRoutes["/api/plugins/" + m_pluginName + "/" + path] = std::move(handler);
    }

    const std::map<std::string, HttpServer::Handler>& PluginContext::GetWebRoutes() const
    {
        return m_webRoutes;
    }

    void PluginHost::RegisterWebRoutes(HttpServer& server) const
    {
        for (const auto& plugin : m_plugins)
        {
            for (const auto& route : plugin->context->GetWebRoutes())
            {
                server.Route(route.first, route.second);
            }
        }
    }

    void PluginHost::NotifyTurn(const InboundEvent& event, bool continuation,
                                const std::string& reply) const
    {
        for (const auto& plugin : m_plugins)
        {
            for (const auto& observe : plugin->context->GetTurnObservers())
            {
                try
                {
                    observe(event, continuation, reply);
                }
                catch (const std::exception& error)
                {
                    if (m_logger)
                        m_logger->Write(LogLevel::Warn, "plugin", plugin->name + ": " + error.what());
                }
                catch (...)
                {
                    if (m_logger)
                        m_logger->Write(LogLevel::Warn, "plugin", plugin->name + " turn observer failed");
                }
            }
        }
    }

    namespace
    {
        // 把动态库句柄还原为系统类型
        HMODULE ToModule(void* handle)
        {
            return static_cast<HMODULE>(handle);
        }

        // 包住插件调用的异常隔离，任何异常都不允许穿透到宿主
        template <typename Action>
        bool InvokeGuarded(const std::shared_ptr<ILogger>& logger,
                           const std::string& pluginName,
                           const char* operation,
                           Action action)
        {
            try
            {
                action();
                return true;
            }
            catch (const std::exception& error)
            {
                if (logger)
                {
                    logger->Write(LogLevel::Error, "plugin",
                                  pluginName + " threw during " + operation + ": " +
                                      error.what());
                }
                return false;
            }
            catch (...)
            {
                if (logger)
                {
                    logger->Write(LogLevel::Error, "plugin",
                                  pluginName + " threw unknown exception during " + operation);
                }
                return false;
            }
        }
    }

    PluginOwnedTool::PluginOwnedTool(ITool* tool, bool ownedByPlugin)
        : m_tool(tool), m_ownedByPlugin(ownedByPlugin)
    {
    }

    ITool* PluginOwnedTool::GetTool() const
    {
        return m_tool;
    }

    bool PluginOwnedTool::IsOwnedByPlugin() const
    {
        return m_ownedByPlugin;
    }

    PluginContext::PluginContext(std::string pluginName,
                                 ToolRegistry& tools,
                                 ILogger* logger,
                                 IOneBotTransport* transport,
                                 IScheduler* scheduler,
                                 IHttpClient* httpClient,
                                 ILlmClient* llmClient,
                                 ILlmClient* visionClient,
                                 std::size_t visionMaxImageBytes,
                                 std::vector<PluginPromptHint>* promptHints,
                                 std::mutex* promptHintsMutex,
                                 std::vector<PluginHintFactory>* dynamicHints,
                                 std::mutex* dynamicHintsMutex,
                                 std::vector<PluginHintFactory>* userHints,
                                 std::mutex* userHintsMutex,
                                 IStore* store, ModelProviders* models)
        : m_pluginName(std::move(pluginName)),
          m_tools(tools),
          m_logger(logger),
          m_transport(transport),
          m_scheduler(scheduler),
          m_httpClient(httpClient),
          m_llmClient(llmClient),
          m_visionClient(visionClient),
          m_visionMaxImageBytes(visionMaxImageBytes),
          m_promptHints(promptHints),
          m_promptHintsMutex(promptHintsMutex),
          m_dynamicHints(dynamicHints),
          m_dynamicHintsMutex(dynamicHintsMutex),
          m_userHints(userHints),
          m_userHintsMutex(userHintsMutex),
          m_store(store),
          m_models(models)
    {
    }

    std::string PluginContext::Chat(const std::string& systemPrompt,
                                    const std::string& userText,
                                    const std::string& model)
    {
        const auto routing = m_models ? m_models->Snapshot() : ModelRouting{};
        const auto selected = routing.ForPlugin(m_pluginName, false);
        auto* client = selected ? selected.get() : m_llmClient;
        if (client == nullptr || userText.empty())
        {
            return std::string();
        }

        std::vector<ChatMessage> messages;
        messages.emplace_back(MessageRole::System, systemPrompt);
        messages.emplace_back(MessageRole::User, userText);

        LlmOptions options;
        options.enableTools = false;
        options.maxOutputTokens = 1200;
        options.temperature = 0.3;
        if (!routing.plugins.count(m_pluginName)) options.model = model;

        const ChatResponse response = client->Chat(messages, {}, options);
        if (!response.succeeded)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                m_pluginName + " chat failed: " + response.failureReason);
            }
            return std::string();
        }
        return response.content;
    }

    std::string PluginContext::LoadRecentTurns(const std::string& sessionId, std::size_t limit)
    {
        nlohmann::json array = nlohmann::json::array();
        if (m_store == nullptr || !m_store->IsOpen() || sessionId.empty())
        {
            return array.dump(-1, ' ', false);
        }

        for (const StoredTurn& turn : m_store->LoadRecentTurns(sessionId, limit))
        {
            nlohmann::json item;
            item["speaker"] = turn.speaker;
            item["text"] = turn.text;
            item["created_at"] = turn.createdAt;
            array.push_back(item);
        }
        return array.dump(-1, ' ', false);
    }

    std::vector<std::string> PluginContext::ListSessionIds(std::size_t limit)
    {
        std::vector<std::string> ids;
        if (m_store == nullptr || !m_store->IsOpen())
        {
            return ids;
        }

        for (const StoredSessionSummary& summary : m_store->ListSessions(limit))
        {
            if (!summary.sessionId.empty())
            {
                ids.push_back(summary.sessionId);
            }
        }
        return ids;
    }

    void PluginContext::RegisterDynamicHint(
        const std::string& name,
        std::function<std::string(const ToolContext&)> factory)
    {
        if (!factory || m_dynamicHints == nullptr || m_dynamicHintsMutex == nullptr)
        {
            return;
        }

        std::lock_guard<std::mutex> guard(*m_dynamicHintsMutex);
        m_dynamicHints->push_back({this, name, std::move(factory)});

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "plugin",
                            m_pluginName + " registered a dynamic hint: " + name);
        }
    }

    void PluginContext::RegisterUserHint(
        const std::string& name,
        std::function<std::string(const ToolContext&)> factory)
    {
        if (!factory || m_userHints == nullptr || m_userHintsMutex == nullptr)
        {
            return;
        }

        std::lock_guard<std::mutex> guard(*m_userHintsMutex);
        m_userHints->push_back({this, name, std::move(factory)});

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "plugin",
                            m_pluginName + " registered a user hint: " + name);
        }
    }

    void PluginContext::RegisterPromptHint(const std::string& hint)
    {
        if (hint.empty() || m_promptHints == nullptr || m_promptHintsMutex == nullptr)
        {
            return;
        }

        std::lock_guard<std::mutex> guard(*m_promptHintsMutex);
        m_promptHints->push_back({this, hint});

        if (m_logger)
        {
            m_logger->Write(LogLevel::Debug, "plugin",
                            m_pluginName + " registered a prompt hint");
        }
    }

    void PluginContext::RegisterTool(ITool* tool)
    {
        if (tool == nullptr)
        {
            return;
        }

        m_tools.Register(tool);
        m_registeredTools.emplace_back(tool, true);

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "plugin",
                            m_pluginName + " registered tool " + tool->GetName());
        }
    }

    ILogger* PluginContext::GetLogger()
    {
        return m_logger;
    }

    const std::string& PluginContext::GetPluginName() const
    {
        return m_pluginName;
    }

    int PluginContext::GetHostApiVersion() const
    {
        return PLUGIN_API_VERSION;
    }

    std::string PluginContext::CallAction(const std::string& action,
                                          const std::string& paramsJson)
    {
        m_lastActionError.clear();

        if (m_transport == nullptr)
        {
            m_lastActionError = "no protocol transport attached";
            return std::string();
        }

        const ActionResponse response =
            m_transport->CallAction(ActionRequest(action, paramsJson));

        if (!response.IsSucceeded())
        {
            m_lastActionError = response.GetFailureReason().empty()
                                    ? ("action " + action + " failed")
                                    : response.GetFailureReason();
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                m_pluginName + " action " + action + " failed: " +
                                    m_lastActionError);
            }
            return std::string();
        }

        return response.GetData();
    }

    const std::string& PluginContext::GetLastActionError() const
    {
        return m_lastActionError;
    }

    bool PluginContext::IsProtocolConnected() const
    {
        if (m_transport == nullptr)
        {
            return false;
        }
        return m_transport->GetState() == TransportState::Connected;
    }

    IScheduler* PluginContext::GetScheduler()
    {
        return m_scheduler;
    }

    std::shared_ptr<IDatabase> OpenPluginDatabase(const std::filesystem::path& file);

    std::shared_ptr<IDatabase> PluginContext::OpenDatabase(const std::filesystem::path& file)
    {
        return OpenPluginDatabase(file);
    }

    IHttpClient* PluginContext::GetHttpClient()
    {
        return m_httpClient;
    }

    bool PluginContext::CallTool(const std::string& toolName,
                                 const std::string& argumentsJson,
                                 std::string& content,
                                 std::string& failureReason)
    {
        content.clear();
        failureReason.clear();

        ITool* tool = m_tools.Find(toolName);
        if (tool == nullptr)
        {
            failureReason = "unknown tool: " + toolName;
            return false;
        }

        // 嵌套调用拿不到本轮会话目标，只传空上下文：
        // 取数据的工具够用，发消息类工具会因为缺目标而失败
        const ToolContext nestedContext;

        ToolResult result = ToolResult::Failure("tool did not run");
        try
        {
            result = tool->Execute(nestedContext, argumentsJson);
        }
        catch (const std::exception& error)
        {
            failureReason = std::string("tool threw exception: ") + error.what();
            return false;
        }
        catch (...)
        {
            failureReason = "tool threw unknown exception";
            return false;
        }

        if (!result.IsSucceeded())
        {
            failureReason = result.GetContent();
            return false;
        }

        content = result.GetContent();
        return true;
    }

    std::string PluginContext::DescribeImage(const std::string& imageUrl,
                                             const std::string& prompt)
    {
        // 主模型本身支持图片输入，优先用专用视觉模型（若配置），否则回落到主模型
        const auto selected = m_models ? m_models->Snapshot().ForPlugin(m_pluginName, true) : nullptr;
        ILlmClient* model = selected ? selected.get() :
            (m_visionClient != nullptr ? m_visionClient : m_llmClient);

        if (model == nullptr || imageUrl.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                m_pluginName + " describe image skipped: " +
                                    (model == nullptr ? "no model available"
                                                      : "empty image url"));
            }
            return std::string();
        }

        // 看图前统一处理：先拿到原始字节（本地读盘 / 网络下载），
        // 再按图类型分档，最后编码成 data URI 交给模型。
        // 图片数据只出现在这一次请求里，上下文里永远只有短链接。
        std::vector<std::uint8_t> rawBytes = ImageProcessor::LoadBytes(imageUrl);

        // http 链接本地没有，用宿主的 HTTP 客户端按二进制下载
        if (rawBytes.empty() && imageUrl.rfind("http", 0) == 0 && m_httpClient != nullptr)
        {
            const HttpResponse download = m_httpClient->GetBinary(imageUrl, std::string());
            if (download.succeeded && !download.body.empty())
            {
                rawBytes.assign(download.body.begin(), download.body.end());
            }
        }

        if (rawBytes.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                    m_pluginName + " cannot load image: " + imageUrl);
            }
            return std::string();
        }

        const PreparedResult prepared = ImageProcessor::Prepare(rawBytes);
        if (!prepared.ok || prepared.images.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                m_pluginName + " image prepare failed: " +
                                    (prepared.error.empty() ? "unknown" : prepared.error));
            }
            return std::string();
        }

        std::vector<std::string> imageReferences;
        imageReferences.reserve(prepared.images.size());
        for (const PreparedImage& image : prepared.images)
        {
            imageReferences.push_back(ImageProcessor::ToDataUri(image));
        }

        std::vector<ChatMessage> messages;
        messages.emplace_back(MessageRole::System,
                              "你是图像理解助手。回答简洁直接，只描述你确实看到的内容，"
                              "不确定的地方不要编造，不要输出 Markdown。");

        // 动图会给出多张拼图，全部附上，并在文字里说明这是抽帧
        std::string caption = prompt.empty() ? "描述这张图片的内容。" : prompt;
        if (prepared.animated)
        {
            caption += "（这是动图，共 " + std::to_string(prepared.frameCount) +
                       " 帧，下面是抽帧拼图，每张 3×3，不是完整动画）";
        }

        ChatMessage userMessage(MessageRole::User, caption);
        for (const std::string& reference : imageReferences)
        {
            userMessage.AddImageUrl(reference);
        }
        messages.push_back(userMessage);

        LlmOptions options;
        options.enableTools = false;
        // 推理型模型的 output 里含 reasoning，预算过小会让 content 空掉，必须留足余量
        options.maxOutputTokens = 1500;
        options.temperature = 0.2;

        const ChatResponse response = model->Chat(messages, {}, options);
        if (!response.succeeded)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                m_pluginName + " describe image failed: " +
                                    response.failureReason);
            }
            return std::string();
        }

        if (response.content.empty() && m_logger)
        {
            m_logger->Write(LogLevel::Warn, "plugin",
                            m_pluginName + " vision model returned empty content, tokens=" +
                                std::to_string(response.completionTokens));
        }
        return response.content;
    }

    const std::vector<PluginOwnedTool>& PluginContext::GetRegisteredTools() const
    {
        return m_registeredTools;
    }

    PluginHost::PluginHost(ToolRegistry& tools,
                           std::shared_ptr<ILogger> logger,
                           IOneBotTransport* transport,
                           IScheduler* scheduler,
                           IHttpClient* httpClient,
                           ILlmClient* llmClient,
                           ILlmClient* visionClient,
                           std::size_t visionMaxImageBytes,
                           IStore* store, ModelProviders* models)
        : m_tools(tools),
          m_logger(std::move(logger)),
          m_transport(transport),
          m_scheduler(scheduler),
          m_httpClient(httpClient),
          m_llmClient(llmClient),
          m_visionClient(visionClient),
          m_visionMaxImageBytes(visionMaxImageBytes),
          m_store(store),
          m_models(models)
    {
    }

    PluginHost::~PluginHost()
    {
        UnloadAll();
    }

    bool PluginHost::CreateInstance(LoadedPlugin& plugin)
    {
        const HMODULE module = ToModule(plugin.module);

        using VersionFunction = int (*)();
        using ManifestFunction = const PluginManifest* (*)();
        using CreateFunction = IPlugin* (*)(IBotContext*);
        using DestroyFunction = void (*)(IPlugin*);

        const auto versionFunction =
            reinterpret_cast<VersionFunction>(
                GetProcAddress(module, plugin_entry::VERSION_FUNCTION));
        const auto manifestFunction =
            reinterpret_cast<ManifestFunction>(
                GetProcAddress(module, plugin_entry::MANIFEST_FUNCTION));
        const auto createFunction =
            reinterpret_cast<CreateFunction>(
                GetProcAddress(module, plugin_entry::CREATE_FUNCTION));
        const auto destroyFunction =
            reinterpret_cast<DestroyFunction>(
                GetProcAddress(module, plugin_entry::DESTROY_FUNCTION));

        if (versionFunction == nullptr || manifestFunction == nullptr ||
            createFunction == nullptr || destroyFunction == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                plugin.path + " does not export the required plugin entry points");
            }
            return false;
        }

        const int pluginVersion = versionFunction();
        if (pluginVersion != PLUGIN_API_VERSION)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                plugin.path + " api version " + std::to_string(pluginVersion) +
                                    " does not match host " +
                                    std::to_string(PLUGIN_API_VERSION));
            }
            return false;
        }

        const PluginManifest* manifest = manifestFunction();
        if (manifest == nullptr || manifest->name.empty())
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                plugin.path + " returned an invalid manifest");
            }
            return false;
        }

        plugin.name = manifest->name;
        plugin.destroyFunction = destroyFunction;
        plugin.context = std::make_unique<PluginContext>(plugin.name, m_tools, m_logger.get(),
                                                         m_transport, m_scheduler,
                                                         m_httpClient, m_llmClient,
                                                         m_visionClient,
                                                         m_visionMaxImageBytes,
                                                         &m_promptHints,
                                                         &m_promptHintsMutex,
                                                         &m_dynamicHints,
                                                         &m_dynamicHintsMutex,
                                                         &m_userHints,
                                                         &m_userHintsMutex,
                                                         m_store, m_models);

        IPlugin* instance = nullptr;
        const bool created = InvokeGuarded(m_logger, plugin.name, "create", [&]() {
            instance = createFunction(plugin.context.get());
        });

        if (!created || instance == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "plugin",
                                plugin.name + " failed to create plugin instance");
            }
            return false;
        }

        plugin.instance = instance;
        return true;
    }

    bool PluginHost::LoadPlugin(const std::string& path)
    {
        const auto pluginPath = std::filesystem::u8path(path);
        const HMODULE module = LoadLibraryW(pluginPath.c_str());
        if (module == nullptr)
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Error, "plugin",
                                "LoadLibrary failed for " + path + ", code=" +
                                    std::to_string(GetLastError()));
            }
            return false;
        }

        auto plugin = std::make_unique<LoadedPlugin>();
        plugin->path = path;
        plugin->module = module;

        if (!CreateInstance(*plugin))
        {
            ReleasePlugin(*plugin);
            return false;
        }

        // 加载完成后立即调用 OnLoad，让插件注册工具
        const bool loaded = InvokeGuarded(m_logger, plugin->name, "OnLoad", [&]() {
            plugin->instance->OnLoad(*plugin->context);
        });

        if (!loaded)
        {
            ReleasePlugin(*plugin);
            return false;
        }

        if (m_logger)
        {
            m_logger->Write(LogLevel::Info, "plugin",
                            "loaded " + plugin->name + " from " + path);
        }

        m_plugins.push_back(std::move(plugin));
        return true;
    }

    std::size_t PluginHost::LoadDirectory(const std::string& directory)
    {
        std::size_t loadedCount = 0;

        std::error_code code;
        const auto pluginDirectory = std::filesystem::u8path(directory);
        if (!std::filesystem::is_directory(pluginDirectory, code))
        {
            if (m_logger)
            {
                m_logger->Write(LogLevel::Warn, "plugin",
                                "plugin directory not found: " + directory);
            }
            return 0;
        }

        for (const auto& entry : std::filesystem::directory_iterator(pluginDirectory, code))
        {
            if (!entry.is_regular_file())
            {
                continue;
            }
            if (entry.path().extension() != ".dll")
            {
                continue;
            }
            if (LoadPlugin(entry.path().u8string()))
            {
                ++loadedCount;
            }
        }

        return loadedCount;
    }

    void PluginHost::ReleasePlugin(LoadedPlugin& plugin)
    {
        // 先注销工具，避免插件卸载后宿主仍持有悬空指针
        if (plugin.context)
        {
            for (const PluginOwnedTool& owned : plugin.context->GetRegisteredTools())
            {
                m_tools.Unregister(owned.GetTool());
            }
        }

        // 再取消插件注册的定时任务，防止回调打到即将销毁的对象
        if (m_scheduler != nullptr)
        {
            const std::size_t cancelled = m_scheduler->CancelByName(plugin.name);
            if (cancelled > 0 && m_logger)
            {
                m_logger->Write(LogLevel::Info, "plugin",
                                plugin.name + " cancelled " + std::to_string(cancelled) +
                                    " scheduled task(s)");
            }
        }

        if (plugin.instance != nullptr)
        {
            const IPlugin* instance = plugin.instance;
            InvokeGuarded(m_logger, plugin.name, "OnUnload", [&]() {
                const_cast<IPlugin*>(instance)->OnUnload();
            });

            if (plugin.destroyFunction != nullptr)
            {
                IPlugin* target = plugin.instance;
                InvokeGuarded(m_logger, plugin.name, "destroy", [&]() {
                    plugin.destroyFunction(target);
                });
            }
            plugin.instance = nullptr;
        }

        if (plugin.context)
        {
            const auto ownedByPlugin = [&](const auto& hint) {
                return hint.owner == plugin.context.get();
            };
            // Destroy DLL-owned callbacks before unloading their code.
            std::scoped_lock lock(m_promptHintsMutex, m_dynamicHintsMutex, m_userHintsMutex);
            const auto removeOwnedHints = [&](auto& hints) {
                hints.erase(std::remove_if(hints.begin(), hints.end(), ownedByPlugin), hints.end());
            };
            removeOwnedHints(m_promptHints);
            removeOwnedHints(m_dynamicHints);
            removeOwnedHints(m_userHints);
        }
        plugin.context.reset();

        if (plugin.module != nullptr)
        {
            FreeLibrary(ToModule(plugin.module));
            plugin.module = nullptr;
        }
    }

    void PluginHost::UnloadAll()
    {
        for (auto& plugin : m_plugins)
        {
            if (plugin)
            {
                ReleasePlugin(*plugin);
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Info, "plugin", "unloaded " + plugin->name);
                }
            }
        }
        m_plugins.clear();
    }

    std::vector<std::string> PluginHost::GetPromptHints() const
    {
        std::lock_guard<std::mutex> guard(m_promptHintsMutex);
        std::vector<std::string> hints;
        hints.reserve(m_promptHints.size());
        for (const auto& item : m_promptHints)
        {
            hints.push_back(item.text);
        }
        return hints;
    }

    std::vector<std::string> PluginHost::BuildDynamicHints(const ToolContext& context) const
    {
        std::vector<PluginHintFactory> factories;
        {
            std::lock_guard<std::mutex> guard(m_dynamicHintsMutex);
            factories = m_dynamicHints;
        }

        std::vector<std::string> hints;
        for (const auto& item : factories)
        {
            if (!item.build)
            {
                continue;
            }
            try
            {
                const std::string hint = item.build(context);
                if (!hint.empty())
                {
                    hints.push_back(hint);
                }
            }
            catch (const std::exception& error)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn, "plugin",
                                    "dynamic hint " + item.name + " threw: " + error.what());
                }
            }
            catch (...)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn, "plugin",
                                    "dynamic hint " + item.name + " threw unknown exception");
                }
            }
        }
        return hints;
    }

    std::vector<std::string> PluginHost::BuildUserHints(const ToolContext& context) const
    {
        std::vector<PluginHintFactory> factories;
        {
            std::lock_guard<std::mutex> guard(m_userHintsMutex);
            factories = m_userHints;
        }

        std::vector<std::string> hints;
        for (const auto& item : factories)
        {
            if (!item.build)
            {
                continue;
            }
            try
            {
                const std::string hint = item.build(context);
                if (!hint.empty())
                {
                    hints.push_back(hint);
                }
            }
            catch (const std::exception& error)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn, "plugin",
                                    "user hint " + item.name + " threw: " + error.what());
                }
            }
            catch (...)
            {
                if (m_logger)
                {
                    m_logger->Write(LogLevel::Warn, "plugin",
                                    "user hint " + item.name + " threw unknown exception");
                }
            }
        }
        return hints;
    }

    std::size_t PluginHost::GetPluginCount() const
    {
        return m_plugins.size();
    }

    std::string PluginHost::GetToolOwner(const ITool* tool) const
    {
        for (const auto& plugin : m_plugins)
        {
            for (const auto& entry : plugin->context->GetRegisteredTools())
            {
                if (entry.GetTool() == tool) return plugin->name;
            }
        }
        return {};
    }

    std::vector<std::string> PluginHost::GetPluginNames() const
    {
        std::vector<std::string> names;
        names.reserve(m_plugins.size());
        for (const auto& plugin : m_plugins)
        {
            if (plugin)
            {
                names.push_back(plugin->name);
            }
        }
        return names;
    }
}

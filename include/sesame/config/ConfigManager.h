#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "sesame/mcp/McpServerConfig.h"

namespace sesame
{
    // 运行时配置，全部字段都有默认值，不含任何本机绝对路径
    class RuntimeConfig
    {
    public:
        // 默认构造，使用安全的内网监听与通用默认值
        RuntimeConfig() = default;

        // OneBot 反向 WebSocket 监听地址
        std::string listenHost = "127.0.0.1";
        // OneBot 反向 WebSocket 监听端口
        std::uint16_t listenPort = 6199;
        // OneBot 握手时校验的访问令牌，空字符串表示不校验
        std::string accessToken;
        // Agent 循环的最大步数
        std::size_t maxAgentSteps = 32;
        // 并行处理入站消息的工作线程数，同一会话仍按顺序处理
        std::size_t messageWorkerCount = 4;
        // LLM 单次请求超时秒数
        std::size_t llmTimeoutSeconds = 120;
        // 单个工具执行超时秒数
        std::size_t toolTimeoutSeconds = 60;
        // 单会话保留的历史轮数
        std::size_t historyLimit = 50;
        // 续聊窗口秒数，窗口内视为仍在对话
        std::size_t continuationWindowSeconds = 120;
        // 同一会话两条回复之间的最短间隔，防止窗口内连发刷屏
        std::size_t replyCooldownSeconds = 20;
        // 窗口内是否用语义门二次判定（默认关闭，关闭时窗口内消息全部交给模型判断）
        bool gateOnContinuation = false;
        // LLM 服务地址
        std::string llmBaseUrl = "https://api.deepseek.com";
        // LLM 模型名称
        std::string llmModel = "deepseek-flash";

        // 是否启用 DeepSeek 服务端联网搜索与读链接（按次计费）
        bool webSearchEnabled = false;
        // 存放 API 密钥的环境变量名，不直接存密钥
        std::string llmApiKeyEnv = "DEEPSEEK_API_KEY";
        // 日志的最低输出级别文本
        std::string logLevel = "Info";
        // 插件目录列表，相对路径基于工作目录
        std::string pluginDirectory = "plugins";
        // 进程运行时长秒数，0 表示长期运行，非零用于脚本化验证
        std::uint64_t runSeconds = 0;
        // 人设文件路径，UTF-8 文本，缺失时使用内置回退人设
        // 角色卡目录，每张卡是一个 .md 或 .txt 文件
        std::string personaDirectory = "personas";
        // 启用的角色卡名（不含扩展名），空表示使用目录中第一张
        std::string personaName;
        // 唤醒词列表，逗号分隔，用于群里无 @ 时判定是否响应
        std::string wakeWords = "大肥鱼,肥鱼,deepseek,ds,本鱼";
        // 注入历史的最大轮数
        std::size_t historyInjectTurns = 20;
        // 持久化数据库路径，为空表示不持久化
        std::string storagePath = "data/sesamebot.db";
        // 日志文件路径，为空表示只输出到控制台
        std::string logPath = "logs/sesamebot.log";
        // OneBot 接入模式：server 等待协议端反连，client 主动连接协议端
        std::string oneBotMode = "server";
        // client 模式下的协议端 WS 服务地址
        std::string oneBotClientUrl = "ws://127.0.0.1:3001/";
        // client 模式下的访问令牌
        std::string oneBotClientToken;
        // 只读模式：只做唤醒判定与日志，不调用模型也不发送消息，用于安全联调
        bool dryRun = false;
        // 主人编号列表，逗号分隔，用于注入权限标记
        std::string masterIds;
        // 管理员编号列表，逗号分隔，权限低于主人
        std::string adminIds;
        // 主动回合的目标群号，逗号分隔，为空表示不启用
        std::string proactiveGroups;
        // 主动回合间隔分钟数
        std::size_t proactiveIntervalMinutes = 75;
        // 主动回合只在此时段内触发（小时，含起不含止）
        std::size_t proactiveActiveStart = 8;
        std::size_t proactiveActiveEnd = 24;
        // 通用 HTTP 客户端超时秒数
        std::size_t httpTimeoutSeconds = 30;
        // 视觉模型名，为空表示不支持看图
        std::string visionModel;
        // 视觉模型服务地址，默认走本地 Ollama 的 OpenAI 兼容接口
        std::string visionBaseUrl = "http://127.0.0.1:11434/v1";
        // 视觉模型密钥环境变量名，本地 Ollama 可为空
        std::string visionApiKeyEnv;
        // 看图时允许下载的最大图片字节数
        std::size_t visionMaxImageBytes = 8 * 1024 * 1024;
        // 是否启用 WebUI 控制台
        bool webUiEnabled = true;
        // WebUI 监听端口
        std::size_t webUiPort = 5098;
        // WebUI 访问令牌，为空表示不校验
        std::string webUiToken;
        // WebUI 静态文件目录
        std::string webUiDirectory = "ui";
        // 外部 MCP 服务器列表，来自 framework.json 或 SESAME_MCP_SERVERS
        std::vector<McpServerConfig> mcpServers;
        std::string mcpConfigWarning;
    };

    // 配置管理器，按 JSON、环境变量、内置默认值的顺序选择每个字段
    class ConfigManager
    {
    public:
        // 构造时不读取任何外部状态
        ConfigManager() = default;

        // 加载当前进程的框架配置
        RuntimeConfig Load();

        // 读取环境变量，缺失时返回后备值
        static std::string ReadEnvironment(const std::string& name,
                                           const std::string& fallback);

        // 读取环境变量并解析为正整数，失败时返回后备值
        static std::uint64_t ReadEnvironmentNumber(const std::string& name,
                                                   std::uint64_t fallback);

    private:
        // 当前已加载的配置，便于重复调用时复用
        RuntimeConfig m_config;
    };
}

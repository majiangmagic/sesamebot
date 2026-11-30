#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sesame/config/ConfigManager.h"
#include "sesame/core/AgentLoop.h"
#include "sesame/core/BotRuntime.h"
#include "sesame/core/IScheduler.h"
#include "sesame/core/MessageContext.h"
#include "sesame/core/MessageSender.h"
#include "sesame/logging/Logger.h"

namespace sesame
{
    // 主动回合：作为调度器上的一个内置任务，按固定节奏让模型判断要不要说话
    class ProactiveScheduler
    {
    public:
        // 以配置、Agent、发送器、运行时与日志器构造
        ProactiveScheduler(RuntimeConfig config,
                           AgentLoop& agentLoop,
                           IMessageSender& sender,
                           BotRuntime& runtime,
                           std::shared_ptr<ILogger> logger,
                           MessageContext::FetchQuote fetchQuote,
                           MessageContext::FetchForward fetchForward);

        // 析构时不主动取消任务，取消由 Stop 显式完成
        ~ProactiveScheduler() = default;

        // 在给定调度器上注册主动回合任务，未配置群组时返回 false
        bool Start(IScheduler& scheduler, const std::string& systemPrompt);

        // 从调度器上取消主动回合任务
        void Stop(IScheduler& scheduler);

        // 返回是否已注册任务
        bool IsRunning() const;

        // 返回配置的目标群数量
        std::size_t GetTargetCount() const;

        // 立即执行一次全部目标，用于手动触发与测试
        void RunOnce();

        // 判断当前是否在允许主动说话的时段内
        bool IsWithinActiveHours() const;

    private:
        // 对单个群执行一次主动回合
        void WakeSession(std::int64_t groupNumber);

        // 从存储恢复会话历史，保证主动回合能看到上下文
        void RestoreHistory(const std::string& sessionKey);

        // 返回本次应使用的系统提示
        std::string BuildProactivePrompt() const;

        // 运行时配置
        RuntimeConfig m_config;

        // Agent 循环引用
        AgentLoop& m_agentLoop;

        // 消息发送器引用
        IMessageSender& m_sender;

        // 运行时引用
        BotRuntime& m_runtime;

        // 日志器
        std::shared_ptr<ILogger> m_logger;
        MessageContext::FetchQuote m_fetchQuote;
        MessageContext::FetchForward m_fetchForward;

        // 目标群号列表
        std::vector<std::int64_t> m_targets;

        // 调度器上的任务标识
        std::string m_taskId;

        // 启动时的人设提示
        std::string m_systemPrompt;

        // 是否已注册任务
        bool m_running = false;
    };
}

#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "sesame/api/BotTypes.h"
#include "sesame/config/ConfigManager.h"
#include "sesame/domain/Session.h"
#include "sesame/logging/Logger.h"
#include "sesame/storage/IStore.h"

namespace sesame
{
    // 运行时的启动结果，用于报告装配是否成功
    class StartupReport
    {
    public:
        // 装配是否成功
        bool succeeded = false;
        // 失败原因，成功时为空
        std::string failureReason;
        // 已加载的配置摘要
        std::string configSummary;
    };

    // 机器人运行时，持有配置、日志与会话表，是所有组件的装配中心
    class BotRuntime
    {
    public:
        // 以配置与日志器构造运行时
        BotRuntime(RuntimeConfig config, std::shared_ptr<ILogger> logger);

        // 执行启动流程，完成自检并返回报告
        StartupReport Start();

        // 停止运行时并释放会话资源
        void Stop();

        // 取得会话，不存在时按配置的历史上限创建
        Session& AcquireSession(const SessionId& sessionId);

        // 取得会话专属锁，串行保护同一会话的历史读写
        std::shared_ptr<std::mutex> AcquireSessionMutex(const SessionId& sessionId);

        // 查询当前会话数量
        std::size_t GetSessionCount() const;

        // 返回运行时配置的只读引用
        const RuntimeConfig& GetConfig() const;

        // 绑定持久化存储，允许为空表示不使用存储
        void SetStore(IStore* store);

        // 返回持久化存储指针，未绑定时为空
        IStore* GetStore() const;

    private:
        // 运行时配置快照
        RuntimeConfig m_config;

        // 日志器共享指针
        std::shared_ptr<ILogger> m_logger;

        // 会话表，键为会话标识
        std::unordered_map<std::string, Session> m_sessions;

        // 会话锁表，保证同一会话串行、不同会话可并发
        std::unordered_map<std::string, std::shared_ptr<std::mutex>> m_sessionMutexes;

        // 保护会话和会话锁表
        mutable std::mutex m_sessionsMutex;

        // 运行状态，避免重复启动
        bool m_running = false;

        // 持久化存储指针，可为空
        IStore* m_store = nullptr;
    };
}

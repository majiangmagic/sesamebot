#pragma once

#include <cstdint>
#include <string>
#include <utility>

namespace sesame
{
    // 账户标识，对应 OneBot 的 self_id，空字符串表示未绑定
    using AccountId = std::string;

    // 会话标识，由消息类型与目标编号组合而成
    using SessionId = std::string;

    // 分布式追踪标识，用于串联一条消息的完整处理链路
    using TraceId = std::string;

    // 消息发送目标的类型
    enum class TargetKind
    {
        // 群聊目标
        Group,
        // 私聊目标
        Private
    };

    // 一条消息要送达的目标，包含类型与编号。
    // 实现全部内联，使插件无需链接宿主库即可使用。
    class MessageTarget
    {
    public:
        // 默认构造表示无效目标
        MessageTarget() = default;

        // 以类型与编号构造目标
        MessageTarget(TargetKind kind, std::int64_t number)
            : m_kind(kind), m_number(number)
        {
        }

        // 返回目标类型
        TargetKind GetKind() const
        {
            return m_kind;
        }

        // 返回目标编号，群号为群号，私聊为用户号
        std::int64_t GetNumber() const
        {
            return m_number;
        }

        // 判断目标是否有效
        bool IsValid() const
        {
            return m_number > 0;
        }

        // 生成会话标识，格式为 group:123 或 private:456
        SessionId ToSessionId() const
        {
            const std::string prefix = (m_kind == TargetKind::Group) ? "group:" : "private:";
            return prefix + std::to_string(m_number);
        }

    private:
        // 目标类型，默认私聊
        TargetKind m_kind = TargetKind::Private;

        // 目标编号，0 表示未设置
        std::int64_t m_number = 0;
    };

    // 连接与运行状态的枚举
    enum class TransportState
    {
        // 已停止，未监听
        Stopped,
        // 正在监听，等待协议端连接
        Listening,
        // 已连接且握手完成
        Connected
    };
}

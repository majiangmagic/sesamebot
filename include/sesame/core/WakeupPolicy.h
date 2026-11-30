#pragma once

#include <string>
#include <vector>

#include "sesame/api/OneBotTypes.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/core/ISemanticGate.h"
#include "sesame/domain/Session.h"

namespace sesame
{
    // 唤醒判定结果，包含结论与命中原因，便于日志追踪
    class WakeupDecision
    {
    public:
        // 是否应当进入模型推理
        bool shouldWake = false;

        // 命中的规则标识，例如 mention、wake-word:肥鱼、continuation-window
        std::string reason;

        // 是否需要以引用方式回复
        bool preferReply = false;
    };

    // 唤醒策略配置
    class WakeupPolicyConfig
    {
    public:
        // 唤醒词列表，空列表表示只认 @ 与引用
        std::vector<std::string> wakeWords;

        // 续聊窗口秒数，窗口内视为仍在对话
        std::size_t continuationWindowSeconds = 90;

        // 是否对私聊消息直接唤醒
        bool respondToPrivateMessages = true;

        // 是否允许续聊窗口自动唤醒
        bool enableContinuationWindow = true;

        // 窗口内是否先用语义门做二次判定
        // 默认关闭：窗口本身已经说明对话在继续，交给模型用 stay_silent 自己决定更可靠，
        // 也避免语义门误判把本该回的消息吞掉
        bool gateOnContinuation = false;
    };

    // 唤醒策略，决定一条消息是否值得调用模型，避免无谓的 token 消耗
    class WakeupPolicy
    {
    public:
        // 以策略配置与机器人消息追踪器构造策略，语义门可为空表示不做二次判定
        WakeupPolicy(WakeupPolicyConfig config,
                     const BotMessageTracker& tracker,
                     ISemanticGate* gate = nullptr);

        // 对一条消息做唤醒判定，纯查询不修改任何状态
        WakeupDecision Evaluate(const InboundEvent& event, const Session& session) const;

        // 返回策略配置
        const WakeupPolicyConfig& GetConfig() const;

    private:
        // 检查文本中是否出现任一唤醒词，命中时返回该词
        std::string MatchWakeWord(const std::string& text) const;

        // 用语义门确认窗口内的消息是否真的指向机器人
        WakeupDecision ConfirmWithGate(const InboundEvent& event,
                                       const Session& session) const;

        // 组装语义门输入，把图片信息一并交给判定
        static GateMessage BuildGateMessage(const InboundEvent& event,
                                            const Session& session);

        // 策略配置
        WakeupPolicyConfig m_config;

        // 机器人消息追踪器引用
        const BotMessageTracker& m_tracker;

        // 语义门，空表示窗口内直接唤醒
        ISemanticGate* m_gate;
    };
}

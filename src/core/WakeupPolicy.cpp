#include "sesame/core/WakeupPolicy.h"

namespace sesame
{
    WakeupPolicy::WakeupPolicy(WakeupPolicyConfig config,
                               const BotMessageTracker& tracker,
                               ISemanticGate* gate)
        : m_config(std::move(config)), m_tracker(tracker), m_gate(gate)
    {
    }

    const WakeupPolicyConfig& WakeupPolicy::GetConfig() const
    {
        return m_config;
    }

    std::string WakeupPolicy::MatchWakeWord(const std::string& text) const
    {
        if (text.empty())
        {
            return std::string();
        }

        for (const std::string& word : m_config.wakeWords)
        {
            if (word.empty())
            {
                continue;
            }
            if (text.find(word) != std::string::npos)
            {
                return word;
            }
        }
        return std::string();
    }

    WakeupDecision WakeupPolicy::Evaluate(const InboundEvent& event,
                                          const Session& session) const
    {
        WakeupDecision decision;

        // 自身发出的消息一律不唤醒，避免自问自答的死循环
        if (event.GetSenderNumber() != 0 && event.GetSenderNumber() == event.GetSelfNumber())
        {
            decision.shouldWake = false;
            decision.reason = "self-message";
            return decision;
        }

        // 私聊默认直接响应，符合一对一对话的预期
        if (event.GetTarget().GetKind() == TargetKind::Private)
        {
            if (m_config.respondToPrivateMessages)
            {
                decision.shouldWake = true;
                decision.reason = "private-message";
            }
            else
            {
                decision.reason = "private-disabled";
            }
            return decision;
        }

        // 群里 @ 机器人，最高优先级，明确指向本机器人
        if (event.IsSelfMentioned())
        {
            decision.shouldWake = true;
            decision.reason = "mention";
            return decision;
        }

        // 回复机器人的消息，等价于对话延续，且需要带上引用
        if (event.GetReplyToMessageId() != 0 &&
            m_tracker.WasSentByBot(event.GetReplyToMessageId()))
        {
            decision.shouldWake = true;
            decision.reason = "reply-to-bot";
            return decision;
        }

        // 文本中命中唤醒词
        const std::string matchedWord = MatchWakeWord(event.GetPlainText());
        if (!matchedWord.empty())
        {
            decision.shouldWake = true;
            decision.reason = "wake-word:" + matchedWord;
            return decision;
        }

        // 续聊窗口内继续接话，窗口由最近一次机器人回复时间决定；
        // 文本为空但带图片的消息同样有效，不能因为没文字就当成空消息丢弃
        const bool hasText = !event.GetPlainText().empty();
        const bool hasImage = !event.GetImageUrls().empty();
        if (m_config.enableContinuationWindow && (hasText || hasImage) &&
            session.IsWithinContinuationWindow(
                std::chrono::seconds(m_config.continuationWindowSeconds)))
        {
            // 默认不在窗口内做外部拦截：直接交给模型，由它用 stay_silent 决定回不回
            if (!m_config.gateOnContinuation)
            {
                decision.shouldWake = true;
                decision.reason = "continuation-window";
                return decision;
            }
            return ConfirmWithGate(event, session);
        }

        decision.shouldWake = false;
        decision.reason = "no-trigger";
        return decision;
    }

    GateMessage WakeupPolicy::BuildGateMessage(const InboundEvent& event,
                                               const Session& session)
    {
        GateMessage message;
        message.botLastMessage = session.GetLastAssistantReply();
        message.text = event.GetPlainText();
        message.imageCount = event.GetImageUrls().size();
        message.containsImage = message.imageCount > 0;
        return message;
    }

    WakeupDecision WakeupPolicy::ConfirmWithGate(const InboundEvent& event,
                                                 const Session& session) const
    {
        WakeupDecision decision;

        // 没有语义门时按窗口直接放行，行为与早期版本一致
        if (m_gate == nullptr)
        {
            decision.shouldWake = true;
            decision.reason = "continuation-window";
            return decision;
        }

        const SemanticVerdict verdict = m_gate->Judge(BuildGateMessage(event, session));

        // 判定失败时放行而不是跳过：丢弃消息比多说一句更糟，
        // 真正的"不该接话"交给模型用 stay_silent 处理
        if (!verdict.evaluated)
        {
            decision.shouldWake = true;
            decision.reason = "continuation-window+gate-unavailable";
            return decision;
        }

        if (!verdict.addressedToBot)
        {
            decision.shouldWake = false;
            decision.reason = "continuation-window+gate-rejected";
            return decision;
        }

        decision.shouldWake = true;
        decision.reason = "continuation-window+gate-accepted";
        return decision;
    }
}

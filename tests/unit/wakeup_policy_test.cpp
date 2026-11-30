// Wakeup policy unit test: fully offline, no network, no process.
// Covers every branch of the wake decision logic.

#include <cstdio>
#include <string>

#include "sesame/api/OneBotTypes.h"
#include "sesame/core/BotMessageTracker.h"
#include "sesame/core/WakeupPolicy.h"
#include "sesame/domain/Session.h"

namespace
{
    // 记录失败数量的全局计数器，供 main 决定退出码
    int g_failureCount = 0;

    // 断言辅助：条件为假时打印失败并累加计数
    void Check(bool condition, const char* label)
    {
        if (condition)
        {
            std::printf("PASS: %s\n", label);
        }
        else
        {
            std::printf("FAIL: %s\n", label);
            ++g_failureCount;
        }
    }

    // 构造一条群消息事件，减少重复代码
    sesame::InboundEvent MakeGroupEvent(std::int64_t sender, const std::string& text)
    {
        sesame::InboundEvent event(sesame::EventKind::Message, "{}");
        event.SetTarget(sesame::MessageTarget(sesame::TargetKind::Group, 1000000102));
        event.SetSenderNumber(sender);
        event.SetSelfNumber(1000000301);
        event.SetMessageId(1001);
        event.SetPlainText(text);
        return event;
    }

    // 构造一条私聊事件
    sesame::InboundEvent MakePrivateEvent(std::int64_t sender, const std::string& text)
    {
        sesame::InboundEvent event(sesame::EventKind::Message, "{}");
        event.SetTarget(sesame::MessageTarget(sesame::TargetKind::Private, 10001));
        event.SetSenderNumber(sender);
        event.SetSelfNumber(1000000301);
        event.SetMessageId(1002);
        event.SetPlainText(text);
        return event;
    }

    // 构造默认策略：唤醒词为 大肥鱼，窗口 90 秒，允许续聊
    sesame::WakeupPolicyConfig MakeDefaultConfig()
    {
        sesame::WakeupPolicyConfig config;
        config.wakeWords = std::vector<std::string>{std::string("\xE5\xA4\xA7\xE8\x82\xA5\xE9\xB1\xBC")};
        config.continuationWindowSeconds = 90;
        config.respondToPrivateMessages = true;
        config.enableContinuationWindow = true;
        // 与运行时默认一致：窗口内不设外部拦截
        config.gateOnContinuation = false;
        return config;
    }

    // 开启窗口内语义门拦截的配置，用于验证可选的旧行为
    sesame::WakeupPolicyConfig MakeGatedWindowConfig()
    {
        sesame::WakeupPolicyConfig config = MakeDefaultConfig();
        config.gateOnContinuation = true;
        return config;
    }
}

int main()
{
    sesame::BotMessageTracker tracker;
    const sesame::WakeupPolicy policy(MakeDefaultConfig(), tracker);
    sesame::Session session("group:1000000102", 50);

    // 分支 1：机器人自己发的消息不得唤醒
    {
        sesame::InboundEvent event = MakeGroupEvent(1000000301, "self echo");
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(!decision.shouldWake && decision.reason == "self-message", "self message is skipped");
    }

    // 分支 2：私聊默认唤醒
    {
        sesame::InboundEvent event = MakePrivateEvent(10001, "hi");
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason == "private-message", "private message wakes");
    }

    // 分支 3：群里 @ 机器人唤醒，并要求引用回复
    {
        sesame::InboundEvent event = MakeGroupEvent(10001, " hello");
        event.SetSelfMentioned(true);
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason == "mention" && decision.preferReply,
              "mention wakes with reply preference");
    }

    // 分支 4：回复机器人消息唤醒
    {
        tracker.Record(777);
        sesame::InboundEvent event = MakeGroupEvent(10001, "answer to bot");
        event.SetReplyToMessageId(777);
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason == "reply-to-bot" && decision.preferReply,
              "reply to bot message wakes");
    }

    // 分支 5：回复一条非机器人消息不唤醒
    {
        sesame::InboundEvent event = MakeGroupEvent(10001, "answer to someone else");
        event.SetReplyToMessageId(888);
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(!decision.shouldWake && decision.reason == "no-trigger",
              "reply to foreign message does not wake");
    }

    // 分支 6：命中唤醒词
    {
        const std::string text =
            std::string("\xE5\xA4\xA7\xE8\x82\xA5\xE9\xB1\xBC") + " come out";
        sesame::InboundEvent event = MakeGroupEvent(10001, text);
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason.rfind("wake-word:", 0) == 0,
              "wake word triggers");
    }

    // 分支 7：无触发条件下不唤醒
    {
        sesame::InboundEvent event = MakeGroupEvent(10001, "just chatting");
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(!decision.shouldWake && decision.reason == "no-trigger", "plain message is skipped");
    }

    // 分支 8：机器人回复后窗口内唤醒
    {
        session.NoteAssistantReply("previous answer");
        sesame::InboundEvent event = MakeGroupEvent(10001, "continue talking");
        const sesame::WakeupDecision decision = policy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason == "continuation-window",
              "continuation window wakes after bot reply");
    }

    // 分支 9：窗口关闭后不再唤醒
    {
        sesame::Session freshSession("group:1000000102", 50);
        sesame::InboundEvent event = MakeGroupEvent(10001, "continue talking");
        const sesame::WakeupDecision decision = policy.Evaluate(event, freshSession);
        Check(!decision.shouldWake && decision.reason == "no-trigger",
              "no window without prior bot reply");
    }

    // 分支 10：空文本在窗口内不唤醒
    {
        sesame::Session repliedSession("group:1000000102", 50);
        repliedSession.NoteAssistantReply("previous answer");
        sesame::InboundEvent event = MakeGroupEvent(10001, "");
        const sesame::WakeupDecision decision = policy.Evaluate(event, repliedSession);
        Check(!decision.shouldWake, "empty text does not wake even inside window");
    }

    // 语义门替身：按预设结论回答，用于验证策略对门判定的处理
    class StubGate final : public sesame::ISemanticGate
    {
    public:
        // 以预设结论构造替身
        StubGate(bool addressedToBot, bool evaluated)
            : m_addressedToBot(addressedToBot), m_evaluated(evaluated)
        {
        }

        // 返回预设结论，忽略输入
        sesame::SemanticVerdict Judge(const sesame::GateMessage& message) override
        {
            (void)message;
            sesame::SemanticVerdict verdict;
            verdict.addressedToBot = m_addressedToBot;
            verdict.evaluated = m_evaluated;
            return verdict;
        }

    private:
        // 预设是否指向机器人
        bool m_addressedToBot;

        // 预设判定是否成功
        bool m_evaluated;
    };

    // 分支 11：默认配置下窗口不设外部拦截，直接被唤醒
    {
        StubGate gate(true, true);
        const sesame::WakeupPolicy defaultPolicy(MakeDefaultConfig(), tracker, &gate);
        sesame::Session repliedSession("group:1000000102", 50);
        repliedSession.NoteAssistantReply("previous answer");
        sesame::InboundEvent event = MakeGroupEvent(10001, "continue talking");
        const sesame::WakeupDecision decision = defaultPolicy.Evaluate(event, repliedSession);
        Check(decision.shouldWake && decision.reason == "continuation-window",
              "window wakes by default without gate interception");
    }

    // 分支 12：显式开启语义门后，接受与拒绝都按判定走
    {
        sesame::Session repliedSession("group:1000000102", 50);
        repliedSession.NoteAssistantReply("previous answer");
        sesame::InboundEvent event = MakeGroupEvent(10001, "someone else is talking");

        StubGate accept(true, true);
        const sesame::WakeupPolicy acceptPolicy(MakeGatedWindowConfig(), tracker, &accept);
        const sesame::WakeupDecision accepted = acceptPolicy.Evaluate(event, repliedSession);
        Check(accepted.shouldWake && accepted.reason == "continuation-window+gate-accepted",
              "gated window accepts when gate says yes");

        StubGate reject(false, true);
        const sesame::WakeupPolicy rejectPolicy(MakeGatedWindowConfig(), tracker, &reject);
        const sesame::WakeupDecision rejected = rejectPolicy.Evaluate(event, repliedSession);
        Check(!rejected.shouldWake && rejected.reason == "continuation-window+gate-rejected",
              "semantic gate rejection blocks window when enabled");
    }

    // 分支 13：语义门判定失败时放行，不再丢消息
    {
        StubGate gate(false, false);
        const sesame::WakeupPolicy gatedPolicy(MakeGatedWindowConfig(), tracker, &gate);
        sesame::Session repliedSession("group:1000000102", 50);
        repliedSession.NoteAssistantReply("previous answer");
        sesame::InboundEvent event = MakeGroupEvent(10001, "ambiguous message");
        const sesame::WakeupDecision decision = gatedPolicy.Evaluate(event, repliedSession);
        Check(decision.shouldWake && decision.reason == "continuation-window+gate-unavailable",
              "gate failure falls through to wake");
    }

    // 分支 14：语义门不影响明确触发条件
    {
        StubGate gate(false, true);
        const sesame::WakeupPolicy gatedPolicy(MakeDefaultConfig(), tracker, &gate);
        sesame::InboundEvent event = MakeGroupEvent(10001, " hello");
        event.SetSelfMentioned(true);
        const sesame::WakeupDecision decision = gatedPolicy.Evaluate(event, session);
        Check(decision.shouldWake && decision.reason == "mention",
              "semantic gate does not block explicit mention");
    }

    std::printf("---- failures: %d ----\n", g_failureCount);
    return g_failureCount == 0 ? 0 : 1;
}

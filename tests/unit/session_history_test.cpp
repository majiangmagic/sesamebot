// Session history unit test: fully offline.
// Covers the message-sequence normalization that keeps the model API happy:
// when the injection window started on an assistant turn, every request failed
// with "an assistant message must follow a user message".

#include <cstdio>
#include <string>
#include <vector>

#include "sesame/core/SessionHistory.h"
#include "sesame/domain/Session.h"
#include "sesame/llm/LlmTypes.h"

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

    // 追加一条历史，省去重复的枚举写法
    void Append(sesame::Session& session, bool assistant, const std::string& text)
    {
        session.AppendTurn(sesame::ConversationTurn(
            assistant ? sesame::ConversationTurn::Speaker::Assistant
                      : sesame::ConversationTurn::Speaker::User,
            text));
    }

    // 构造一个历史上限足够大的空会话
    sesame::Session MakeSession()
    {
        return sesame::Session(sesame::SessionId("group:1000000102"), 200);
    }

    // 序列是否以 assistant 开头：模型端会因此直接判 400
    bool StartsWithAssistant(const std::vector<sesame::ChatMessage>& messages)
    {
        return !messages.empty() && messages.front().GetRole() == sesame::MessageRole::Assistant;
    }

    // 序列里是否存在连续两条 assistant：同样会判 400
    bool HasConsecutiveAssistant(const std::vector<sesame::ChatMessage>& messages)
    {
        for (std::size_t index = 1; index < messages.size(); ++index)
        {
            if (messages[index - 1].GetRole() == sesame::MessageRole::Assistant &&
                messages[index].GetRole() == sesame::MessageRole::Assistant)
            {
                return true;
            }
        }
        return false;
    }

    // 正文里是否包含指定片段
    bool Contains(const std::string& haystack, const std::string& needle)
    {
        return haystack.find(needle) != std::string::npos;
    }

    // 用例一：窗口起点正好落在机器人发言上（线上 400 的原始形态）
    void TestWindowStartingOnAssistant()
    {
        sesame::Session session = MakeSession();
        Append(session, false, "u1");
        Append(session, true, "a1");
        Append(session, false, "u2");
        Append(session, true, "a2");
        Append(session, false, "u3");
        Append(session, true, "a3");

        // 取最近 3 条 = [a2, u3, a3]，首条是 assistant
        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 3);

        Check(!StartsWithAssistant(messages), "window on assistant: no leading assistant");
        Check(messages.size() == 2, "window on assistant: dropped only the leading turn");
        Check(messages[0].GetRole() == sesame::MessageRole::User, "window on assistant: first is user");
        Check(messages[1].GetRole() == sesame::MessageRole::Assistant, "window on assistant: second is assistant");
        Check(Contains(messages[1].GetContent(), "a3"), "window on assistant: newest reply kept");
    }

    // 用例二：机器人连发多条，历史里出现连续 assistant
    void TestConsecutiveAssistantMerged()
    {
        sesame::Session session = MakeSession();
        Append(session, false, "u1");
        Append(session, true, "a1");
        Append(session, true, "a2");
        Append(session, false, "u2");

        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 10);

        Check(!HasConsecutiveAssistant(messages), "consecutive assistant: merged into one");
        Check(!StartsWithAssistant(messages), "consecutive assistant: starts with user");
        Check(messages.size() == 3, "consecutive assistant: one message fewer");
        Check(Contains(messages[1].GetContent(), "a1") && Contains(messages[1].GetContent(), "a2"),
              "consecutive assistant: both texts kept");
    }

    // 用例三：空正文记录不进序列（模型端会当成非法 content）
    void TestEmptyTurnSkipped()
    {
        sesame::Session session = MakeSession();
        Append(session, false, "");
        Append(session, false, "u1");
        Append(session, true, "");

        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 10);

        Check(messages.size() == 1, "empty turn: skipped");
        Check(messages[0].GetRole() == sesame::MessageRole::User, "empty turn: keeps the real user turn");
        Check(Contains(messages[0].GetContent(), "u1"), "empty turn: content intact");
    }

    // 用例四：窗口内全是机器人发言，序列只能为空
    void TestAllAssistantWindow()
    {
        sesame::Session session = MakeSession();
        Append(session, true, "a1");
        Append(session, true, "a2");

        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 10);

        Check(messages.empty(), "all assistant window: empty sequence");
    }

    // 用例五：正常交替的历史必须原样保留，不能被规范化改坏
    void TestNormalHistoryUnchanged()
    {
        sesame::Session session = MakeSession();
        Append(session, false, "u1");
        Append(session, true, "a1");
        Append(session, false, "u2");
        Append(session, true, "a2");

        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 10);

        Check(messages.size() == 4, "normal history: size unchanged");
        Check(messages[0].GetRole() == sesame::MessageRole::User &&
                  messages[1].GetRole() == sesame::MessageRole::Assistant &&
                  messages[2].GetRole() == sesame::MessageRole::User &&
                  messages[3].GetRole() == sesame::MessageRole::Assistant,
              "normal history: roles unchanged");
        Check(Contains(messages[1].GetContent(), "[我] a1"), "normal history: assistant tagged as self");
    }

    // 用例六：不注入历史时返回空序列
    void TestZeroTurns()
    {
        sesame::Session session = MakeSession();
        Append(session, false, "u1");

        const std::vector<sesame::ChatMessage> messages =
            sesame::SessionHistoryBuilder::Build(session, 0);

        Check(messages.empty(), "zero turns: empty sequence");
    }
}

int main()
{
    TestWindowStartingOnAssistant();
    TestConsecutiveAssistantMerged();
    TestEmptyTurnSkipped();
    TestAllAssistantWindow();
    TestNormalHistoryUnchanged();
    TestZeroTurns();

    if (g_failureCount == 0)
    {
        std::printf("all session history tests passed\n");
        return 0;
    }

    std::printf("%d session history test(s) failed\n", g_failureCount);
    return 1;
}

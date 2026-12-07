#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sesame/api/BotTypes.h"
#include "sesame/api/MessageTypes.h"

namespace sesame
{
    // 入站事件类型，由消息来源适配器归一化
    enum class EventKind
    {
        // 消息事件
        Message,
        // 通知事件
        Notice,
        // 请求事件
        Request,
        // 元事件
        Meta,
        // 无法识别的事件
        Unknown,
        // 消息撤回通知
        Recall
    };

    // 一条由适配器归一化的入站事件
    class InboundEvent
    {
    public:
        // 默认构造表示空事件
        InboundEvent() = default;

        explicit InboundEvent(EventKind kind);

        // 返回事件类型
        EventKind GetKind() const;

        // 有序消息段，可保留提及、媒体和引用等类型。
        void SetMessage(Message message);
        const Message& GetMessage() const;

        // 设置消息目标，解析阶段填充
        void SetTarget(const MessageTarget& target);

        // 返回消息目标
        const MessageTarget& GetTarget() const;

        // 设置发送者编号
        void SetSenderNumber(std::int64_t number);

        // 记录发言人的显示名（群名片优先，其次昵称）
        void SetSenderName(const std::string& name);

        // 返回发言人的显示名，未知时为空
        const std::string& GetSenderName() const;
        // 返回发送者编号
        std::int64_t GetSenderNumber() const;

        // 设置纯文本正文
        void SetPlainText(const std::string& text);

        // 记录带段标记的富文本，用于历史注入（纯文本只用于唤醒词匹配）
        void SetRichText(const std::string& text);

        // 记录合并转发段的标识，用于查询转发内容
        void SetForwardId(const std::string& id);

        // 记录事件时间（unix 秒），用于给历史打时间戳
        void SetTimestamp(std::int64_t unixSeconds);

        // 返回事件时间，未知时为 0
        std::int64_t GetTimestamp() const;
        // 返回合并转发 id，没有则空
        const std::string& GetForwardId() const;
        // 返回带段标记的富文本，未设置时回退到纯文本
        const std::string& GetRichText() const;
        // 返回纯文本正文
        const std::string& GetPlainText() const;

        // 设置消息编号
        void SetMessageId(std::int64_t messageId);

        // 返回消息编号
        std::int64_t GetMessageId() const;

        // 设置机器人自身的账号编号
        void SetSelfNumber(std::int64_t selfNumber);

        // 返回机器人自身的账号编号
        std::int64_t GetSelfNumber() const;

        // 标记本条消息是否提到了机器人
        void SetSelfMentioned(bool mentioned);

        // 返回本条消息是否提到了机器人
        bool IsSelfMentioned() const;

        // 设置被引用消息的编号，0 表示不是回复
        void SetReplyToMessageId(std::int64_t messageId);

        // 返回被引用消息的编号
        std::int64_t GetReplyToMessageId() const;

        // 记录消息内联文本中是否出现了唤醒词，由判定层填写
        void SetMatchedWakeWord(const std::string& word);

        // 返回命中的唤醒词，空表示未命中
        const std::string& GetMatchedWakeWord() const;

        // 追加一个消息内图片的资源地址
        void AddImageUrl(const std::string& url);

        // 返回消息内全部图片的资源地址
        const std::vector<std::string>& GetImageUrls() const;

        // 标记本条消息含有图片段（即使暂时没解析出可用地址）
        void MarkHasImageContent();

        // 返回本条消息是否含有图片段
        bool HasImageContent() const;

    private:
        // 事件类型
        EventKind m_kind = EventKind::Unknown;

        Message m_message;

        // 消息目标
        MessageTarget m_target;

        // 发送者编号
        std::int64_t m_senderNumber = 0;

        // 发言人显示名
        std::string m_senderName;
        // 纯文本正文
        std::string m_plainText;

        // 带段标记的富文本
        std::string m_richText;

        // 合并转发的 resId
        std::string m_forwardId;

        // 事件时间（unix 秒）
        std::int64_t m_timestamp = 0;

        // 消息编号
        std::int64_t m_messageId = 0;

        // 机器人自身账号编号
        std::int64_t m_selfNumber = 0;

        // 是否提到了机器人
        bool m_selfMentioned = false;

        // 被引用消息编号
        std::int64_t m_replyToMessageId = 0;

        // 命中的唤醒词
        std::string m_matchedWakeWord;

        // 消息内图片的资源地址
        std::vector<std::string> m_imageUrls;

        // 是否含有图片段，与 m_imageUrls 是否为空无关
        bool m_hasImageContent = false;
    };

    // 逐条处理入站事件。实际进入回复流程时，处理器可标记本轮结束后丢弃积压消息。
    using EventHandler = std::function<void(const InboundEvent&, bool& discardQueuedMessages)>;
}

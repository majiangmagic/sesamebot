#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sesame/api/BotTypes.h"

namespace sesame
{
    // OneBot v11 动作请求，封装 action 名、参数与回显标识
    class ActionRequest
    {
    public:
        // 默认构造表示空请求
        ActionRequest() = default;

        // 以动作名与参数 JSON 文本构造请求
        ActionRequest(std::string action, std::string paramsJson);

        // 返回动作名，例如 send_group_msg
        const std::string& GetAction() const;

        // 返回参数 JSON 文本
        const std::string& GetParams() const;

        // 设置回显标识，用于匹配响应
        void SetEcho(const std::string& echo);

        // 返回回显标识
        const std::string& GetEcho() const;

    private:
        // 动作名
        std::string m_action;

        // 参数 JSON 文本
        std::string m_params;

        // 回显标识
        std::string m_echo;
    };

    // OneBot v11 动作响应，保留原始 JSON 以便上层自行解析
    class ActionResponse
    {
    public:
        // 默认构造表示未收到响应
        ActionResponse() = default;

        // 以成功标志、状态码与数据文本构造响应
        ActionResponse(bool succeeded, std::int32_t statusCode, std::string dataJson);

        // 返回是否成功
        bool IsSucceeded() const;

        // 返回状态码，失败时为错误码
        std::int32_t GetStatusCode() const;

        // 返回数据 JSON 文本
        const std::string& GetData() const;

        // 返回失败原因，成功时为空
        const std::string& GetFailureReason() const;

        // 设置失败原因
        void SetFailureReason(const std::string& reason);

    private:
        // 是否成功
        bool m_succeeded = false;

        // 状态码
        std::int32_t m_statusCode = 0;

        // 数据 JSON 文本
        std::string m_data;

        // 失败原因
        std::string m_failureReason;
    };

    // 入站事件类型，按 OneBot v11 的 post_type 归类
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
        Unknown
    };

    // 一条 OneBot 入站事件，保留原始 JSON 与常用字段的副本
    class InboundEvent
    {
    public:
        // 默认构造表示空事件
        InboundEvent() = default;

        // 以类型、原始 JSON 与接收时间构造事件
        InboundEvent(EventKind kind, std::string rawJson);

        // 返回事件类型
        EventKind GetKind() const;

        // 返回原始 JSON 文本
        const std::string& GetRawJson() const;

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

        // 记录合并转发段的 id，用于 get_forward_msg 展开
        void SetForwardId(const std::string& id);

        // 记录事件时间（unix 秒），用于给历史打时间戳
        void SetTimestamp(std::int64_t unixSeconds);

        // 记录通知子类型，例如 group_recall
        void SetNoticeType(const std::string& type);

        // 返回通知子类型，非通知事件为空
        const std::string& GetNoticeType() const;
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

        // 设置机器人自身的账号编号，来自事件的 self_id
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

        // 原始 JSON 文本
        std::string m_rawJson;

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

        // 通知子类型
        std::string m_noticeType;        // 消息编号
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

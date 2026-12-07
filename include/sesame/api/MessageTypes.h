#pragma once

#include <string>
#include <vector>

namespace sesame
{
    // 适配器对消息段使用的通用类型
    enum class SegmentKind
    {
        // 纯文本
        Text,
        // 图片
        Image,
        // 语音
        Record,
        // 视频
        Video,
        // 提及某人
        Mention,
        // 回复引用
        Reply,
        // 表情
        Face,
        // 文件
        File,
        // 未知段类型，保留原始类型名
        Unknown,
        // 提及会话内全体成员
        MentionAll
    };

    // 一个消息段，包含类型与文本表示，复杂媒体只保留引用
    class MessageSegment
    {
    public:
        // 默认构造为未知段
        MessageSegment() = default;

        // 以类型与文本内容构造消息段
        MessageSegment(SegmentKind kind, std::string text);

        // 返回段类型
        SegmentKind GetKind() const;

        // 返回段的文本内容或资源引用
        const std::string& GetText() const;

        // 判断该段是否承载可读文本
        bool IsTextual() const;

    private:
        // 段类型
        SegmentKind m_kind = SegmentKind::Unknown;

        // 段内容，文本类为正文，媒体类为资源标识
        std::string m_text;
    };

    // 一条消息的段序列，承载入站与出站两个方向
    class Message
    {
    public:
        // 追加一个消息段
        void Append(MessageSegment segment);

        // 返回全部消息段
        const std::vector<MessageSegment>& GetSegments() const;

        // 拼接所有文本段的正文
        std::string GetPlainText() const;

        // 判断消息是否为空
        bool IsEmpty() const;

    private:
        // 消息段序列，保持原始顺序
        std::vector<MessageSegment> m_segments;
    };
}

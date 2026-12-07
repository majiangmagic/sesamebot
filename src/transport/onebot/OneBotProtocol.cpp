#include "sesame/transport/onebot/OneBotProtocol.h"

#include <algorithm>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace sesame
{
    // 卡片摘要拼装，供匿名命名空间里的段解析使用
    std::string DescribeCard(const std::string& rawCardData);

    namespace
    {
        // QQ 小黄脸编号到名字的映射，只收常见的那批；
        // 未收录的编号回退成数字，模型看到 [表情:178] 也能理解是表情
        const char* FaceName(const std::string& id)
        {
            static const std::unordered_map<std::string, const char*> table = {
                {"0", "惊讶"}, {"1", "撇嘴"}, {"2", "色"}, {"3", "发呆"},
                {"4", "得意"}, {"5", "流泪"}, {"6", "害羞"}, {"7", "闭嘴"},
                {"8", "睡"}, {"9", "大哭"}, {"10", "尴尬"}, {"11", "发怒"},
                {"12", "调皮"}, {"13", "呲牙"}, {"14", "微笑"}, {"15", "难过"},
                {"16", "酷"}, {"18", "抓狂"}, {"19", "吐"}, {"20", "偷笑"},
                {"21", "可爱"}, {"22", "白眼"}, {"23", "傲慢"}, {"24", "饥饿"},
                {"25", "困"}, {"26", "惊恐"}, {"27", "流汗"}, {"28", "憨笑"},
                {"29", "悠闲"}, {"30", "奋斗"}, {"31", "咒骂"}, {"32", "疑问"},
                {"33", "嘘"}, {"34", "晕"}, {"35", "折磨"}, {"36", "衰"},
                {"37", "骷髅"}, {"38", "敲打"}, {"39", "再见"}, {"41", "发抖"},
                {"42", "爱情"}, {"43", "跳跳"}, {"46", "猪头"}, {"49", "拥抱"},
                {"53", "蛋糕"}, {"56", "刀"}, {"59", "便便"}, {"60", "咖啡"},
                {"63", "玫瑰"}, {"64", "凋谢"}, {"66", "爱心"}, {"67", "心碎"},
                {"74", "太阳"}, {"75", "月亮"}, {"76", "赞"}, {"77", "踩"},
                {"78", "握手"}, {"79", "胜利"}, {"85", "飞吻"}, {"86", "怄火"},
                {"89", "西瓜"}, {"96", "冷汗"}, {"97", "擦汗"}, {"98", "抠鼻"},
                {"99", "鼓掌"}, {"100", "糗大了"}, {"101", "坏笑"}, {"102", "左哼哼"},
                {"103", "右哼哼"}, {"104", "哈欠"}, {"105", "鄙视"}, {"106", "委屈"},
                {"107", "快哭了"}, {"108", "阴险"}, {"109", "左亲亲"}, {"110", "右亲亲"},
                {"111", "吓"}, {"112", "可怜"}, {"116", "示爱"}, {"118", "抱拳"},
                {"119", "勾引"}, {"120", "拳头"}, {"122", "爱你"}, {"123", "NO"},
                {"124", "OK"}, {"178", "斜眼笑"}, {"179", "旺财"}, {"180", "无奈"},
                {"181", "脱单狗"}, {"182", "吐舌"}, {"183", "眯眼笑"}, {"212", "疑问"}
            };

            const auto iterator = table.find(id);
            return iterator == table.end() ? nullptr : iterator->second;
        }

        // 从 JSON 中安全读取整数，缺失或类型不符时返回 0
        std::int64_t ReadInteger(const nlohmann::json& node, const char* key)
        {
            const auto iterator = node.find(key);
            if (iterator == node.end())
            {
                return 0;
            }
            if (iterator->is_number_integer())
            {
                return iterator->get<std::int64_t>();
            }
            if (iterator->is_string())
            {
                try
                {
                    return std::stoll(iterator->get<std::string>());
                }
                catch (...)
                {
                    return 0;
                }
            }
            return 0;
        }

        // 从 JSON 中安全读取字符串，缺失时返回空串
        std::string ReadString(const nlohmann::json& node, const char* key)
        {
            const auto iterator = node.find(key);
            if (iterator == node.end() || !iterator->is_string())
            {
                return std::string();
            }
            return iterator->get<std::string>();
        }

        std::string ReadStringOrInteger(const nlohmann::json& node, const char* key)
        {
            const auto value = node.find(key);
            return value != node.end() && value->is_number_integer()
                ? value->dump() : ReadString(node, key);
        }

        bool IsMediaUrl(const std::string& url)
        {
            return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
        }

        // 从消息段数组提取纯文本、@机器人与引用编号
        void ExtractSegments(const nlohmann::json& segments,
                             std::int64_t selfNumber,
                             InboundEvent& event)
        {
            std::string text;
            std::string rich;

            Message message;
            static const std::unordered_map<std::string, SegmentKind> kinds = {
                {"text", SegmentKind::Text}, {"image", SegmentKind::Image},
                {"face", SegmentKind::Face}, {"record", SegmentKind::Record},
                {"video", SegmentKind::Video}, {"file", SegmentKind::File},
                {"reply", SegmentKind::Reply}
            };

            try
            {
                for (const auto& segment : segments)
                {
                    const std::string type = ReadString(segment, "type");
                    const auto dataIterator = segment.find("data");
                    if (dataIterator == segment.end() || !dataIterator->is_object())
                    {
                        continue;
                    }
                    const nlohmann::json& data = *dataIterator;

                    if (type != "at")
                    {
                        const auto kind = kinds.find(type);
                        message.Append({kind == kinds.end() ? SegmentKind::Unknown : kind->second,
                                        ReadString(data, "text")});
                    }

                    if (type == "text")
                    {
                        const std::string piece = ReadString(data, "text");
                        text += piece;
                        rich += OneBotProtocol::EscapeContextText(piece);
                    }
                    else if (type == "at")
                    {
                        // @全体成员不算提及机器人，只认精确的账号编号
                        const std::string qq = ReadStringOrInteger(data, "qq");
                        if (qq == "all")
                        {
                            message.Append({SegmentKind::MentionAll, {}});
                        }
                        else if (!qq.empty())
                        {
                            message.Append({SegmentKind::Mention, qq});
                        }
                        if (!qq.empty() && qq != "all")
                        {
                            try
                            {
                                if (std::stoll(qq) == selfNumber)
                                {
                                    event.SetSelfMentioned(true);
                                }
                            }
                            catch (...)
                            {
                            }
                            // 富文本里保留被 @ 的号码：模型要靠它判断在叫谁
                            rich += "@" + qq + " ";
                        }
                        else if (qq == "all")
                        {
                            rich += "@全体成员 ";
                        }
                    }
                    else if (type == "reply")
                    {
                        const std::int64_t replyId = ReadInteger(data, "id");
                        if (replyId != 0)
                        {
                            event.SetReplyToMessageId(replyId);
                            rich += "[引用:" + std::to_string(replyId) + "] ";
                        }
                    }
                    else if (type == "image")
                    {
                        // 有图片段就先记下来；协议端推送的事件里可能只有 file 没有 url，
                        // 那种情况下由上层用 get_msg 回查真实地址
                        event.MarkHasImageContent();

                        std::string url = ReadString(data, "url");
                        if (url.empty())
                        {
                            url = ReadString(data, "file");
                        }
                        if (!url.empty())
                        {
                            event.AddImageUrl(url);
                        }

                        // QQ 的 summary 自带方括号（如 "[图片]"、"[动画表情]"），
                        // 直接用它，不要再包一层
                        const std::string summary = ReadString(data, "summary");
                        rich += summary.empty() ? std::string("[图片] ") : (summary + " ");
                        if (IsMediaUrl(url))
                        {
                            rich += url + " ";
                        }
                    }
                    else if (type == "face")
                    {
                        // 小黄脸：只给 id，模型能看懂是表情就够
                        const std::string faceId = ReadStringOrInteger(data, "id");
                        const char* faceName = FaceName(faceId);
                        rich += faceName != nullptr ? ("[表情:" + std::string(faceName) + "] ")
                                                    : ("[表情:" + faceId + "] ");
                    }
                    else if (type == "mface")
                    {
                        const std::string summary = ReadString(data, "summary");
                        rich += summary.empty() ? std::string("[动画表情] ") : (summary + " ");
                        auto url = ReadString(data, "url");
                        if (url.empty())
                        {
                            url = ReadString(data, "file");
                        }
                        if (IsMediaUrl(url))
                        {
                            rich += url + " ";
                            event.MarkHasImageContent();
                            event.AddImageUrl(url);
                        }
                    }
                    else if (type == "json")
                    {
                        // 卡片：prompt 是 QQ 自己渲染的摘要，meta 里再补标题/描述/链接
                        rich += "[卡片]" +
                            OneBotProtocol::EscapeContextText(DescribeCard(ReadString(data, "data"))) + " ";
                    }
                    else if (type == "xml")
                    {
                        rich += "[链接卡片] ";
                    }
                    else if (type == "forward")
                    {
                        const std::string forwardId = ReadStringOrInteger(data, "id");
                        if (!forwardId.empty())
                        {
                            event.SetForwardId(forwardId);
                            rich += "[聊天记录:" + forwardId + "] ";
                        }
                        else
                        {
                            rich += "[聊天记录] ";
                        }
                    }
                    else if (type == "record")
                    {
                        // 语音：有时带 url，有时只有 file；给模型能拿到的那个
                        std::string recordUrl = ReadString(data, "url");
                        if (recordUrl.empty())
                        {
                            const auto file = ReadString(data, "file");
                            recordUrl = file.empty() || IsMediaUrl(file) ? file : "file=" + file;
                        }
                        const std::string seconds = ReadStringOrInteger(data, "duration");
                        rich += "[语音";
                        if (!seconds.empty() && seconds != "0")
                        {
                            rich += " " + seconds + "\"";
                        }
                        rich += "] ";
                        if (!recordUrl.empty())
                        {
                            rich += recordUrl + " ";
                        }
                    }
                    else if (type == "video")
                    {
                        std::string videoUrl = ReadString(data, "url");
                        if (videoUrl.empty())
                        {
                            videoUrl = ReadString(data, "file");
                        }
                        const std::string seconds = ReadStringOrInteger(data, "duration");
                        rich += "[视频";
                        if (!seconds.empty() && seconds != "0")
                        {
                            rich += " " + seconds + "\"";
                        }
                        rich += "] ";
                        if (!videoUrl.empty())
                        {
                            rich += videoUrl + " ";
                        }
                    }
                    else if (type == "file")
                    {
                        // 文件只有 file_id，模型要用 get_file 换下载地址
                        const std::string fileName = ReadString(data, "name");
                        const std::string fileId = ReadString(data, "file_id");
                        const auto fileSize = ReadInteger(data, "file_size");

                        rich += "[文件";
                        if (!fileName.empty())
                        {
                            rich += ": " + fileName;
                        }
                        if (fileSize > 0)
                        {
                            rich += fileSize >= 1024 && fileSize % 1024 == 0
                                ? " " + std::to_string(fileSize / 1024) + "KB"
                                : " " + std::to_string(fileSize) + "B";
                        }
                        rich += "] ";
                        if (!fileId.empty())
                        {
                            rich += "file_id=" + fileId + " ";
                        }
                    }
                    else if (type == "markdown")
                    {
                        rich += OneBotProtocol::EscapeContextText(ReadString(data, "content"));
                    }
                    else if (!type.empty())
                    {
                        // 未知段：保留类型名，避免整条消息被静默丢弃
                        rich += "[" + type + "] ";
                    }
                }
            }
            catch (...)
            {
                return;
            }

            event.SetMessage(std::move(message));
            event.SetPlainText(text);
            event.SetRichText(rich);
        }
    }

    // 从卡片的 data 字段里拼出一句话摘要：prompt 优先，meta 里补标题、描述与链接
    std::string DescribeCard(const std::string& rawCardData)
    {
        if (rawCardData.empty())
        {
            return std::string();
        }

        try
        {
            const nlohmann::json card = nlohmann::json::parse(rawCardData);

            std::string prompt = card.value("prompt", std::string());
            if (prompt.empty())
            {
                prompt = card.value("desc", std::string());
            }

            // meta 下的第一个对象就是卡片类型（news / music / map …）
            std::string title;
            std::string description;
            std::string jumpUrl;
            const auto metaIterator = card.find("meta");
            if (metaIterator != card.end() && metaIterator->is_object() &&
                !metaIterator->empty())
            {
                const nlohmann::json& detail = metaIterator->begin().value();
                if (detail.is_object())
                {
                    title = detail.value("title", std::string());
                    description = detail.value("desc", std::string());
                    jumpUrl = detail.value("jumpUrl", std::string());
                }
            }

            std::string summary;
            const auto append = [&summary](const std::string& piece) {
                if (piece.empty())
                {
                    return;
                }
                if (!summary.empty())
                {
                    summary += "｜";
                }
                summary += piece;
            };

            // 标题和 prompt 常常重复，去重后只留一个
            append(prompt);
            if (!title.empty() && title != prompt)
            {
                append(title);
            }
            append(description);
            append(jumpUrl);

            if (summary.size() > 200)
            {
                summary = summary.substr(0, 200) + "…";
            }
            return summary;
        }
        catch (...)
        {
            return std::string("[卡片内容无法解析]");
        }
    }

    bool OneBotProtocol::IsActionResponse(const std::string& text)
    {
        try
        {
            const nlohmann::json node = nlohmann::json::parse(text);
            return node.contains("echo") && !node.contains("post_type");
        }
        catch (...)
        {
            return false;
        }
    }

    bool OneBotProtocol::ParseActionResponse(const std::string& text,
                                             std::string& echo,
                                             ActionResponse& response)
    {
        nlohmann::json node;
        try
        {
            node = nlohmann::json::parse(text);
        }
        catch (...)
        {
            return false;
        }

        echo = ReadString(node, "echo");
        if (echo.empty())
        {
            return false;
        }

        const std::string status = ReadString(node, "status");
        const std::int64_t retcode = ReadInteger(node, "retcode");
        const bool succeeded = (status == "ok" || status == "async") && retcode == 0;

        std::string dataText;
        const auto dataIterator = node.find("data");
        if (dataIterator != node.end())
        {
            dataText = dataIterator->dump();
        }

        response = ActionResponse(succeeded, static_cast<std::int32_t>(retcode), dataText);
        if (!succeeded)
        {
            std::string message = ReadString(node, "wording");
            if (message.empty())
            {
                message = ReadString(node, "message");
            }
            response.SetFailureReason(message.empty() ? ("retcode " + std::to_string(retcode))
                                                      : message);
        }

        return true;
    }

    InboundEvent OneBotProtocol::ParseEvent(const std::string& text)
    {
        nlohmann::json node;
        try
        {
            node = nlohmann::json::parse(text);
        }
        catch (...)
        {
            return InboundEvent();
        }

        const std::string postType = ReadString(node, "post_type");

        if (postType == "notice")
        {
            // 撤回事件要解析出群号、被撤回的消息编号和操作人，
            // 否则没法把原文从缓存里找回来
            const std::string noticeType = ReadString(node, "notice_type");
            const bool isRecall = noticeType == "group_recall" || noticeType == "friend_recall";
            InboundEvent notice(isRecall ? EventKind::Recall : EventKind::Notice);
            try
            {

                notice.SetMessageId(ReadInteger(node, "message_id"));
                notice.SetTimestamp(ReadInteger(node, "time"));

                const std::int64_t groupId = ReadInteger(node, "group_id");
                if (groupId != 0)
                {
                    notice.SetTarget(MessageTarget(TargetKind::Group, groupId));
                }
                else
                {
                    notice.SetTarget(
                        MessageTarget(TargetKind::Private, ReadInteger(node, "user_id")));
                }

                // 撤回别人消息时 operator_id 才有意义，自己撤回时等于 user_id
                const std::int64_t operatorId = ReadInteger(node, "operator_id");
                notice.SetSenderNumber(operatorId != 0 ? operatorId
                                                       : ReadInteger(node, "user_id"));
                notice.SetSelfNumber(ReadInteger(node, "self_id"));
            }
            catch (...)
            {
            }
            return notice;
        }
        if (postType == "request")
        {
            return InboundEvent(EventKind::Request);
        }
        if (postType == "meta_event")
        {
            return InboundEvent(EventKind::Meta);
        }
        if (postType != "message")
        {
            return InboundEvent(EventKind::Unknown);
        }

        const std::string messageType = ReadString(node, "message_type");
        InboundEvent event(EventKind::Message);

        // self_id 是机器人在协议端上的账号，用于识别 @ 与引用目标
        const std::int64_t selfNumber = ReadInteger(node, "self_id");
        event.SetSelfNumber(selfNumber);

        if (messageType == "group")
        {
            event.SetTarget(MessageTarget(TargetKind::Group, ReadInteger(node, "group_id")));
        }
        else
        {
            event.SetTarget(MessageTarget(TargetKind::Private, ReadInteger(node, "user_id")));
        }

        const auto senderIterator = node.find("sender");
        if (senderIterator != node.end() && senderIterator->is_object())
        {
            event.SetSenderNumber(ReadInteger(*senderIterator, "user_id"));

            // 群名片优先，其次昵称；都为空时历史里会退回用 QQ 号
            std::string displayName = ReadString(*senderIterator, "card");
            if (displayName.empty())
            {
                displayName = ReadString(*senderIterator, "nickname");
            }
            if (!displayName.empty())
            {
                event.SetSenderName(displayName);
            }
        }
        else
        {
            event.SetSenderNumber(ReadInteger(node, "user_id"));
        }

        event.SetMessageId(ReadInteger(node, "message_id"));
        event.SetTimestamp(ReadInteger(node, "time"));

        const auto messageIterator = node.find("message");
        if (messageIterator != node.end())
        {
            if (messageIterator->is_array())
            {
                ExtractSegments(*messageIterator, selfNumber, event);
            }
            else if (messageIterator->is_string())
            {
                event.SetPlainText(messageIterator->get<std::string>());
                event.SetRichText(EscapeContextText(event.GetPlainText()));
            }
        }

        return event;
    }

    InboundEvent OneBotProtocol::ParseEventFromMessageArray(
        const std::string& messageArrayJson)
    {
        InboundEvent event;
        const auto segments = nlohmann::json::parse(messageArrayJson, nullptr, false);
        if (segments.is_array())
        {
            ExtractSegments(segments, 0, event);
        }
        return event;
    }
    std::optional<ContextForward> OneBotProtocol::ParseForwardMessages(
        const std::string& dataJson, std::size_t maxEntries)
    {
        const auto node = nlohmann::json::parse(dataJson, nullptr, false);
        const auto list = node.is_array() ? &node :
            (node.contains("messages") && node.at("messages").is_array()
                ? &node.at("messages") : nullptr);
        if (list == nullptr)
        {
            return std::nullopt;
        }

        ContextForward forward;
        forward.total = list->size();
        const auto count = std::min(forward.total, maxEntries);
        forward.messages.resize(count);
        for (std::size_t index = 0; index < count; ++index)
        {
            const auto& entry = (*list)[index];
            if (!entry.is_object())
            {
                continue;
            }

            const auto sender = entry.find("sender");
            auto number = sender != entry.end() ? ReadInteger(*sender, "user_id") : 0;
            if (number == 0)
            {
                number = ReadInteger(entry, "user_id");
            }

            const auto message = entry.find("message");
            std::string body = message != entry.end() && message->is_array()
                ? ParseEventFromMessageArray(message->dump()).GetRichText()
                : EscapeContextText(ReadString(entry, "message"));
            if (body.empty())
            {
                body = EscapeContextText(ReadString(entry, "content"));
            }
            forward.messages[index] = ContextQuote{number, std::move(body)};
        }
        return forward;
    }

    std::string OneBotProtocol::EscapeContextText(std::string text)
    {
        for (const std::string marker : {"[引用:", "[聊天记录:"})
        {
            auto position = text.find(marker);
            while (position != std::string::npos)
            {
                text.insert(position + 1, 1, '\x1e');
                position = text.find(marker, position + 2);
            }
        }
        return text;
    }
}

#pragma once

#include <string>

namespace sesame
{
    // 语义门看到的一条待判定消息
    class GateMessage
    {
    public:
        // 机器人上一句话，可为空
        std::string botLastMessage;

        // 待判定的文本内容，纯图片消息时为空
        std::string text;

        // 是否包含图片；纯图片消息文本为空但依然要判定
        bool containsImage = false;

        // 图片数量，用于让判定区分"一张图"与"一堆图"
        std::size_t imageCount = 0;
    };

    // 语义门的判定结果
    class SemanticVerdict
    {
    public:
        // 是否认为用户在跟机器人说话
        bool addressedToBot = false;

        // 判定是否成功执行，失败时按保守策略处理
        bool evaluated = false;

        // 失败原因，成功时为空
        std::string failureReason;
    };

    // 语义门接口：在唤醒条件模糊时，用一个独立判定决定是否真的响应
    class ISemanticGate
    {
    public:
        // 虚析构，保证通过接口释放安全
        virtual ~ISemanticGate() = default;

        // 判断这条消息是否指向机器人
        virtual SemanticVerdict Judge(const GateMessage& message) = 0;
    };
}

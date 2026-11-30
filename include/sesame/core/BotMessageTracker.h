#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_set>

namespace sesame
{
    // 记录机器人最近发出的消息编号，用于识别「回复机器人」的唤醒条件
    class BotMessageTracker
    {
    public:
        // 以保留条数上限构造追踪器
        explicit BotMessageTracker(std::size_t capacity = 300);

        // 记录一条机器人发出的消息编号
        void Record(std::int64_t messageId);

        // 判断某条消息是否是机器人发出的
        bool WasSentByBot(std::int64_t messageId) const;

        // 返回当前保留的编号数量
        std::size_t GetCount() const;

        // 清空全部记录
        void Clear();

    private:
        // 保留条数上限
        std::size_t m_capacity;

        // 按插入顺序保存的编号，用于淘汰最旧记录
        std::deque<std::int64_t> m_order;

        // 编号集合，用于常数时间查询
        std::unordered_set<std::int64_t> m_ids;

        // 保护内部容器的互斥量
        mutable std::mutex m_mutex;
    };
}

#pragma once

#include <algorithm>
#include <cstddef>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

namespace sesame
{
    // 按消息标识缓存最近查询或收到的文本。
    // 固定容量，超出后淘汰最旧的，内存占用可预期。
    template <typename MessageId>
    class RecentMessageCache
    {
    public:
        // 记下一条消息的富文本
        void Remember(const MessageId& messageId, const std::string& richText)
        {
            if (messageId == MessageId{} || richText.empty())
            {
                return;
            }

            std::lock_guard<std::mutex> guard(m_mutex);

            const auto existing = std::find(m_order.begin(), m_order.end(), messageId);
            if (existing != m_order.end())
            {
                m_order.erase(existing);
            }
            m_order.push_front(messageId);
            m_texts[messageId] = richText;

            while (m_order.size() > kCapacity)
            {
                const MessageId oldest = m_order.back();
                m_order.pop_back();
                m_texts.erase(oldest);
            }
        }

        // 查询一条消息的富文本，没有则返回空
        std::string Fetch(const MessageId& messageId) const
        {
            std::lock_guard<std::mutex> guard(m_mutex);

            const auto iterator = m_texts.find(messageId);
            return iterator == m_texts.end() ? std::string() : iterator->second;
        }

    private:
        // 缓存容量
        static constexpr std::size_t kCapacity = 200;

        // 保护两张表的互斥量
        mutable std::mutex m_mutex;

        // 访问顺序，队头最新
        std::list<MessageId> m_order;

        // 消息编号到富文本
        std::unordered_map<MessageId, std::string> m_texts;
    };
}

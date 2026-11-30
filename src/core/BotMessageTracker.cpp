#include "sesame/core/BotMessageTracker.h"

namespace sesame
{
    BotMessageTracker::BotMessageTracker(std::size_t capacity)
        : m_capacity(capacity == 0 ? 1 : capacity)
    {
    }

    void BotMessageTracker::Record(std::int64_t messageId)
    {
        if (messageId == 0)
        {
            return;
        }

        std::lock_guard<std::mutex> guard(m_mutex);

        // 重复编号不重复记录，避免集合与队列不一致
        if (m_ids.find(messageId) != m_ids.end())
        {
            return;
        }

        m_ids.insert(messageId);
        m_order.push_back(messageId);

        while (m_order.size() > m_capacity)
        {
            const std::int64_t oldest = m_order.front();
            m_order.pop_front();
            m_ids.erase(oldest);
        }
    }

    bool BotMessageTracker::WasSentByBot(std::int64_t messageId) const
    {
        if (messageId == 0)
        {
            return false;
        }

        std::lock_guard<std::mutex> guard(m_mutex);
        return m_ids.find(messageId) != m_ids.end();
    }

    std::size_t BotMessageTracker::GetCount() const
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        return m_ids.size();
    }

    void BotMessageTracker::Clear()
    {
        std::lock_guard<std::mutex> guard(m_mutex);
        m_order.clear();
        m_ids.clear();
    }
}

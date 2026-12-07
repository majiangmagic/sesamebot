#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>

#include "InboundEventQueue.h"

namespace
{
    int g_failures = 0;

    void Check(bool condition, const char* label)
    {
        std::printf("%s: %s\n", condition ? "PASS" : "FAIL", label);
        if (!condition)
        {
            ++g_failures;
        }
    }

    sesame::InboundEvent MakeGroupEvent(std::int64_t group, std::int64_t messageId)
    {
        sesame::InboundEvent event(sesame::EventKind::Message);
        event.SetTarget(sesame::MessageTarget(sesame::TargetKind::Group, group));
        event.SetMessageId(messageId);
        return event;
    }
}

int main()
{
    sesame::InboundEventQueue queue(4, nullptr);
    std::mutex mutex;
    std::condition_variable condition;
    bool releaseHandlers = false;
    std::size_t activeFirstGroup = 0;
    std::size_t maxActiveFirstGroup = 0;
    std::size_t activeSecondGroup = 0;
    std::size_t processed = 0;

    queue.Start([&](const sesame::InboundEvent& event) {
        std::unique_lock<std::mutex> lock(mutex);
        const bool firstGroup = event.GetTarget().GetNumber() == 100;
        if (firstGroup)
        {
            ++activeFirstGroup;
            if (activeFirstGroup > maxActiveFirstGroup)
            {
                maxActiveFirstGroup = activeFirstGroup;
            }
        }
        else
        {
            ++activeSecondGroup;
        }
        condition.notify_all();
        condition.wait(lock, [&]() { return releaseHandlers; });
        if (firstGroup)
        {
            --activeFirstGroup;
        }
        else
        {
            --activeSecondGroup;
        }
        ++processed;
        condition.notify_all();
    });

    for (std::int64_t messageId = 1; messageId <= 5; ++messageId)
    {
        queue.Enqueue(MakeGroupEvent(100, messageId));
    }

    bool firstGroupReady = false;
    {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait_for(lock, std::chrono::seconds(3), [&]() {
            return activeFirstGroup == 4;
        });
        firstGroupReady = activeFirstGroup == 4;
    }
    Check(firstGroupReady, "one group starts four concurrent handlers");

    queue.Enqueue(MakeGroupEvent(200, 6));
    {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait_for(lock, std::chrono::seconds(3), [&]() {
            return activeSecondGroup == 1;
        });
        Check(activeSecondGroup == 1, "another group gets an independent worker");
        releaseHandlers = true;
    }
    condition.notify_all();

    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool drained = condition.wait_for(lock, std::chrono::seconds(3), [&]() {
            return processed == 6;
        });
        Check(drained, "queued messages are processed after a worker frees up");
    }

    queue.Stop();
    Check(maxActiveFirstGroup == 4, "a group never exceeds its configured limit");
    return g_failures == 0 ? 0 : 1;
}

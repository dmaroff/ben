#include "event_queue.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace
{

using ben::shell::PopStatus;
using ben::shell::Queue;
using namespace std::chrono_literals;

TEST(Queue, KeepsOrder)
{
    Queue<int> queue(4);
    EXPECT_TRUE(queue.push(1));
    EXPECT_TRUE(queue.push(2));
    int value = 0;
    EXPECT_EQ(queue.pop(value), PopStatus::Value);
    EXPECT_EQ(value, 1);
    EXPECT_EQ(queue.pop(value), PopStatus::Value);
    EXPECT_EQ(value, 2);
}

TEST(Queue, APopWithADeadlineTimesOut)
{
    Queue<int> queue(4);
    int value = 0;
    EXPECT_EQ(queue.pop(value, std::chrono::steady_clock::now() + 20ms), PopStatus::TimedOut);
    EXPECT_EQ(queue.pop(value, std::chrono::steady_clock::now() - 1s), PopStatus::TimedOut);
}

TEST(Queue, AFullQueueHoldsTheProducerBack)
{
    Queue<int> queue(1);
    ASSERT_TRUE(queue.push(1));
    std::atomic<bool> pushed = false;
    std::jthread producer(
        [&]
        {
            queue.push(2);
            pushed = true;
        });
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(pushed) << "the queue holds one value";
    int value = 0;
    ASSERT_EQ(queue.pop(value), PopStatus::Value);
    producer.join();
    EXPECT_TRUE(pushed);
}

TEST(Queue, ClosingReleasesAWaitingProducerAndRefusesMore)
{
    Queue<int> queue(1);
    ASSERT_TRUE(queue.push(1));
    std::atomic<int> result = -1;
    std::jthread producer(
        [&]
        {
            result = queue.push(2) ? 1 : 0;
        });
    std::this_thread::sleep_for(50ms);
    queue.close();
    producer.join();
    EXPECT_EQ(result, 0);
    EXPECT_FALSE(queue.push(3));
}

TEST(Queue, AfterClosingTheQueuedValuesAreStillTaken)
{
    Queue<int> queue(4);
    queue.push(1);
    queue.close();
    int value = 0;
    EXPECT_EQ(queue.pop(value), PopStatus::Value);
    EXPECT_EQ(value, 1);
    EXPECT_EQ(queue.pop(value), PopStatus::Closed);
    EXPECT_EQ(queue.pop(value, std::chrono::steady_clock::now() + 1s), PopStatus::Closed);
}

TEST(Queue, ClosingReleasesAWaitingConsumer)
{
    Queue<int> queue(std::nullopt);
    std::atomic<bool> closed = false;
    std::jthread consumer(
        [&]
        {
            int value = 0;
            closed = queue.pop(value) == PopStatus::Closed;
        });
    std::this_thread::sleep_for(50ms);
    queue.close();
    consumer.join();
    EXPECT_TRUE(closed);
}

TEST(Queue, WithoutACapacityPushNeverWaits)
{
    Queue<int> queue(std::nullopt);
    for (int index = 0; index < 10000; ++index)
    {
        ASSERT_TRUE(queue.push(index));
    }
}

} // namespace

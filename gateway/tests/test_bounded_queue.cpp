#include <gtest/gtest.h>

#include <thread>

#include "bounded_queue.hpp"

using homemind::gateway::BoundedQueue;
using namespace std::chrono_literals;

TEST(BoundedQueue, DropsOldestWhenFull) {
    BoundedQueue<int> q(3);

    EXPECT_TRUE(q.push(1));
    EXPECT_TRUE(q.push(2));
    EXPECT_TRUE(q.push(3));
    EXPECT_FALSE(q.push(4));

    std::vector<int> out;

    EXPECT_EQ(q.drain(out, 10, 1ms), 3u);
    EXPECT_EQ(out, (std::vector<int>{2, 3, 4}));
}

TEST(BoundedQueue, DrainReturnsEarlyWhenBatchIsFull) {
    BoundedQueue<int> q(100);
    std::thread producer([&] {
        for (int i = 0; i < 10; ++i) {
            q.push(i);
        }
    });

    producer.join();

    std::vector<int> out;
    const auto t0 = std::chrono::steady_clock::now();

    EXPECT_EQ(q.drain(out, 5, 5s), 5u);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
    EXPECT_EQ(q.size(), 5u);
}

TEST(BoundedQueue, RequeuedItemsComeBackFirstInOrder) {
    BoundedQueue<int> q(10);

    q.push(3);

    std::vector<int> failed = {1, 2};

    q.requeue_front(failed);

    std::vector<int> out;

    q.drain(out, 10, 1ms);
    EXPECT_EQ(out, (std::vector<int>{1, 2, 3}));
}

#include "Queue.hpp"

#include <cstdio>
#include <future>
#include <thread>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
    return 1; \
} } while (0)

struct Item {
    std::atomic<int> &live;
    explicit Item(std::atomic<int> &count) : live(count) { ++live; }
    ~Item() { --live; }
};

int main()
{
    std::atomic<int> live{0};
    {
        WorkQueue<std::unique_ptr<Item>> queue;
        auto first = std::make_unique<Item>(live);
        auto *address = first.get();
        CHECK(queue.add(std::move(first)));
        auto item = queue.remove();
        CHECK(item.get() == address);
        item.reset();
        CHECK(!queue.tryRemove());
        CHECK(queue.add(std::make_unique<Item>(live)));
        queue.clear();
        CHECK(live == 0);
        CHECK(queue.add(std::make_unique<Item>(live)));
        queue.stop();
        CHECK(live == 0);
        CHECK(!queue.add(std::make_unique<Item>(live)));
        CHECK(live == 0);
        CHECK(!queue.remove());
        queue.stop();
    }
    // A stopped queue wakes an empty consumer, including stop-before-wait.
    for (int i = 0; i < 100; ++i) {
        WorkQueue<std::unique_ptr<Item>> queue;
        auto consumer = std::async(std::launch::async, [&] { return queue.remove(); });
        queue.stop();
        CHECK(!consumer.get());
    }
    // Concurrent producers cannot leave owned items behind after cancellation.
    for (int i = 0; i < 100; ++i) {
        WorkQueue<std::unique_ptr<Item>> queue;
        std::thread producer([&] {
            for (int j = 0; j < 100; ++j)
                queue.add(std::make_unique<Item>(live));
        });
        queue.stop();
        producer.join();
        CHECK(queue.size() == 0);
        CHECK(live == 0);
    }
    {
        WorkQueue<std::unique_ptr<Item>> queue;
        queue.add(std::make_unique<Item>(live));
    }
    CHECK(live == 0);
    return 0;
}

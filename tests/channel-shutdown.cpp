#include "Channel.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>

namespace {
std::mutex receive_mutex;
std::condition_variable receive_condition;
bool receiving = false;
int disconnects = 0;
int sendMode = 0;
int sentTotal = 0;
bool connected = false;
bool receiveError = false;
bool errored = false;

struct Delegate : portal::Channel::Delegate {
    void channelDidReceiveData(std::vector<char>) override {}
    void channelDidStop() override {}
    void channelDidChangeState(portal::Channel::State state) override {
        std::lock_guard<std::mutex> lock(receive_mutex);
        if (state == portal::Channel::State::Connected) connected = true;
        if (state == portal::Channel::State::Errored) errored = true;
        receive_condition.notify_all();
    }
};
}

// Exercise the real channel worker with a simulated USB receive operation.
extern "C" int usbmuxd_recv_timeout(int, char *, uint32_t, uint32_t *received,
                                    unsigned int)
{
    if (receiveError) { *received = 0; return -ECONNRESET; }
    {
        std::lock_guard<std::mutex> lock(receive_mutex);
        receiving = true;
    }
    receive_condition.notify_one();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    *received = 0;
    return 0;
}

extern "C" int usbmuxd_disconnect(int)
{
    ++disconnects;
    return 0;
}

extern "C" int usbmuxd_send(int, const char *, uint32_t count, uint32_t *sent)
{
    if (sendMode == 1) return -EIO;
    if (sendMode == 2) { *sent = 0; return 0; }
    *sent = count > 2 ? 2 : count;
    sentTotal += *sent;
    return 0;
}

int main()
{
    for (int i = 0; i < 100; ++i) {
        receiving = false;
        connected = false;
        portal::Channel channel(1234, 42);
        auto delegate = std::make_shared<Delegate>();
        channel.setDelegate(delegate);
        if (!channel.start() || channel.start()) return 1;
        {
            std::unique_lock<std::mutex> lock(receive_mutex);
            if (!receive_condition.wait_for(lock, std::chrono::seconds(2),
                                            [] { return receiving && connected; })) {
                std::fprintf(stderr, "Channel worker did not enter receive\n");
                return 1;
            }
        }
        sentTotal = 0;
        sendMode = 0;
        if (!channel.send({'a','b','c','d','e'}) || sentTotal != 5) return 1;
        if (!channel.send({})) return 1;
        sendMode = 1;
        if (channel.send({'a'})) return 1;
        sendMode = 2;
        if (channel.send({'a'})) return 1;
        channel.close();
        if (channel.send({'a'})) return 1;
        channel.close();
        if (disconnects != i + 1) {
            std::fprintf(stderr, "Channel socket was not closed exactly once\n");
            return 1;
        }
    }
    // An error on the very first read must safely close from the receiver,
    // even if the new thread runs before start() returns to its caller.
    receiveError = true;
    for (int i = 0; i < 20; ++i) {
        errored = false;
        portal::Channel channel(1234, 42);
        auto delegate = std::make_shared<Delegate>();
        channel.setDelegate(delegate);
        if (!channel.start()) return 1;
        {
            std::unique_lock<std::mutex> lock(receive_mutex);
            if (!receive_condition.wait_for(lock, std::chrono::seconds(2), [] { return errored; }))
                return 1;
        }
        channel.close();
        if (disconnects != 101 + i) return 1;
    }
    return 0;
}

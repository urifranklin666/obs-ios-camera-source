#include "DeviceApplicationConnectionController.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>

namespace {
std::atomic<int> connects{0};
std::atomic<int> closes{0};
std::atomic<int> reads{0};
std::mutex mutex;
std::condition_variable condition;
int resets = 0;
int packets = 0;
}

extern "C" int usbmuxd_connect(uint32_t, unsigned short)
{
    reads = 0;
    return ++connects;
}

extern "C" int usbmuxd_disconnect(int) { ++closes; return 0; }
extern "C" int usbmuxd_send(int, const char *, uint32_t length, uint32_t *sent)
{
    *sent = length;
    return 0;
}

extern "C" int usbmuxd_recv_timeout(int socket, char *data, uint32_t,
                                    uint32_t *received, unsigned int)
{
    if (reads++ == 0) {
        // A corrupt length on the first connection; a valid frame after retry.
        const unsigned char header[] = {0,0,0,1, 0,0,0,101, 0,0,0,7, 0,0,0,1, 42};
        memcpy(data, header, sizeof(header));
        if (socket == 1) memset(data + 12, 0xff, 4);
        *received = sizeof(header);
        return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    *received = 0;
    return -ETIMEDOUT;
}

int main()
{
    usbmuxd_device_info_t info{};
    info.handle = 1;
    std::strcpy(info.udid, "simulated-device");
    auto device = std::make_shared<portal::Device>(info);
    auto connection = std::make_shared<portal::DeviceConnection>(device, 2345);
    auto controller = std::make_shared<DeviceApplicationConnectionController>(connection);
    controller->setStreamResetCallback([] {
        std::lock_guard<std::mutex> lock(mutex);
        ++resets;
        condition.notify_all();
    });
    controller->setPacketCallback([](auto packet) {
        std::lock_guard<std::mutex> lock(mutex);
        if (packet.type == 101 && packet.tag == 7 && packet.data == std::vector<char>{42})
            ++packets;
        condition.notify_all();
    });
    controller->start();
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (!condition.wait_for(lock, std::chrono::seconds(5), [] { return packets == 1; })) {
            std::fprintf(stderr, "Stream did not recover from malformed framing\n");
            return 1;
        }
        if (resets < 2) {
            std::fprintf(stderr, "Reconnect did not reset decoder state\n");
            return 1;
        }
    }
    controller->disconnect();
    if (connects != 2 || closes != 2) {
        std::fprintf(stderr, "Expected two connections and two closed sockets\n");
        return 1;
    }
    // A disconnected controller can be started again without replacing a live
    // thread or leaving the old parser failure latched.
    controller->start();
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (!condition.wait_for(lock, std::chrono::seconds(5), [] { return packets == 2; }))
            return 1;
    }
    controller->setPacketCallback(nullptr);
    controller->setStreamResetCallback(nullptr);
    controller.reset();
    if (connects != 3 || closes != 3) return 1;
    return 0;
}

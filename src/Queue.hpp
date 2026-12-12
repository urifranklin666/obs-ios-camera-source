/*
 obs-ios-camera-source
 Copyright (C) 2018 Will Townsend <will@townsend.io>
 
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.
 
 You should have received a copy of the GNU General Public License along
 with this program. If not, see <https://www.gnu.org/licenses/>
 */

#ifndef WorkQueue_hpp
#define WorkQueue_hpp

#include <list>
#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>
#include <mutex>
#include <condition_variable>
#include <vector>

class PacketItem
{
    std::vector<char> mPacket;
    int mType;
    int mTag;
public:
    uint64_t arrival_ns = 0;
    uint64_t generation = 0;

    PacketItem(std::vector<char> packet, int type, int tag): mPacket(std::move(packet)), mType(type), mTag(tag) { }
    
    const std::vector<char> &getPacket() const {
        return mPacket;
    }

    std::vector<char> &getMutablePacket() { return mPacket; }
    
    int getType() {
        return mType;
    }
    
    int getTag() {
        return mTag;
    }

    size_t size() const { return mPacket.size(); }
};

// Items own their resources (for example, std::unique_ptr<PacketItem>).
// stop() cancels pending work and permanently rejects new work.
template <typename T> class WorkQueue
{
    struct Entry {
        T item;
        size_t bytes;
        uint64_t timestamp;
    };
    std::list<Entry> m_queue;
    size_t mBytes = 0;
    const size_t mMaxItems;
    const size_t mMaxBytes;
    std::mutex mMutex;
    std::condition_variable mConditionVariable;
    bool m_shouldStop = false;

public:
    struct Snapshot { size_t count, bytes; uint64_t oldest_ns; };

    explicit WorkQueue(size_t maxItems = 0, size_t maxBytes = 0)
        : mMaxItems(maxItems), mMaxBytes(maxBytes) {}

    bool add(T item, size_t bytes = 0, uint64_t timestamp = 0) {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (m_shouldStop || (mMaxItems && m_queue.size() >= mMaxItems) ||
                (mMaxBytes && (bytes > mMaxBytes || mBytes > mMaxBytes - bytes)))
                return false;
            m_queue.push_back({std::move(item), bytes, timestamp});
            mBytes += bytes;
        }
        mConditionVariable.notify_one();
        return true;
    }

    T remove() {
        std::unique_lock<std::mutex> lock(mMutex);
        mConditionVariable.wait(lock, [&] { return m_shouldStop || !m_queue.empty(); });
        if (m_queue.empty())
            return T{};
        T item = std::move(m_queue.front().item);
        mBytes -= m_queue.front().bytes;
        m_queue.pop_front();
        return item;
    }

    // Unlike remove(), this never waits when another consumer emptied the queue.
    T tryRemove() {
        std::lock_guard<std::mutex> lock(mMutex);
        if (m_queue.empty())
            return T{};
        T item = std::move(m_queue.front().item);
        mBytes -= m_queue.front().bytes;
        m_queue.pop_front();
        return item;
    }

    int size() {
        std::lock_guard<std::mutex> lock(mMutex);
        return static_cast<int>(m_queue.size());
    }

    Snapshot snapshot() {
        std::lock_guard<std::mutex> lock(mMutex);
        return {m_queue.size(), mBytes, m_queue.empty() ? 0 : m_queue.front().timestamp};
    }

    size_t clear() {
        std::list<Entry> discarded;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            discarded.swap(m_queue);
            mBytes = 0;
        }
        return discarded.size();
    }

    void stop() {
        std::list<Entry> discarded;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            m_shouldStop = true;
            discarded.swap(m_queue);
            mBytes = 0;
        }
        mConditionVariable.notify_all();
    }
};

// Serializes producers and assigns a new stream generation whenever data is
// discarded. Consumers can reject stale packets and reset their decoder once.
class PacketQueue
{
    WorkQueue<std::unique_ptr<PacketItem>> queue;
    std::mutex ingress;
    const size_t maxBytes;
    const size_t maxItemsLimit;
    bool stopped = false;
    std::atomic<uint64_t> currentGeneration{0};
    std::atomic<uint64_t> dropped{0};

public:
    explicit PacketQueue(size_t maxItems = 128, size_t byteLimit = 32 * 1024 * 1024)
        : queue(maxItems, byteLimit), maxBytes(byteLimit), maxItemsLimit(maxItems) {}

    bool add(std::vector<char> data, int type, int tag, uint64_t arrival) {
        std::lock_guard<std::mutex> lock(ingress);
        if (stopped)
            return false;
        const size_t bytes = data.size();
        auto item = std::make_unique<PacketItem>(std::move(data), type, tag);
        item->arrival_ns = arrival;
        item->generation = currentGeneration.load();
        // Discard a full backlog as one discontinuity, keeping the newest packet.
        const auto snapshot = queue.snapshot();
        if (bytes > maxBytes || snapshot.bytes > maxBytes - bytes ||
            snapshot.count >= maxItemsLimit) {
            dropped += queue.clear();
            item->generation = ++currentGeneration;
        }
        if (bytes > maxBytes) {
            ++dropped;
            return false;
        }
        return queue.add(std::move(item), bytes, arrival);
    }

    std::unique_ptr<PacketItem> remove() { return queue.remove(); }
    uint64_t generation() const { return currentGeneration.load(); }
    void recordDrop() { ++dropped; }
    uint64_t droppedPackets() const { return dropped.load(); }
    WorkQueue<std::unique_ptr<PacketItem>>::Snapshot snapshot() { return queue.snapshot(); }

    void clear() {
        std::lock_guard<std::mutex> lock(ingress);
        queue.clear();
        ++currentGeneration;
    }
    void stop() {
        std::lock_guard<std::mutex> lock(ingress);
        stopped = true;
        queue.stop();
        ++currentGeneration;
    }

};

#endif

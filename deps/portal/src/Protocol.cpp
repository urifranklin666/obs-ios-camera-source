/*
 portal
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

#include <cstdint>
#include <algorithm>
#include <cstring>
#include <iostream>

#ifdef WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#endif

#include "Protocol.hpp"

namespace portal {

SimpleDataPacketProtocol::SimpleDataPacketProtocol()
{
	std::cout << "SimpleDataPacketProtocol created\n";
}

SimpleDataPacketProtocol::~SimpleDataPacketProtocol()
{
	buffer.clear();
	std::cout << "SimpleDataPacketProtocol destroyed\n";
}

std::vector<SimpleDataPacketProtocol::DataPacket>
SimpleDataPacketProtocol::processData(const std::vector<char> &data)
{
    std::lock_guard<std::mutex> lock(mutex);
    if (failed)
        throw std::runtime_error("Portal parser requires a new connection");

    constexpr size_t headerLength = sizeof(PortalFrame);
    std::vector<DataPacket> packets;
    size_t offset = 0;
    // Buffer one frame at a time. Even a large or concatenated input cannot
    // grow the retained buffer beyond MAX_PAYLOAD_SIZE plus its header.
    while (offset < data.size()) {
        const auto appendUntil = [&](size_t target) {
            const size_t count = std::min(target - buffer.size(), data.size() - offset);
            buffer.insert(buffer.end(), data.begin() + offset, data.begin() + offset + count);
            offset += count;
        };
        if (buffer.size() < headerLength) {
            appendUntil(headerLength);
            if (buffer.size() < headerLength)
                break;
        }
        PortalFrame frame;
        memcpy(&frame, buffer.data(), headerLength);
        frame.version = ntohl(frame.version);
        frame.type = ntohl(frame.type);
        frame.tag = ntohl(frame.tag);
        frame.payloadSize = ntohl(frame.payloadSize);
        if (frame.payloadSize > MAX_PAYLOAD_SIZE) {
            buffer.clear();
            failed = true;
            throw std::runtime_error("Portal payload exceeds 16 MiB limit");
        }
        const size_t frameSize = headerLength + size_t(frame.payloadSize);
        appendUntil(frameSize);
        if (buffer.size() < frameSize)
            break;
        // Version and control types are intentionally preserved: the mobile
        // app's supported values are not specified by this repository.
        DataPacket packet{frame.version, frame.type, frame.tag, {}};
        packet.data.assign(buffer.begin() + headerLength, buffer.end());
        packets.push_back(std::move(packet));
        buffer.clear();
    }
    return packets;
}

void SimpleDataPacketProtocol::reset()
{
    std::lock_guard<std::mutex> lock(mutex);
    buffer.clear();
    failed = false;
}

} // namespace portal

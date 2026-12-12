/*
 portal
 Copyright (C) 2020 Will Townsend <will@townsend.io>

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

#include <iostream>

#include "DeviceApplicationConnectionController.hpp"

DeviceApplicationConnectionController::DeviceApplicationConnectionController(
	std::shared_ptr<portal::DeviceConnection> deviceConnection)
{
	this->protocol = std::make_unique<portal::SimpleDataPacketProtocol>();
	this->deviceConnection = deviceConnection;
	this->device = deviceConnection->getDevice();
	should_reconnect = true;
	worker_stopping = false;
}

DeviceApplicationConnectionController::~DeviceApplicationConnectionController()
{
	should_reconnect = false;
	std::cout
		<< "DeviceApplicationConnectionController::~DeviceApplicationConnectionController()"
		<< std::endl;

	worker_stopping = true;
	worker_condition.notify_all();

	if (worker_thread.joinable()) {
		worker_thread.join();
		worker_thread_active = false;
	}
    deviceConnection->disconnect();
}

void DeviceApplicationConnectionController::start()
{
    std::lock_guard<std::mutex> lock(worker_mutex);
    should_reconnect = true;

    // The delegate is installed before the first receiver starts and stays
    // unchanged while it runs. Repeated start calls only wake the worker.
    if (!worker_thread.joinable()) {
        deviceConnection->setDelegate(shared_from_this());
		worker_thread = std::thread(
			&DeviceApplicationConnectionController::worker_loop, this);
		worker_thread_active = true;
	}
	else {
		worker_condition.notify_all();
	}
}

void DeviceApplicationConnectionController::connect()
{
    start();
}

void DeviceApplicationConnectionController::disconnect()
{
    std::lock_guard<std::mutex> lock(worker_mutex);
    should_reconnect = false;
    deviceConnection->disconnect();
    protocol->reset();
    protocol_failed = false;
}

void DeviceApplicationConnectionController::setPacketCallback(
    std::function<void(portal::SimpleDataPacketProtocol::DataPacket)> callback)
{
    std::lock_guard<std::mutex> lock(callback_mutex);
    packet_callback = std::move(callback);
}

void DeviceApplicationConnectionController::setStreamResetCallback(std::function<void()> callback)
{
    std::lock_guard<std::mutex> lock(callback_mutex);
    stream_reset_callback = std::move(callback);
}

void DeviceApplicationConnectionController::processPacket(
    portal::SimpleDataPacketProtocol::DataPacket packet)
{
    std::lock_guard<std::mutex> lock(callback_mutex);
    if (packet_callback) packet_callback(std::move(packet));
}

void DeviceApplicationConnectionController::worker_loop()
{
	while (!worker_stopping) {
		std::unique_lock<std::mutex> lock(worker_mutex);

        if (worker_stopping) break;
        if (protocol_failed.exchange(false)) {
            deviceConnection->disconnect();
            protocol->reset();
        }
		auto state = deviceConnection->getState();

		switch (state) {
		case portal::DeviceConnection::State::FailedToConnect:
		case portal::DeviceConnection::State::Errored:

			if (should_reconnect) {
				blog(LOG_DEBUG, "[obs-ios-camera-plugin] Device connection errored: reconnecting");
				this->deviceConnection->connect();
			}

			break;
			
		case portal::DeviceConnection::State::Disconnected:
			if (should_reconnect) {
				blog(LOG_DEBUG,
				     "[obs-ios-camera-plugin] Device connection disconnected: reconnecting if possible");
				this->deviceConnection->connect();
			}
			
			break;
		case portal::DeviceConnection::State::Connected:
			blog(LOG_DEBUG,
			     "[obs-ios-camera-plugin] Device connection is already connected. Doing nothing.");
			break;
        case portal::DeviceConnection::State::Connecting:
            blog(LOG_DEBUG,
                 "[obs-ios-camera-plugin] Device connection is already connecting. Doing nothing.");
                break;
        }

		worker_condition.wait_for(lock, std::chrono::seconds(1));
		lock.unlock();
	}

	worker_thread_active = false;
}

// Device Connection Delegate

void DeviceApplicationConnectionController::connectionDidChangeState(
	std::shared_ptr<portal::DeviceConnection> deviceConnection,
	portal::DeviceConnection::State state)
{
    UNUSED_PARAMETER(deviceConnection);
    if (state == portal::DeviceConnection::State::Connecting) {
        protocol->reset();
        protocol_failed = false;
        std::lock_guard<std::mutex> lock(callback_mutex);
        if (stream_reset_callback) stream_reset_callback();
    }
}

void DeviceApplicationConnectionController::connectionDidRecieveData(
	std::shared_ptr<portal::DeviceConnection> deviceConnection,
	std::vector<char> data)
{
    UNUSED_PARAMETER(deviceConnection);

    if (protocol_failed) return;
    std::vector<portal::SimpleDataPacketProtocol::DataPacket> packets;
    try {
        packets = protocol->processData(data);
    } catch (const std::runtime_error &error) {
        blog(LOG_WARNING, "[obs-ios-camera-plugin] Invalid device stream: %s; reconnecting", error.what());
        protocol_failed = true;
        worker_condition.notify_all();
        return;
    }
    for (auto &packet : packets) processPacket(std::move(packet));
}

void DeviceApplicationConnectionController::connectionDidFail(
	std::shared_ptr<portal::DeviceConnection> deviceConnection)
{
    UNUSED_PARAMETER(deviceConnection);
}

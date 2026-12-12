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

#include "obs-ios-camera-source.h"
#include <sstream>
#include <util/platform.h>

#define TEXT_INPUT_NAME obs_module_text("OBSIOSCamera.Title")
#define SETTING_DEVICE_UUID "setting_device_uuid"
#define SETTING_DEVICE_UUID_NONE_VALUE "null"
#define SETTING_PROP_LATENCY "latency"
#define SETTING_PROP_LATENCY_NORMAL 0
#define SETTING_PROP_LATENCY_LOW 1
#define SETTING_PROP_DECODER_BACKEND "video_decoder_backend"
#define SETTING_PROP_HARDWARE_DECODER "setting_use_hw_decoder"
#define SETTING_PROP_DISCONNECT_ON_INACTIVE "setting_disconnect_on_inactive"

IOSCameraInput::IOSCameraInput(obs_source_t *source_, obs_data_t *settings)
	: deviceManager(), source(source_), settings(settings)
{
	blog(LOG_INFO, "Creating instance of plugin!");
    obs_data_addref(settings);

	ffmpegVideoDecoder.source = source_;
	ffmpegVideoDecoder.Init();

	audioDecoder.source = source_;
	audioDecoder.Init();

	state = State();
    // Inactive scenes must not open a second stream to the same phone.
    // OBS calls activate() when this source enters the active scene.
    active = obs_source_active(source_);
	loadSettings(settings);

	deviceManager.onDeviceManagerDidUpdateDeviceListCallback =
		[this](auto devices) {
			this->deviceManagerDidUpdateDeviceList(devices);
		};
	deviceManager.onDeviceManagerDidChangeStateCallback =
		[this](auto state) {
			this->deviceManagerDidChangeState(state);
		};
	deviceManager.onDeviceManagerDidAddDeviceCallback =
		[this](auto device) {
			this->deviceManagerDidAddDevice(device);
		};
	deviceManager.onDeviceManagerDidRemoveDeviceCallback =
		[this](auto device) {
			this->deviceManagerDidRemoveDevice(device);
		};

	deviceManager.start();
};

void IOSCameraInput::deviceManagerDidUpdateDeviceList(
	std::map<std::string, portal::Device::shared_ptr> devices)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	blog(LOG_INFO, "Updated device list");
	auto cameraDevices = devicesFromPortal(devices);
	state.devices = cameraDevices;

	/// If there is one device in the list, then we should attempt to connect to it.
	/// I would guess that this is the main use case - one device, and it's good to
	/// attempt to automatically connect in this case, and 'just work'.
	///
	/// If there are multiple devices, then we can't just connect to all devices.
	/// We cannot currently detect if a device is connected to another instance of the
	/// plugin, so it's not safe to attempt to connect to any devices automatically
	/// as we could be connecting to a device that is currently connected elsewhere.
	/// Due to this, if there are multiple devices, we won't do anything and will let
	/// the user configure the instance of the plugin.
	if (state.devices.size() == 1) {

		auto device = state.devices[0];

		auto isFirstTimeConnectingToDevice = state.selectedDeviceUUID ==
						     std::nullopt;
        const auto controller = connectionControllers.find(device.uuid);
        const bool isDeviceConnected = controller != connectionControllers.end() &&
            controller->second && controller->second->getState() ==
                portal::DeviceConnection::State::Connected;

		auto isThisDeviceTheSameAsLastConnectedDevice =
			device.uuid.compare(
				state.selectedDeviceUUID.value_or("null")) == 0;

		if (isFirstTimeConnectingToDevice ||
		    (isThisDeviceTheSameAsLastConnectedDevice &&
		     !isDeviceConnected)) {

			setDeviceUUID(device.uuid);

			// Set the setting so that the UI in OBS Studio is updated
			obs_data_set_string(this->settings, SETTING_DEVICE_UUID,
					    device.uuid.c_str());
		}

	} else {
		// User will have to configure the plugin manually when more than one device is plugged in
		// due to the fact that multiple instances of the plugin can't subscribe to device events...

		connectToDevice(false);
	}
}

void IOSCameraInput::deviceManagerDidChangeState(
	portal::DeviceManager::State state)
{
	blog(LOG_INFO, "deviceManagerDidChangeState %i", static_cast<int>(state));
	std::cout << "DeviceManager::didChangeState: " << state << std::endl;
}

void IOSCameraInput::deviceManagerDidAddDevice(portal::Device::shared_ptr device)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	std::cout << "Did Add device " << device->uuid() << std::endl;

	// Create the connection, and the connection manager, but don't start anything just yet
	auto deviceConnection =
		std::make_shared<portal::DeviceConnection>(device, 2345);
	auto deviceConnectionController =
		std::make_shared<DeviceApplicationConnectionController>(
			deviceConnection);
	connectionControllers[device->uuid()] = deviceConnectionController;

	// Setup the callbacks

	deviceConnectionController->setPacketCallback([this](auto packet) {
		try {
			switch (packet.type) {
			case 101: // Video Packet
				this->ffmpegVideoDecoder.Input(std::move(packet.data), packet.type, packet.tag);
				break;
			case 102: // Audio Packet
				this->audioDecoder.Input(std::move(packet.data), packet.type, packet.tag);
                break;
			default:
				break;
			}
		} catch (...) {
			// This isn't great, but I haven't been able to figure out what is causing
			// the exception that happens when
			//   the phone is plugged in with the app open
			//   OBS Studio is launched with the iOS Camera plugin ready
			// This also doesn't happen _all_ the time. Which makes this 'fun'..
			blog(LOG_INFO, "Exception caught...");
		}
    });
    deviceConnectionController->setStreamResetCallback([this] {
        ffmpegVideoDecoder.Flush();
        audioDecoder.Flush();
    });
}

void IOSCameraInput::deviceManagerDidRemoveDevice(
	portal::Device::shared_ptr device)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	std::cout << "Did Remove device " << device->uuid() << std::endl;

    auto it = connectionControllers.find(device->uuid());
    if (it != connectionControllers.end()) {
        if (it->second) {
            it->second->setPacketCallback(nullptr);
            it->second->setStreamResetCallback(nullptr);
            it->second->disconnect();
        }
        connectionControllers.erase(it);
        if (state.selectedDeviceUUID == device->uuid()) resetDecoder();
    }
}

IOSCameraInput ::~IOSCameraInput()
{
    deviceManager.stop();
	deviceManager.onDeviceManagerDidUpdateDeviceListCallback = nullptr;
	deviceManager.onDeviceManagerDidChangeStateCallback = nullptr;
	deviceManager.onDeviceManagerDidAddDeviceCallback = nullptr;
	deviceManager.onDeviceManagerDidRemoveDeviceCallback = nullptr;
	for (auto &[uuid, controller] : connectionControllers) {
		UNUSED_PARAMETER(uuid);
		if (controller) {
			controller->setPacketCallback(nullptr);
            controller->setStreamResetCallback(nullptr);
			controller->disconnect();
		}
	}
	connectionControllers.clear();
    ffmpegVideoDecoder.Shutdown();
    audioDecoder.Shutdown();
    obs_data_release(settings);
}

void IOSCameraInput::activate()
{
	blog(LOG_INFO, "Activating");
	active = true;

	connectToDevice(false);
}

void IOSCameraInput::deactivate()
{
	blog(LOG_INFO, "Deactivating");
	active = false;

	connectToDevice(false);
}

void IOSCameraInput::loadSettings(obs_data_t *settings)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	disconnectOnInactive = obs_data_get_bool(
		settings, SETTING_PROP_DISCONNECT_ON_INACTIVE);

	auto device_uuid = obs_data_get_string(settings, SETTING_DEVICE_UUID);

	blog(LOG_INFO, "Loaded Settings");

	setDeviceUUID(device_uuid);
}

void IOSCameraInput::setDeviceUUID(std::string uuid)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	state.lastSelectedDeviceUUID = state.selectedDeviceUUID;

	if (uuid.empty() || uuid == SETTING_DEVICE_UUID_NONE_VALUE) {
		state.selectedDeviceUUID = std::nullopt;
	} else {
		state.selectedDeviceUUID = uuid;
	}

	connectToDevice(false);
}

void IOSCameraInput::reconnectToDevice()
{
	connectToDevice(true);
}

void IOSCameraInput::resetDecoder()
{
	// flush the decoders
	ffmpegVideoDecoder.Flush();
    audioDecoder.Flush();

	// Clear the video frame when a setting changes
	obs_source_output_video(source, NULL);
}

void IOSCameraInput::connectToDevice(bool force)
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
	blog(LOG_DEBUG, "Connecting to device: %s",
	     state.selectedDeviceUUID.value_or("none").c_str());

	auto isConnectingToDifferentDevice = state.lastSelectedDeviceUUID !=
					     state.selectedDeviceUUID;

	// If there is no currently selected device, disconnect from all
	// connection controllers
	if (!state.selectedDeviceUUID.has_value()) {
		for (const auto &[uuid, connectionController] :
		     connectionControllers) {
			if (connectionController != nullptr) {
				connectionController->disconnect();
			}
		}

		// Clear the video frame when a setting changes
		resetDecoder();
		return;
    }
    // Else there is a selected device
    else {

        // https://stackoverflow.com/questions/44217316/how-do-i-use-stdoptional-in-c
        // Apple compiler hasn't implemented std::optional.value() in < macos 10.14,
        // work around this by fetching the value by * method.
        std::string selectedUUID = *state.selectedDeviceUUID;

        if (isConnectingToDifferentDevice || force) {
            // Disconnect to all connection controllers if we're switching the active connection
            for (const auto &[uuid, connectionController] : connectionControllers) {
                if (connectionController != nullptr) {
                    connectionController->disconnect();
                }
            }

            resetDecoder();
        }

        // Connect
        auto shouldConnect = !(disconnectOnInactive == true && active == false);

        // Then connect to the selected device if the plugin is active, or inactive and connected on inactive.
        for (const auto &[uuid, connectionController] : connectionControllers) {
            if (connectionController != nullptr) {
                if (uuid == selectedUUID) {

                    if (shouldConnect) {
                        blog(LOG_DEBUG,
                             "Starting connection controller");
                        connectionController->start();

                    } else {
                        // Disconnect on Inactive is enabled, which causes the device to disconnect when not in an active scene.
                        connectionController->disconnect();
                    }
                }
            }
        }
    }
}

std::string IOSCameraInput::statusText()
{
    std::lock_guard<std::recursive_mutex> lock(stateMutex);
    const char *connection = "No device selected";
    if (state.selectedDeviceUUID) {
        connection = "Device unavailable";
        auto it = connectionControllers.find(*state.selectedDeviceUUID);
        if (it != connectionControllers.end() && it->second) {
            switch (it->second->getState()) {
            case portal::DeviceConnection::State::Disconnected: connection = "Disconnected"; break;
            case portal::DeviceConnection::State::Connecting: connection = "Connecting (open the camera app)"; break;
            case portal::DeviceConnection::State::Connected: connection = "Connected"; break;
            case portal::DeviceConnection::State::FailedToConnect: connection = "Connection failed (check app and trust prompt)"; break;
            case portal::DeviceConnection::State::Errored: connection = "Connection lost; reconnecting"; break;
            }
        }
    }
    const auto video = ffmpegVideoDecoder.status();
    const auto audio = audioDecoder.status();
    const uint64_t now = os_gettime_ns();
    auto ageMs = [now](uint64_t oldest) { return oldest && now > oldest ? (now - oldest) / 1000000 : 0; };
    std::ostringstream text;
    text << "Connection: " << connection
         << "<br>Video: " << video.codec << " / " << video.backend
         << (video.waitingForKeyframe ? " (waiting for keyframe)" : "")
         << "<br>Video buffer: " << video.queued << " packets, " << video.bytes / 1024
         << " KiB, oldest " << ageMs(video.oldest_ns) << " ms; decoded " << video.decoded
         << ", dropped " << video.dropped
         << "<br>Audio buffer: " << audio.queued << " packets, " << audio.bytes / 1024
         << " KiB, oldest " << ageMs(audio.oldest_ns) << " ms; decoded " << audio.decoded
         << ", dropped " << audio.dropped
         << "<br>Snapshot; click Refresh Status to update.";
    return text.str();
}

static bool refresh_status(obs_properties_t *props, obs_property_t *, void *data)
{
    auto *input = reinterpret_cast<IOSCameraInput *>(data);
    auto *status = obs_properties_get(props, "stream_status");
    obs_property_set_description(status, input ? input->statusText().c_str() : "Source unavailable");
    return true;
}

// Settings configuration

static bool refresh_devices(obs_properties_t *props, obs_property_t *p,
			    void *data)
{
	UNUSED_PARAMETER(p);

	auto cameraInput = reinterpret_cast<IOSCameraInput *>(data);
    if (!cameraInput) return false;
    std::lock_guard<std::recursive_mutex> lock(cameraInput->stateMutex);

	obs_property_t *dev_list = obs_properties_get(props, SETTING_DEVICE_UUID);
	obs_property_list_clear(dev_list);

	obs_property_list_add_string(dev_list, "None",
				     SETTING_DEVICE_UUID_NONE_VALUE);

	int index = 1;
	std::for_each(
		cameraInput->state.devices.begin(),
		cameraInput->state.devices.end(),
		[dev_list, &index](IOSCameraInput::MobileCameraDevice &device) {

            auto uuid = device.uuid.c_str();
			auto name = device.name.c_str();
			obs_property_list_add_string(dev_list, name, uuid);

			// Disable the row if the device is selected as we can only
			// connect to one device to one source.
			// Disabled for now as I'm not sure how to sync status across
			// multiple instances of the plugin.
			//                      auto isConnected = deviceMap.second->isConnected();
			//                      obs_property_list_item_disable(dev_list, index, isConnected);

			index++;
		});

	return true;
}

static bool reconnect_to_device(obs_properties_t *props, obs_property_t *p,
				void *data)
{
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(p);

	auto cameraInput = reinterpret_cast<IOSCameraInput *>(data);
	cameraInput->reconnectToDevice();

	return false;
}

// Plugin callbacks

static const char *GetIOSCameraInputName(void *)
{
	return TEXT_INPUT_NAME;
}

static void UpdateIOSCameraInput(void *data, obs_data_t *settings);

static void *CreateIOSCameraInput(obs_data_t *settings, obs_source_t *source)
{
	IOSCameraInput *cameraInput = nullptr;

    try
    {
        cameraInput = new IOSCameraInput(source, settings);
        UpdateIOSCameraInput(cameraInput, settings);
    }
    catch (const char *error)
    {
        blog(LOG_ERROR, "Could not create device '%s': %s", obs_source_get_name(source), error);
    }

	return cameraInput;
}

static void DestroyIOSCameraInput(void *data)
{
	delete reinterpret_cast<IOSCameraInput *>(data);
}

static void DeactivateIOSCameraInput(void *data)
{
	auto cameraInput = reinterpret_cast<IOSCameraInput *>(data);
	cameraInput->deactivate();
}

static void ActivateIOSCameraInput(void *data)
{
	auto cameraInput = reinterpret_cast<IOSCameraInput *>(data);
	cameraInput->activate();
}

static obs_properties_t *GetIOSCameraProperties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *ppts = obs_properties_create();

	obs_property_t *dev_list = obs_properties_add_list(
		ppts, SETTING_DEVICE_UUID, "iOS Device", OBS_COMBO_TYPE_LIST,
		OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(dev_list, "", "");

	refresh_devices(ppts, dev_list, data);

	obs_properties_add_button2(ppts, "setting_refresh_devices",
				   "Refresh Devices", refresh_devices, nullptr);
	obs_properties_add_button2(ppts, "setting_button_connect_to_device",
				   "Reconnect to Device", reconnect_to_device, nullptr);

	obs_property_t *latency_modes = obs_properties_add_list(
		ppts, SETTING_PROP_LATENCY,
		obs_module_text("OBSIOSCamera.Settings.Latency"),
		OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);

	obs_property_list_add_int(
		latency_modes,
		obs_module_text("OBSIOSCamera.Settings.Latency.Normal"),
		SETTING_PROP_LATENCY_NORMAL);
	obs_property_list_add_int(
		latency_modes,
		obs_module_text("OBSIOSCamera.Settings.Latency.Low"),
		SETTING_PROP_LATENCY_LOW);

    auto *decoder = obs_properties_add_list(ppts, SETTING_PROP_DECODER_BACKEND,
        "Video Decoder", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(decoder, "Automatic", "auto");
    obs_property_list_add_string(decoder, "Software", "software");
    auto type = AV_HWDEVICE_TYPE_NONE;
    while ((type = av_hwdevice_iterate_types(type)) != AV_HWDEVICE_TYPE_NONE) {
        const char *name = av_hwdevice_get_type_name(type);
        obs_property_list_add_string(decoder, name, name);
    }
    obs_property_set_long_description(decoder,
        "Hardware availability depends on your GPU and drivers. Unavailable or failing hardware falls back to software.");

    obs_properties_add_text(ppts, "stream_status", "Stream Status", OBS_TEXT_INFO);
    obs_properties_add_button2(ppts, "refresh_status", "Refresh Status", refresh_status, data);
    refresh_status(ppts, nullptr, data);


	obs_properties_add_bool(
		ppts, SETTING_PROP_DISCONNECT_ON_INACTIVE,
		obs_module_text("OBSIOSCamera.Settings.DisconnectOnInactive"));

	return ppts;
}

static void GetIOSCameraDefaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, SETTING_DEVICE_UUID, "");
    obs_data_set_default_string(settings, SETTING_PROP_DECODER_BACKEND, "auto");
	obs_data_set_default_int(settings, SETTING_PROP_LATENCY,
				 SETTING_PROP_LATENCY_LOW);
#ifdef __APPLE__
	obs_data_set_default_bool(settings, SETTING_PROP_HARDWARE_DECODER,
				  false);
#endif
	obs_data_set_default_bool(settings, SETTING_PROP_DISCONNECT_ON_INACTIVE,
				  true);
}

static void SaveIOSCameraInput(void *data, obs_data_t *settings)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(settings);
}

static void UpdateIOSCameraInput(void *data, obs_data_t *settings)
{
	IOSCameraInput *input = reinterpret_cast<IOSCameraInput *>(data);
    std::lock_guard<std::recursive_mutex> lock(input->stateMutex);

	const bool is_unbuffered =
		(obs_data_get_int(settings, SETTING_PROP_LATENCY) ==
		 SETTING_PROP_LATENCY_LOW);
	obs_source_set_async_unbuffered(input->source, is_unbuffered);

    std::string backend = obs_data_get_string(settings, SETTING_PROP_DECODER_BACKEND);
#ifdef __APPLE__
    // Migrate the old macOS checkbox to FFmpeg's VideoToolbox backend, which
    // also supports HEVC and the shared buffering/recovery path.
    if (!obs_data_has_user_value(settings, SETTING_PROP_DECODER_BACKEND) &&
        obs_data_get_bool(settings, SETTING_PROP_HARDWARE_DECODER)) {
        backend = "videotoolbox";
        obs_data_set_string(settings, SETTING_PROP_DECODER_BACKEND, backend.c_str());
    }
#endif
    if (backend.empty()) backend = "auto";
    input->ffmpegVideoDecoder.configureHardware(backend);
    input->ffmpegVideoDecoder.setMaxLatency(is_unbuffered ? 250000000ULL : 500000000ULL);


	input->disconnectOnInactive = obs_data_get_bool(
		settings, SETTING_PROP_DISCONNECT_ON_INACTIVE);
    input->setDeviceUUID(obs_data_get_string(settings, SETTING_DEVICE_UUID));
}

void RegisterIOSCameraSource()
{
	obs_source_info info = {};
	info.id = "ios-camera-source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_ASYNC_VIDEO | OBS_SOURCE_AUDIO;
	info.get_name = GetIOSCameraInputName;

	info.create = CreateIOSCameraInput;
	info.destroy = DestroyIOSCameraInput;

	info.deactivate = DeactivateIOSCameraInput;
	info.activate = ActivateIOSCameraInput;

	info.get_defaults = GetIOSCameraDefaults;
	info.get_properties = GetIOSCameraProperties;
	info.save = SaveIOSCameraInput;
	info.update = UpdateIOSCameraInput;
	info.icon_type = OBS_ICON_TYPE_CAMERA;
	obs_register_source(&info);
}

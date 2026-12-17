// SPDX-License-Identifier: MIT
// USB MIDI keyboard on the Cardputer ADV's USB-C port (through an OTG hub that powers both), forwarded to the OP-Z
// through the same rules as the Unit MIDI (midiin::configure / opz::MidiThru).
//
// The ESP32-S3 has one USB port: while it is a USB host, the USB serial log and USB flashing are off. Hold ` while the
// Cardputer starts to keep host mode off (for a serial log). Installing from M5Launcher's SD card is unaffected.
//
// One USB MIDI device at a time (the first audio/MIDI-streaming interface with a bulk IN endpoint), hubs supported.
#pragma once
#include <atomic>
#include <cstring>

#include "cardputer_keys.h"
#include "cardputer_midi_in.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "opz/midi_thru.h"
#include "usb/usb_helpers.h"
#include "usb/usb_host.h"

namespace usbmidi {

enum Status : uint8_t { kOff = 0, kWaiting, kConnected, kHeldOff };
struct Shared {
  std::atomic<uint8_t> status{kOff};
  std::atomic<uint32_t> statusChanges{0};  // for the on-screen note
  std::atomic<uint32_t> packets{0};
};
inline Shared shared;

namespace detail {
constexpr const char* TAG = "usb-midi";

inline void setStatus(Status s) {
  shared.status.store(s);
  shared.statusChanges.fetch_add(1);
}

struct Device {
  usb_host_client_handle_t client = nullptr;
  usb_device_handle_t dev = nullptr;
  usb_transfer_t* xfer = nullptr;
  uint8_t interface = 0, endpoint = 0, newAddress = 0;
  bool claimed = false, inFlight = false, gone = false, opened = false;
};
inline Device device;
inline midiin::Reported reported;  // lives as long as thru(), across devices

inline opz::MidiThru& thru() {
  static opz::MidiThru t(midiin::detail::sendToOpz, nullptr);
  return t;
}

inline void onTransfer(usb_transfer_t* x) {
  Device& d = device;
  d.inFlight = false;
  if (x->status == USB_TRANSFER_STATUS_COMPLETED) {
    opz::MidiThru& t = thru();
    midiin::configure(t);
    for (int i = 0; i + 4 <= x->actual_num_bytes; i += 4) {
      uint8_t bytes[3];
      const size_t n = opz::MidiThru::usbEventBytes(x->data_buffer + i, bytes);
      if (n) {
        t.feed(bytes, n);
        shared.packets.fetch_add(1);
      }
    }
    midiin::report(t.stats(), reported);
  }
  if (!d.gone && (x->status == USB_TRANSFER_STATUS_COMPLETED || x->status == USB_TRANSFER_STATUS_TIMED_OUT)) {
    if (usb_host_transfer_submit(x) == ESP_OK) d.inFlight = true;
  }
}

inline void onClientEvent(const usb_host_client_event_msg_t* msg, void*) {
  if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    if (!device.opened && !device.newAddress) device.newAddress = msg->new_dev.address;
  } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    if (device.opened && msg->dev_gone.dev_hdl == device.dev) device.gone = true;
  }
}

// Opens a new device and starts reading if it has a MIDI-streaming interface; otherwise closes it again.
inline void openDevice(uint8_t address) {
  Device& d = device;
  if (usb_host_device_open(d.client, address, &d.dev) != ESP_OK) return;
  const usb_config_desc_t* cfg = nullptr;
  if (usb_host_get_active_config_descriptor(d.dev, &cfg) != ESP_OK || !cfg) {
    usb_host_device_close(d.client, d.dev);
    return;
  }
  int offset = 0;
  const usb_standard_desc_t* desc = reinterpret_cast<const usb_standard_desc_t*>(cfg);
  const usb_intf_desc_t* midi = nullptr;
  uint16_t mps = 64;
  while ((desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset))) {
    if (desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
      const auto* intf = reinterpret_cast<const usb_intf_desc_t*>(desc);
      midi = (intf->bInterfaceClass == 0x01 && intf->bInterfaceSubClass == 0x03) ? intf : nullptr;
      if (midi) d.interface = intf->bInterfaceNumber;
    } else if (midi && desc->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
      const auto* ep = reinterpret_cast<const usb_ep_desc_t*>(desc);
      if ((ep->bEndpointAddress & 0x80) && (ep->bmAttributes & 0x03) == USB_BM_ATTRIBUTES_XFER_BULK) {
        d.endpoint = ep->bEndpointAddress;
        mps = ep->wMaxPacketSize & 0x7FF;
        if (usb_host_interface_claim(d.client, d.dev, d.interface, midi->bAlternateSetting) != ESP_OK) break;
        d.claimed = true;
        break;
      }
    }
  }
  if (!d.claimed) {
    usb_host_device_close(d.client, d.dev);
    d.dev = nullptr;
    return;
  }
  if (usb_host_transfer_alloc(mps, 0, &d.xfer) != ESP_OK) {
    usb_host_interface_release(d.client, d.dev, d.interface);
    usb_host_device_close(d.client, d.dev);
    d.claimed = false;
    d.dev = nullptr;
    return;
  }
  d.xfer->device_handle = d.dev;
  d.xfer->bEndpointAddress = d.endpoint;
  d.xfer->callback = onTransfer;
  d.xfer->context = nullptr;
  d.xfer->num_bytes = mps;
  d.opened = true;
  d.gone = false;
  if (usb_host_transfer_submit(d.xfer) == ESP_OK) d.inFlight = true;
  ESP_LOGI(TAG, "MIDI device on address %u, interface %u, endpoint 0x%02x", address, d.interface, d.endpoint);
  setStatus(kConnected);
}

inline void closeDevice() {
  Device& d = device;
  if (d.inFlight) usb_host_endpoint_halt(d.dev, d.endpoint), usb_host_endpoint_flush(d.dev, d.endpoint);
  for (int i = 0; i < 50 && d.inFlight; ++i) {  // the flush completes the transfer as cancelled
    usb_host_client_handle_events(d.client, pdMS_TO_TICKS(10));
  }
  if (d.xfer) usb_host_transfer_free(d.xfer);
  if (d.claimed) usb_host_interface_release(d.client, d.dev, d.interface);
  usb_host_device_close(d.client, d.dev);
  d = Device{d.client};
  setStatus(kWaiting);
  ESP_LOGI(TAG, "MIDI device gone");
}

inline void libraryTask(void*) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}

inline void clientTask(void*) {
  // Hold ` while starting: no host mode, so the USB serial log and USB flashing keep working.
  vTaskDelay(pdMS_TO_TICKS(400));
  if (cardkeys::shared.backtickHeld.load()) {
    ESP_LOGW(TAG, "` held at start: USB host off, serial log stays on USB");
    setStatus(kHeldOff);
    vTaskDelete(nullptr);
  }
  ESP_LOGW(TAG, "USB host on: the USB serial log stops here (hold ` while starting to keep it)");
  vTaskDelay(pdMS_TO_TICKS(50));
  esp_log_level_set("*", ESP_LOG_WARN);  // the console has nowhere to go now: skip the routine lines
  usb_host_config_t host{};
  host.skip_phy_setup = false;
  host.intr_flags = ESP_INTR_FLAG_LEVEL1;
  if (usb_host_install(&host) != ESP_OK ||
      xTaskCreatePinnedToCore(libraryTask, "opz_usb_lib", 3072, nullptr, 7, nullptr, 0) != pdPASS) {
    setStatus(kOff);
    vTaskDelete(nullptr);
  }
  usb_host_client_config_t client{};
  client.is_synchronous = false;
  client.max_num_event_msg = 5;
  client.async.client_event_callback = onClientEvent;
  client.async.callback_arg = nullptr;
  if (usb_host_client_register(&client, &device.client) != ESP_OK) {
    setStatus(kOff);
    vTaskDelete(nullptr);
  }
  setStatus(kWaiting);
  for (;;) {
    usb_host_client_handle_events(device.client, pdMS_TO_TICKS(100));
    if (device.newAddress && !device.opened) {
      const uint8_t address = device.newAddress;
      device.newAddress = 0;
      openDevice(address);
    }
    if (device.opened && device.gone) closeDevice();
  }
}
}  // namespace detail

// Starts USB host mode (unless ` is held while starting).
inline bool start() {
  return xTaskCreatePinnedToCore(detail::clientTask, "opz_usb_midi", 3584, nullptr, 6, nullptr, 0) == pdPASS;
}

inline void logStats() {
  const auto& s = detail::thru().stats();
  ESP_LOGI(detail::TAG, "status %u, %u packets, forwarded %u, converted %u, routed %u, dropped %u, failed %u",
           unsigned(shared.status.load()), unsigned(shared.packets.load()), unsigned(s.forwarded),
           unsigned(s.converted), unsigned(s.routed), unsigned(s.dropped), unsigned(s.failed));
}

}  // namespace usbmidi

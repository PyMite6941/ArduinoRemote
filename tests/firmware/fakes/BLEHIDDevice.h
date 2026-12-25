// Fake BLE keyboard (HID over GATT) helper. Records what the sketch set up
// and gives the test the "input report" characteristic that carries key presses.
#pragma once
#include "BLEDevice.h"

#define HID_KEYBOARD 0x03C1

class BLEHIDDevice {
 public:
  explicit BLEHIDDevice(BLEServer*);
  BLECharacteristic* inputReport(uint8_t id) { report_id = id; input = new BLECharacteristic("0x2A4D", BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY); return input; }
  BLECharacteristic* manufacturer() { return nullptr; }
  void manufacturer(const String& n) { manufacturer_name = n.s_; }
  void pnp(uint8_t, uint16_t, uint16_t, uint16_t) {}
  void hidInfo(uint8_t, uint8_t) {}
  void reportMap(uint8_t* map, uint16_t len) { report_map.assign(map, map + len); }
  void startServices() { started = true; }
  void setBatteryLevel(uint8_t l) { battery = l; }

  BLECharacteristic* input = nullptr;
  uint8_t report_id = 0;
  std::string manufacturer_name;
  std::vector<uint8_t> report_map;
  bool started = false;
  int battery = -1;
};

namespace fake { extern BLEHIDDevice* hid_device; }
inline BLEHIDDevice::BLEHIDDevice(BLEServer*) { fake::hid_device = this; }

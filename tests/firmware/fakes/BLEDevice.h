// Fake ESP32 BLE library: just enough for ArduinoRemote.ino.
// The test plays the part of the phone: it "connects", writes to
// characteristics, and reads the notifications the sketch sends.
#pragma once
#include "Arduino.h"

#define ESP_LE_AUTH_NO_BOND 0
#define ESP_IO_CAP_OUT 0
#define ESP_IO_CAP_NONE 3
#define ESP_GATT_PERM_READ 0x01
#define ESP_GATT_PERM_WRITE 0x10
#define ESP_GATT_PERM_WRITE_ENC_MITM 0x40

// What the NimBLE stack tells us when pairing finishes.
struct ble_gap_sec_state { unsigned encrypted : 1; unsigned authenticated : 1; unsigned bonded : 1; };
struct ble_gap_conn_desc { ble_gap_sec_state sec_state; };

class BLEServer;
class BLECharacteristic;

class BLEUUID {
 public:
  BLEUUID(const String& s) : s_(s.s_) {}
  explicit BLEUUID(uint16_t short_uuid) { char b[8]; snprintf(b, sizeof(b), "0x%04X", short_uuid); s_ = b; }
  std::string s_;
};

class BLEDescriptor { public: virtual ~BLEDescriptor() {} };
class BLE2902 : public BLEDescriptor {};

class BLECharacteristicCallbacks {
 public:
  virtual ~BLECharacteristicCallbacks() {}
  virtual void onWrite(BLECharacteristic*) {}
};

class BLECharacteristic {
 public:
  static const uint32_t PROPERTY_READ = 1, PROPERTY_WRITE = 2, PROPERTY_NOTIFY = 4, PROPERTY_WRITE_NR = 8;
  static const uint32_t PROPERTY_WRITE_ENC = 0x1000, PROPERTY_WRITE_AUTHEN = 0x2000;  // NimBLE values
  void setAccessPermissions(uint16_t perm) { permissions = perm; }  // used by Bluedroid
  uint16_t permissions = ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE;
  BLECharacteristic(const std::string& uuid, uint32_t props) : uuid(uuid), props(props) {}
  void setCallbacks(BLECharacteristicCallbacks* cb) { callbacks = cb; }
  void addDescriptor(BLEDescriptor* d) { descriptors.push_back(d); }
  String getValue() { return String(value); }
  void setValue(const uint8_t* data, size_t len) { value.assign((const char*)data, len); }
  void notify() { notified.push_back(value); }
  // Test helper: pretend the phone wrote these bytes.
  void phoneWrites(const std::string& bytes) { value = bytes; if (callbacks) callbacks->onWrite(this); }

  std::string uuid;
  uint32_t props;
  std::string value;
  std::vector<std::string> notified;  // every value sent to the phone
  std::vector<BLEDescriptor*> descriptors;
  BLECharacteristicCallbacks* callbacks = nullptr;
};

class BLEService {
 public:
  explicit BLEService(const std::string& uuid) : uuid(uuid) {}
  BLECharacteristic* createCharacteristic(const char* id, uint32_t props) {
    chars.push_back(new BLECharacteristic(id, props));
    return chars.back();
  }
  BLECharacteristic* find(const std::string& id) {
    for (auto* c : chars) if (c->uuid == id) return c;
    return nullptr;
  }
  void start() { started = true; }
  std::string uuid;
  std::vector<BLECharacteristic*> chars;
  bool started = false;
};

class BLEServerCallbacks {
 public:
  virtual ~BLEServerCallbacks() {}
  virtual void onConnect(BLEServer*) {}
  virtual void onDisconnect(BLEServer*) {}
};

namespace fake { extern int advertising_starts; }

class BLEServer {
 public:
  void setCallbacks(BLEServerCallbacks* cb) { callbacks = cb; }
  BLEService* createService(const char* id) { services.push_back(new BLEService(id)); return services.back(); }
  void startAdvertising() { fake::advertising_starts++; }
  // Test helpers
  void phoneConnects() { if (callbacks) callbacks->onConnect(this); }
  void phoneDisconnects() { if (callbacks) callbacks->onDisconnect(this); }
  BLEServerCallbacks* callbacks = nullptr;
  std::vector<BLEService*> services;
};

class BLESecurityCallbacks {
 public:
  virtual ~BLESecurityCallbacks() {}
  virtual uint32_t onPassKeyRequest() = 0;
  virtual void onPassKeyNotify(uint32_t) = 0;
  virtual bool onSecurityRequest() = 0;
  virtual bool onConfirmPIN(uint32_t) = 0;
  virtual bool onAuthorizationRequest(uint16_t, uint16_t, bool) = 0;
  virtual void onAuthenticationComplete(ble_gap_conn_desc*) {}
};

namespace fake {
struct Security {
  bool static_passkey = false;
  uint32_t passkey = 0;
  int iocap = -1;
  bool bonding = false, mitm = false, sc = false;
  bool force_auth = true;
};
extern Security security;
extern BLESecurityCallbacks* security_callbacks;
}

class BLESecurity {
 public:
  BLESecurity() {}
  static uint32_t setPassKey(bool isStatic, uint32_t key) { fake::security.static_passkey = isStatic; fake::security.passkey = key; return key; }
  static void setCapability(uint8_t io) { fake::security.iocap = io; }
  static void setAuthenticationMode(bool bond, bool mitm, bool sc) { fake::security.bonding = bond; fake::security.mitm = mitm; fake::security.sc = sc; }
  static void setForceAuthentication(bool f) { fake::security.force_auth = f; }
};

class BLEAdvertisementData {
 public:
  void setFlags(uint8_t f) { flags = f; }
  void setName(const char* n) { name = n; }
  void setShortName(const String& n) { short_name = n.s_; }
  void setAppearance(uint16_t a) { appearance = a; }
  void setCompleteServices(const BLEUUID& u) { service = u.s_; }
  uint8_t flags = 0;
  uint16_t appearance = 0;
  std::string name, short_name, service;
};

class BLEAdvertising {
 public:
  void setAdvertisementData(const BLEAdvertisementData& d) { adv = d; }
  void setScanResponseData(const BLEAdvertisementData& d) { scan = d; }
  void setMinInterval(uint16_t) {}
  void setMaxInterval(uint16_t) {}
  void setMinPreferred(uint16_t) {}
  BLEAdvertisementData adv, scan;
};

namespace fake {
extern BLEServer* server;
extern BLEAdvertising advertising;
extern std::string device_name;
}

class BLEDevice {
 public:
  static void init(const char* name) { fake::device_name = name; }
  static void setMTU(uint16_t) {}
  static void setSecurityCallbacks(BLESecurityCallbacks* cb) { fake::security_callbacks = cb; }
  static BLEServer* createServer() { fake::server = new BLEServer(); return fake::server; }
  static BLEAdvertising* getAdvertising() { return &fake::advertising; }
  static void startAdvertising() { fake::advertising_starts++; }
};

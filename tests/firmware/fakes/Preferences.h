// Fake ESP32 Preferences (the flash key/value store, "NVS").
#pragma once
#include "Arduino.h"

namespace fake {
extern std::map<std::string, std::string> nvs;  // "namespace/key" -> value
extern bool nvs_fail_writes;                    // pretend the flash is full
}

class Preferences {
 public:
  bool begin(const char* ns, bool readOnly) { ns_ = ns; ro_ = readOnly; return true; }
  void end() {}
  String getString(const char* key, const String& def) {
    auto it = fake::nvs.find(ns_ + "/" + key);
    return it == fake::nvs.end() ? def : String(it->second);
  }
  size_t putString(const char* key, const char* value) {
    if (ro_ || fake::nvs_fail_writes) return 0;
    fake::nvs[ns_ + "/" + key] = value;
    return strlen(value);
  }
 private:
  std::string ns_;
  bool ro_ = true;
};

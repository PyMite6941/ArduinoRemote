// Fake Arduino core for testing ArduinoRemote.ino on a normal computer.
// Only the pieces the sketch uses are here. Each one records what happened
// so the test can check it, instead of touching real hardware.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <cstdio>
#include <cstdarg>

#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2

// ---- String: a small stand-in for Arduino's String class ----
class String {
 public:
  String() {}
  String(const char* s) : s_(s ? s : "") {}
  String(const std::string& s) : s_(s) {}
  size_t length() const { return s_.size(); }
  char operator[](size_t i) const { return i < s_.size() ? s_[i] : '\0'; }
  const char* c_str() const { return s_.c_str(); }
  void toCharArray(char* buf, size_t n) const {
    if (n == 0) return;
    size_t k = s_.size() < n - 1 ? s_.size() : n - 1;
    memcpy(buf, s_.data(), k);
    buf[k] = '\0';
  }
  bool operator==(const char* o) const { return s_ == o; }
  String substring(size_t from, size_t to) const { return String(s_.substr(from, to - from)); }
  std::string s_;
};

// ---- Fake world the test controls ----
namespace fake {
extern uint32_t now_ms;                 // what millis() returns
extern std::map<int, int> pin_level;    // what digitalRead() returns
extern std::map<int, int> pin_mode;     // what pinMode() set
extern std::map<int, int> pin_out;      // last digitalWrite() per pin
extern std::string serial_out;          // everything printed to Serial
extern int restarts;                    // how many times ESP.restart() ran
void reset();
}

namespace fake { extern long next_random; }
// The real random() uses the ESP32's hardware random number generator.
// Here the test chooses the number, so results are repeatable.
inline long random(long lo, long hi) { long v = fake::next_random; return v < lo || v >= hi ? lo : v; }

inline uint32_t millis() { return fake::now_ms; }
inline void delay(uint32_t ms) { fake::now_ms += ms; }
inline void pinMode(int pin, int mode) { fake::pin_mode[pin] = mode; if (mode == INPUT_PULLUP) fake::pin_level[pin] = HIGH; }
inline void digitalWrite(int pin, int v) { fake::pin_out[pin] = v; }
inline int digitalRead(int pin) { auto it = fake::pin_level.find(pin); return it == fake::pin_level.end() ? HIGH : it->second; }

class FakeSerial {
 public:
  void begin(unsigned long) {}
  void print(const char* s) { fake::serial_out += s; }
  void print(char c) { fake::serial_out += c; }
  void print(const String& s) { fake::serial_out += s.s_; }
  void print(int v) { fake::serial_out += std::to_string(v); }
  void println() { fake::serial_out += "\n"; }
  template <typename T> void println(T v) { print(v); println(); }
  void printf(const char* fmt, ...) {
    char buf[256];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    fake::serial_out += buf;
  }
};
extern FakeSerial Serial;

class FakeESP {
 public:
  void restart() { fake::restarts++; }
};
extern FakeESP ESP;

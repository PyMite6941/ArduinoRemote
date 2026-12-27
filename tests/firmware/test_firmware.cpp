// Tests for firmware/ArduinoRemote/ArduinoRemote.ino that run on a normal
// computer, no ESP32 needed.
//
// How it works: the folder fakes/ has pretend versions of Arduino.h,
// Preferences.h and the BLE headers. We #include the real sketch below, so
// the exact code you flash is what gets tested. The test then acts like the
// world around the board: it presses buttons (sets pin levels), moves time
// forward, and plays the phone (connects, writes, reads notifications).
//
// Each test runs in its own child process (fork), so every test starts from
// a freshly booted board with no leftover state.
//
// Build and run:  make -C tests/firmware

#include "fakes/Arduino.h"
#include "fakes/Preferences.h"
#include "fakes/BLEDevice.h"
#include "fakes/host/ble_store.h"
#include "fakes/BLEHIDDevice.h"

// ---- storage for the fakes ----
namespace fake {
uint32_t now_ms = 0;
std::map<int, int> pin_level, pin_mode, pin_out;
std::string serial_out;
int restarts = 0;
std::map<std::string, std::string> nvs;
bool nvs_fail_writes = false;
int advertising_starts = 0;
BLEServer* server = nullptr;
BLEAdvertising advertising;
std::string device_name;
long next_random = 482913;
Security security;
BLESecurityCallbacks* security_callbacks = nullptr;
int bond_store_clears = 0;
BLEHIDDevice* hid_device = nullptr;
void reset() {}
}
FakeSerial Serial;
FakeESP ESP;

// ---- the real sketch ----
#include "../../firmware/ArduinoRemote/ArduinoRemote.ino"

#include <cstdio>
#include <functional>
#include <sys/wait.h>
#include <unistd.h>

// ---- tiny test framework ----
static int g_failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("    FAILED: %s  (line %d)\n", #cond, __LINE__); g_failures++; } } while (0)

static const std::string RX = "7f4f1235-1234-1234-1234-123456789abc";
static const std::string TX = "7f4f1236-1234-1234-1234-123456789abc";
static const std::string RN = "7f4f1237-1234-1234-1234-123456789abc";

static BLECharacteristic* ch(const std::string& id) { return fake::server->services[0]->find(id); }
static std::vector<std::string>& sent() { return ch(TX)->notified; }
static bool serialHas(const char* s) { return fake::serial_out.find(s) != std::string::npos; }
static void runLoop(int times) { for (int i = 0; i < times; i++) loop(); }  // each loop() waits 10 ms
static void boot() { fake::now_ms = 1000; setup(); }

// ---- the tests ----
static void boots_and_advertises_default_name() {
  boot();
  CHECK(fake::device_name == "ArduinoRemote");
  CHECK(fake::advertising.adv.name == "ArduinoRemote");
  CHECK(fake::advertising.scan.service == "7f4f1234-1234-1234-1234-123456789abc");
  CHECK(fake::advertising_starts == 1);
  CHECK(fake::server->services[0]->started);
  CHECK(ch(RX) && ch(TX) && ch(RN));
  CHECK(ch(TX)->props & BLECharacteristic::PROPERTY_NOTIFY);
  CHECK(ch(TX)->descriptors.empty());  // NimBLE (the C3's stack) adds the CCCD itself
  CHECK(fake::pin_mode[0] == INPUT_PULLUP);
  CHECK(fake::pin_mode[1] == INPUT_PULLUP);
  CHECK(fake::pin_mode[10] == OUTPUT);
}

static void saved_name_is_used_on_boot() {
  fake::nvs["arduinoremote/name"] = "Den Remote";
  boot();
  CHECK(fake::device_name == "Den Remote");
  CHECK(fake::advertising.adv.name == "Den Remote");
}

static void bad_saved_name_falls_back_to_default() {
  fake::nvs["arduinoremote/name"] = " starts with space";
  boot();
  CHECK(fake::device_name == "ArduinoRemote");
}

static void phone_commands_are_echoed() {
  boot();
  fake::server->phoneConnects();
  ch(RX)->phoneWrites("F");
  ch(RX)->phoneWrites("B");
  ch(RX)->phoneWrites("S");
  CHECK(sent() == (std::vector<std::string>{"F", "B", "S"}));
  CHECK(serialHas("[ACTION] FORWARD"));
  CHECK(serialHas("[ACTION] BACK"));
  CHECK(serialHas("[ACTION] STOP"));
}

static void unknown_and_empty_commands() {
  boot();
  fake::server->phoneConnects();
  ch(RX)->phoneWrites("X");
  CHECK(serialHas("Unknown command: X"));
  CHECK(sent().size() == 1);   // unknown bytes are still echoed
  ch(RX)->phoneWrites("");
  CHECK(sent().size() == 1);   // empty write is ignored
}

static void forward_button_sends_F_once_per_press() {
  boot();
  fake::server->phoneConnects();
  fake::pin_level[0] = LOW;     // press and hold Forward
  runLoop(20);                  // 200 ms held
  CHECK(sent() == std::vector<std::string>{"F"});
  CHECK(serialHas("[BUTTON] FORWARD"));
  fake::pin_level[0] = HIGH;    // release
  runLoop(10);
  fake::pin_level[0] = LOW;     // second press
  runLoop(10);
  CHECK(sent() == (std::vector<std::string>{"F", "F"}));
}

static void back_button_sends_B() {
  boot();
  fake::server->phoneConnects();
  fake::pin_level[1] = LOW;
  runLoop(10);                                     // 100 ms tap
  CHECK(sent().empty());                           // Back acts on release (it might be a hold)
  fake::pin_level[1] = HIGH;
  runLoop(10);
  CHECK(sent() == std::vector<std::string>{"B"});
}

static void short_bounce_is_ignored() {
  boot();
  fake::server->phoneConnects();
  fake::pin_level[0] = LOW;     // 20 ms glitch, shorter than the 50 ms debounce
  runLoop(2);
  fake::pin_level[0] = HIGH;
  runLoop(10);
  CHECK(sent().empty());
}

static void button_without_phone_only_logs() {
  boot();
  fake::pin_level[0] = LOW;
  runLoop(10);
  CHECK(serialHas("[BUTTON] FORWARD"));
  CHECK(sent().empty());
}

static void led_shows_connection() {
  boot();
  CHECK(fake::pin_out[10] == LOW);
  fake::server->phoneConnects();
  CHECK(fake::pin_out[10] == HIGH);
  fake::server->phoneDisconnects();
  CHECK(fake::pin_out[10] == LOW);
}

static void advertising_restarts_after_disconnect() {
  boot();
  fake::server->phoneConnects();
  runLoop(1);
  fake::server->phoneDisconnects();
  int before = fake::advertising_starts;
  runLoop(1);
  CHECK(fake::advertising_starts == before + 1);
  runLoop(5);
  CHECK(fake::advertising_starts == before + 1);  // only once
}

static void rename_saves_confirms_and_restarts() {
  boot();
  fake::server->phoneConnects();
  ch(RN)->phoneWrites("Kitchen Remote");
  CHECK(fake::nvs["arduinoremote/name"] == "Kitchen Remote");
  CHECK(sent() == std::vector<std::string>{"R"});
  CHECK(fake::restarts == 0);   // waits a moment so the 'R' can reach the phone
  runLoop(80);                  // 800 ms
  CHECK(fake::restarts == 1);
}

static void rename_accepts_31_characters() {
  boot();
  fake::server->phoneConnects();
  std::string name(31, 'a');
  ch(RN)->phoneWrites(name);
  CHECK(sent() == std::vector<std::string>{"R"});
}

static void rename_rejects_bad_names() {
  const std::vector<std::string> bad = {
      "", std::string(32, 'a'), " leading", "trailing ", "caf\xc3\xa9", std::string("a\nb")};
  for (const auto& name : bad) {
    pid_t pid = fork();
    if (pid == 0) {
      boot();
      fake::server->phoneConnects();
      ch(RN)->phoneWrites(name);
      bool ok = fake::nvs.count("arduinoremote/name") == 0 &&
                (name.empty() ? sent().empty() || sent() == std::vector<std::string>{"r"}
                              : sent() == std::vector<std::string>{"r"});
      runLoop(100);
      ok = ok && fake::restarts == 0;
      _exit(ok ? 0 : 1);
    }
    int st = 0; waitpid(pid, &st, 0);
    if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0)) {
      printf("    FAILED: name of length %zu was not rejected\n", name.size());
      g_failures++;
    }
  }
}

static void rename_reports_flash_write_failure() {
  boot();
  fake::server->phoneConnects();
  fake::nvs_fail_writes = true;
  ch(RN)->phoneWrites("Lounge");
  CHECK(sent() == std::vector<std::string>{"r"});
  runLoop(100);
  CHECK(fake::restarts == 0);
}

// ---- laptop pairing (keyboard mode) ----
static std::vector<std::string>& keys() { return fake::hid_device->input->notified; }
static std::string keyReport(uint8_t key) { std::string r(8, '\0'); r[2] = (char)key; return r; }

static void pairs_with_no_pin() {
  boot();
  CHECK(fake::security.iocap == ESP_IO_CAP_NONE);   // no screen or keypad
  CHECK(fake::security.bonding);                    // laptop remembers it
  CHECK(!fake::security.mitm);                      // no PIN ("Just Works")
  CHECK(fake::security.sc);                         // still encrypted
  CHECK(!serialHas("PIN:"));
  CHECK(serialHas("No PIN needed"));
}

static void shows_up_as_a_keyboard() {
  boot();
  CHECK(fake::hid_device && fake::hid_device->started);
  CHECK(fake::hid_device->report_id == 1);
  CHECK(fake::hid_device->report_map.size() > 20);
  CHECK(fake::hid_device->report_map[3] == 0x06);   // Usage (Keyboard)
  CHECK(fake::advertising.adv.appearance == HID_KEYBOARD);
  CHECK(fake::advertising.adv.service == "0x1812");  // HID service, so laptops list it
  CHECK(fake::advertising.adv.name == "ArduinoRemote");
  CHECK(fake::advertising.scan.service == "7f4f1234-1234-1234-1234-123456789abc");  // controller page
}

static void long_name_is_shortened_in_advertising() {
  fake::nvs["arduinoremote/name"] = "Matt's Presentation Clicker";  // 27 letters
  boot();
  CHECK(fake::device_name == "Matt's Presentation Clicker");     // full name kept
  CHECK(fake::advertising.adv.name.empty());
  CHECK(fake::advertising.adv.short_name == "Matt's Presentatio");  // first 18 letters
}

static void buttons_type_slide_keys() {
  boot();
  // Holding a button must not keep flipping slides: one key per press.
  fake::server->phoneConnects();                     // the laptop
  fake::pin_level[0] = LOW;  runLoop(100); fake::pin_level[0] = HIGH; runLoop(10);  // held 1 s
  fake::pin_level[1] = LOW;  runLoop(10);  fake::pin_level[1] = HIGH; runLoop(10);   // tap Back
  const std::string up(8, '\0');
  CHECK(keys() == (std::vector<std::string>{keyReport(0x4E), up, keyReport(0x4B), up}));  // Page Down, Page Up
}

static void holding_back_blacks_out_the_screen() {
  boot();
  fake::server->phoneConnects();
  fake::pin_level[1] = LOW;
  runLoop(60);                                     // 600 ms: still could be a tap
  CHECK(keys().empty());
  runLoop(20);                                     // past 700 ms
  const std::string up(8, '\0');
  CHECK(keys() == (std::vector<std::string>{keyReport(0x05), up}));  // B = blackout
  CHECK(serialHas("blackout"));
  runLoop(200);                                    // keep holding: no repeats
  fake::pin_level[1] = HIGH;
  runLoop(10);                                     // let go: no Page Up after a hold
  CHECK(keys().size() == 2);
  CHECK(sent().empty());
}

static void back_held_with_forward_does_nothing() {
  boot();
  fake::server->phoneConnects();
  fake::pin_level[0] = LOW;                        // Forward first...
  runLoop(10);
  fake::pin_level[1] = LOW;                        // ...then Back, held 2 s
  runLoop(200);
  fake::pin_level[1] = HIGH;
  fake::pin_level[0] = HIGH;
  runLoop(10);
  const std::string up(8, '\0');
  CHECK(keys() == (std::vector<std::string>{keyReport(0x4E), up}));  // only Forward's Page Down
}

static void no_keys_when_nothing_is_connected() {
  boot();
  fake::pin_level[0] = LOW;  runLoop(10);
  CHECK(keys().empty());
}

static void laptop_and_page_can_both_connect() {
  boot();
  fake::server->phoneConnects();                     // laptop
  int starts = fake::advertising_starts;
  fake::server->phoneConnects();                     // controller page
  CHECK(fake::advertising_starts == starts + 1);     // still advertising for the next one
  fake::server->phoneDisconnects();                  // page closes
  CHECK(fake::pin_out[10] == HIGH);                  // laptop still connected
  fake::pin_level[0] = LOW;  runLoop(10);
  CHECK(keys().size() == 2);                         // keys still reach the laptop
  fake::server->phoneDisconnects();
  CHECK(fake::pin_out[10] == LOW);
}

static void pairing_result_is_logged() {
  boot();
  ble_gap_conn_desc ok{}; ok.sec_state.encrypted = 1; ok.sec_state.bonded = 1;
  fake::security_callbacks->onAuthenticationComplete(&ok);
  CHECK(serialHas("Paired and remembered"));
  ble_gap_conn_desc bad{};
  fake::security_callbacks->onAuthenticationComplete(&bad);
  CHECK(serialHas("Pairing failed"));
}

static void holding_both_buttons_forgets_paired_devices() {
  boot();
  fake::pin_level[0] = LOW;
  fake::pin_level[1] = LOW;
  runLoop(250);                                    // 2.5 s: not yet
  CHECK(fake::bond_store_clears == 0);
  CHECK(fake::restarts == 0);
  runLoop(60);                                     // past 3 s
  CHECK(fake::bond_store_clears == 1);
  CHECK(fake::restarts == 1);
}

static void letting_go_early_cancels_the_reset() {
  boot();
  fake::pin_level[0] = LOW;
  fake::pin_level[1] = LOW;
  runLoop(200);                                    // 2 s
  fake::pin_level[1] = HIGH;                       // let go of Back
  runLoop(10);
  fake::pin_level[1] = LOW;                        // press again: timer starts over
  runLoop(200);
  CHECK(fake::bond_store_clears == 0);
  CHECK(fake::restarts == 0);
}

static void one_button_held_never_resets() {
  boot();
  fake::pin_level[0] = LOW;
  runLoop(500);                                    // 5 s on Forward alone
  CHECK(fake::bond_store_clears == 0);
}

// ---- runner ----
struct Test { const char* name; void (*fn)(); };
static const Test TESTS[] = {
    {"boots and advertises the default name", boots_and_advertises_default_name},
    {"saved name is used on boot", saved_name_is_used_on_boot},
    {"bad saved name falls back to default", bad_saved_name_falls_back_to_default},
    {"phone commands F/B/S are echoed", phone_commands_are_echoed},
    {"unknown and empty commands", unknown_and_empty_commands},
    {"Forward button sends F once per press", forward_button_sends_F_once_per_press},
    {"Back button sends B", back_button_sends_B},
    {"short bounce is ignored", short_bounce_is_ignored},
    {"button with no phone only logs", button_without_phone_only_logs},
    {"LED shows connection", led_shows_connection},
    {"advertising restarts after disconnect", advertising_restarts_after_disconnect},
    {"rename saves, confirms and restarts", rename_saves_confirms_and_restarts},
    {"rename accepts 31 characters", rename_accepts_31_characters},
    {"rename rejects bad names", rename_rejects_bad_names},
    {"rename reports a flash write failure", rename_reports_flash_write_failure},
    {"pairs with no PIN", pairs_with_no_pin},
    {"shows up as a keyboard", shows_up_as_a_keyboard},
    {"long name is shortened in advertising", long_name_is_shortened_in_advertising},
    {"buttons type Page Down / Page Up (slides)", buttons_type_slide_keys},
    {"holding Back about 1 s blacks out the screen", holding_back_blacks_out_the_screen},
    {"Back held together with Forward does nothing", back_held_with_forward_does_nothing},
    {"no keys when nothing is connected", no_keys_when_nothing_is_connected},
    {"laptop and page can both connect", laptop_and_page_can_both_connect},
    {"pairing result is logged", pairing_result_is_logged},
    {"holding both buttons 3 s forgets paired devices", holding_both_buttons_forgets_paired_devices},
    {"letting go early cancels the reset", letting_go_early_cancels_the_reset},
    {"one button held never resets", one_button_held_never_resets},
};

int main() {
  int failed = 0, n = sizeof(TESTS) / sizeof(TESTS[0]);
  for (const auto& t : TESTS) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) { t.fn(); fflush(stdout); _exit(g_failures ? 1 : 0); }
    int st = 0; waitpid(pid, &st, 0);
    bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
    printf("%s  %s\n", ok ? "PASS" : "FAIL", t.name);
    if (!ok) failed++;
  }
  printf("\n%d/%d tests passed\n", n - failed, n);
  return failed ? 1 : 0;
}

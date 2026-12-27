/*
 * ArduinoRemote - ESP32-C3 SuperMini Bluetooth remote control
 *
 * Two buttons: one to go FORWARD, one to go BACK.
 *   - Pressing a physical button sends a command over Bluetooth Low Energy
 *     (BLE) to a connected phone / tablet / computer.
 *   - The same commands can be sent TO the board over BLE (write
 *     characteristic) so a host can drive it remotely.
 *
 * Pins (edit the CONFIG section below to match your board):
 *   BUTTON_FORWARD_PIN  GPIO 0  -> forward button (other leg to GND)
 *   BUTTON_BACK_PIN     GPIO 1  -> back button    (other leg to GND)
 *   (Avoid GPIO 2/8/9 for buttons: they are boot strapping pins, and GPIO 9
 *    is the SuperMini's BOOT button.)
 *   LED_PIN             GPIO 10 -> status LED     (optional, set 255 to skip)
 *
 * Flash with the Arduino IDE or arduino-cli:
 *   Board: "MakerGO ESP32 C3 SuperMini"  (esp32:esp32:makergo_c3_supermini)
 *   Core:  esp32:esp32 3.3.x (core 4.x dropped the BLE library used here)
 *   or any ESP32-C3 board. The ESP32-C3 BLE radio is used; no external module.
 *
 * Pair / connect from:
 *   - The docs/controller.html Web Bluetooth page (works on Chrome/Edge over HTTPS)
 *   - nRF Connect (iOS/Android)
 *   - Any BLE central that writes to the RX characteristic
 *
 * Laptop pairing (no PIN, no app):
 *   - The board shows up as a Bluetooth keyboard. On the laptop open
 *     Bluetooth settings, choose "Add device", pick ArduinoRemote. Done.
 *   - Made for presentations: Forward sends Page Down (next slide), Back
 *     sends Page Up (previous slide), the same keys store-bought clickers
 *     use. Works in PowerPoint, Google Slides, Keynote, Canva and PDF
 *     viewers. Change KEY_FORWARD / KEY_BACK below for other uses.
 *   - Hold Back for about 1 second to black out the screen (the B key in
 *     PowerPoint, Google Slides and Keynote). Hold it again to bring the
 *     slide back. A quick tap on Back still goes to the previous slide.
 *   - The laptop remembers it ("bonded") and reconnects by itself.
 *   - Hold Forward + Back together for 3 seconds to forget every paired
 *     device (the LED flashes fast, then it restarts).
 */

#include <Arduino.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEService.h>
#include <BLECharacteristic.h>
#include <BLE2902.h>
#include <BLEAdvertising.h>
#include <BLESecurity.h>
#include <BLEHIDDevice.h>
#if defined(CONFIG_NIMBLE_ENABLED)
#include <host/ble_store.h>   // ble_store_clear(): forget paired devices (NimBLE)
#endif

// ===========================================================================
// CONFIG
// ===========================================================================
static const char* DEFAULT_DEVICE_NAME = "ArduinoRemote";

// Preferences (NVS) storage for the device name
static const char* PREF_NAMESPACE = "arduinoremote";
static const char* PREF_KEY_NAME  = "name";
static const size_t MAX_DEVICE_NAME_LEN = 31;  // BLE device name max

// Buttons (active LOW, wire to GND, internal pull-up)
static const uint8_t BUTTON_FORWARD_PIN = 0;
static const uint8_t BUTTON_BACK_PIN    = 1;

// Status LED (set 255 to disable)
static const uint8_t LED_PIN = 10;

// BLE service / characteristic UUIDs (128-bit)
static const char* SERVICE_UUID          = "7f4f1234-1234-1234-1234-123456789abc";
static const char* CHARACTERISTIC_RX_UUID   = "7f4f1235-1234-1234-1234-123456789abc"; // write commands
static const char* CHARACTERISTIC_TX_UUID   = "7f4f1236-1234-1234-1234-123456789abc"; // notify responses
static const char* CHARACTERISTIC_RENAME_UUID = "7f4f1237-1234-1234-1234-123456789abc"; // write new name

// Commands sent over BLE
static const char CMD_FORWARD  = 'F';
static const char CMD_BACK     = 'B';
static const char CMD_STOP     = 'S';
static const char CMD_RENAME_OK    = 'R'; // rename succeeded
static const char CMD_RENAME_FAIL  = 'r'; // rename failed

static const uint32_t DEBOUNCE_MS = 50;

// Keys the laptop "sees" (USB HID usage codes). Page Down / Page Up are
// what presentation clickers send: next / previous slide in PowerPoint,
// Google Slides, Keynote and Canva, and next / previous page in PDF
// viewers. Unlike the arrow keys, they don't move a selected text box
// when you are still in edit mode. Other choices:
//   0x4F Right Arrow   0x50 Left Arrow   0x2C Space   0x28 Enter
static const uint8_t KEY_FORWARD = 0x4E;  // Page Down = next slide
static const uint8_t KEY_BACK    = 0x4B;  // Page Up   = previous slide

// Holding Back this long sends KEY_BLACKOUT instead of KEY_BACK.
// "B" blacks the screen in a PowerPoint, Google Slides or Keynote slideshow
// (press again to come back). Use 0x1A ("W") for a white screen instead.
static const uint32_t LONG_PRESS_MS = 700;
static const uint8_t KEY_BLACKOUT   = 0x05;  // B

// Longest name that fits in the advertising packet next to the keyboard
// info. Longer names still work; the scan list shows the first 18 letters.
static const size_t MAX_ADVERTISED_NAME_LEN = 18;

// Hold Forward + Back together this long to forget all paired devices.
static const uint32_t RESET_HOLD_MS = 3000;

// Forward declarations
static void handleCommand(char cmd);
static void restartWithNewName();
static bool isValidDeviceName(const char* name, size_t length);
static void reportPairing(bool ok, bool bonded);
static void checkPairingReset(uint32_t now);
struct Button;
static void checkButton(Button& b, uint32_t now);

// ===========================================================================
// BLE globals
// ===========================================================================
static BLEServer* pServer = nullptr;
static BLEService* pService = nullptr;
static BLECharacteristic* pRxChar = nullptr;
static BLECharacteristic* pTxChar = nullptr;
static BLECharacteristic* pRenameChar = nullptr;

// Written by the BLE callbacks (which run in the Bluetooth task) and read in
// loop(), so they are volatile: the compiler must re-read them every time
// instead of keeping a stale copy in a register.
static volatile bool deviceConnected = false;
static volatile int connectionCount = 0;          // laptop + controller page can both be connected
static bool oldDeviceConnected = false;           // only touched in loop()
static volatile bool pendingRestart = false;
static volatile uint32_t renameRestartAt = 0;

// Device name (loaded from Preferences, mutable)
static char deviceName[32] = {0};

// Keyboard (HID) part: the laptop reads key presses from this characteristic
static BLEHIDDevice* hid = nullptr;
static BLECharacteristic* pKeyInput = nullptr;
static const uint8_t KEYBOARD_REPORT_ID = 1;

// Describes a standard keyboard to the laptop: 1 byte of modifier keys
// (Ctrl, Shift...), 1 reserved byte, then up to 6 keys held at once.
static const uint8_t HID_REPORT_MAP[] = {
  0x05, 0x01,        // Usage Page (Generic Desktop)
  0x09, 0x06,        // Usage (Keyboard)
  0xA1, 0x01,        // Collection (Application)
  0x85, KEYBOARD_REPORT_ID, //   Report ID (1)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0xE0,        //   Usage Minimum (Left Control)
  0x29, 0xE7,        //   Usage Maximum (Right GUI)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x01,        //   Logical Maximum (1)
  0x75, 0x01,        //   Report Size (1)
  0x95, 0x08,        //   Report Count (8)
  0x81, 0x02,        //   Input (Data, Variable, Absolute): modifier bits
  0x95, 0x01,        //   Report Count (1)
  0x75, 0x08,        //   Report Size (8)
  0x81, 0x01,        //   Input (Constant): reserved byte
  0x95, 0x06,        //   Report Count (6)
  0x75, 0x08,        //   Report Size (8)
  0x15, 0x00,        //   Logical Minimum (0)
  0x25, 0x65,        //   Logical Maximum (101)
  0x05, 0x07,        //   Usage Page (Keyboard/Keypad)
  0x19, 0x00,        //   Usage Minimum (0)
  0x29, 0x65,        //   Usage Maximum (101)
  0x81, 0x00,        //   Input (Data, Array): the keys
  0xC0               // End Collection
};

// When both buttons started being held together (0 = not held)
static uint32_t bothHeldSince = 0;

// Preferences (NVS)
static Preferences preferences;

// ===========================================================================
// Button state
// ===========================================================================
struct Button {
  uint8_t pin;
  char cmd;
  const char* name;
  bool hasLongPress;          // Back: act on release, or after LONG_PRESS_MS
  uint32_t lastDebounceTime;
  int lastState;
  int currentState;
  uint32_t pressedAt;         // when the (debounced) press started
  bool longDone;              // long-press action already sent for this press
  bool partOfCombo;           // other button was down too: skip this press
};

Button btnForward = {BUTTON_FORWARD_PIN, CMD_FORWARD, "FORWARD", false, 0, HIGH, HIGH, 0, false, false};
Button btnBack    = {BUTTON_BACK_PIN,    CMD_BACK,    "BACK",    true,  0, HIGH, HIGH, 0, false, false};

// ===========================================================================
// BLE server callbacks
// ===========================================================================
class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* s) override {
    (void)s;
    connectionCount = connectionCount + 1;
    deviceConnected = true;
    if (LED_PIN != 255) digitalWrite(LED_PIN, HIGH);
    Serial.println("[BLE] Client connected");
    // Keep advertising, so the controller page can still connect while the
    // laptop is connected as a keyboard.
    BLEDevice::startAdvertising();
  }
  void onDisconnect(BLEServer* s) override {
    (void)s;
    if (connectionCount > 0) connectionCount = connectionCount - 1;
    deviceConnected = connectionCount > 0;
    if (!deviceConnected && LED_PIN != 255) digitalWrite(LED_PIN, LOW);
    Serial.println("[BLE] Client disconnected");
  }
};

// ===========================================================================
// BLE security / pairing callbacks ("Just Works": no PIN)
//
// The board has no screen or keypad, so pairing needs no PIN. The link is
// still encrypted, and the laptop saves the pairing (bonding) so it
// reconnects by itself next time.
// ===========================================================================
class SecurityCallbacks : public BLESecurityCallbacks {
  uint32_t onPassKeyRequest() override { return 0; }
  void onPassKeyNotify(uint32_t pass_key) override { (void)pass_key; }
  bool onSecurityRequest() override { return true; }
  bool onConfirmPIN(uint32_t pin) override { (void)pin; return true; }
  bool onAuthorizationRequest(uint16_t connHandle, uint16_t attrHandle, bool isRead) override {
    (void)connHandle; (void)attrHandle; (void)isRead;
    return true;
  }
#if defined(CONFIG_NIMBLE_ENABLED)
  void onAuthenticationComplete(ble_gap_conn_desc* desc) override {
    // "authenticated" stays 0 with Just Works (no PIN), so only check encryption
    reportPairing(desc->sec_state.encrypted, desc->sec_state.bonded);
  }
#elif defined(CONFIG_BLUEDROID_ENABLED)
  void onAuthenticationComplete(esp_ble_auth_cmpl_t desc) override {
    reportPairing(desc.success, desc.success);
  }
#endif
};

static void reportPairing(bool ok, bool bonded) {
  if (ok) {
    Serial.println(bonded ? "[PAIR] Paired and remembered" : "[PAIR] Paired (not remembered)");
  } else {
    Serial.println("[PAIR] Pairing failed or cancelled");
  }
}

// ===========================================================================
// RX characteristic callbacks (host writes commands to the ESP32)
// ===========================================================================
class RxCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    String value = c->getValue();
    if (value.length() == 0) return;
    char cmd = value[0];
    Serial.print("[BLE] RX command: ");
    Serial.println(cmd);
    handleCommand(cmd);

    // Echo back so the host knows the command was received
    if (pTxChar && deviceConnected) {
      pTxChar->setValue((const uint8_t*)&cmd, 1);
      pTxChar->notify();
    }
  }
};

static void handleCommand(char cmd) {
  switch (cmd) {
    case CMD_FORWARD: Serial.println("[ACTION] FORWARD");  break;
    case CMD_BACK:    Serial.println("[ACTION] BACK");     break;
    case CMD_STOP:    Serial.println("[ACTION] STOP");     break;
    default:
      Serial.print("[ACTION] Unknown command: ");
      Serial.println(cmd);
  }
}

// ===========================================================================
// Rename characteristic callbacks (host writes a new device name)
// ===========================================================================
class RenameCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    String value = c->getValue();
    if (value.length() == 0 || value.length() > MAX_DEVICE_NAME_LEN) {
      Serial.println("[RENAME] Invalid name length");
      if (pTxChar && deviceConnected) {
        char fail = CMD_RENAME_FAIL;
        pTxChar->setValue((const uint8_t*)&fail, 1);
        pTxChar->notify();
      }
      return;
    }

    // Copy into a null-terminated char buffer
    char newName[32] = {0};
    value.toCharArray(newName, sizeof(newName));
    if (!isValidDeviceName(newName, value.length())) {
      Serial.println("[RENAME] Invalid device name");
      if (pTxChar && deviceConnected) {
        char fail = CMD_RENAME_FAIL;
        pTxChar->setValue((const uint8_t*)&fail, 1);
        pTxChar->notify();
      }
      return;
    }

    // Store in Preferences (NVS) so it survives reboot
    preferences.begin(PREF_NAMESPACE, false);  // false = read/write
    const bool saved = preferences.putString(PREF_KEY_NAME, newName) == value.length();
    preferences.end();
    if (!saved) {
      Serial.println("[RENAME] Failed to store name");
      if (pTxChar && deviceConnected) {
        char fail = CMD_RENAME_FAIL;
        pTxChar->setValue((const uint8_t*)&fail, 1);
        pTxChar->notify();
      }
      return;
    }

    // Update in-memory name
    strncpy(deviceName, newName, sizeof(deviceName) - 1);
    deviceName[sizeof(deviceName) - 1] = '\0';

    Serial.print("[RENAME] New name: ");
    Serial.println(deviceName);

    // Confirm to host, then schedule advertising restart with new name
    if (pTxChar && deviceConnected) {
      char ok = CMD_RENAME_OK;
      pTxChar->setValue((const uint8_t*)&ok, 1);
      pTxChar->notify();
    }

    renameRestartAt = millis() + 750;  // set the time first...
    pendingRestart = true;             // ...then the flag loop() checks
  }
};

// ===========================================================================
// Helpers
// ===========================================================================
static void sendNotify(char cmd) {
  if (!deviceConnected || !pTxChar) return;
  pTxChar->setValue((const uint8_t*)&cmd, 1);
  pTxChar->notify();
  Serial.print("[BLE] TX notify: ");
  Serial.println(cmd);
}

static void blinkLED(uint8_t times, uint16_t ms) {
  if (LED_PIN == 255) return;
  for (uint8_t i = 0; i < times; i++) {
    digitalWrite(LED_PIN, HIGH);
    delay(ms);
    digitalWrite(LED_PIN, LOW);
    if (i + 1 < times) delay(ms);
  }
  // LED stays solid while a client is connected
  digitalWrite(LED_PIN, deviceConnected ? HIGH : LOW);
}

static bool isValidDeviceName(const char* name, size_t length) {
  if (!name || length == 0 || length > MAX_DEVICE_NAME_LEN) return false;
  if (name[0] == ' ' || name[length - 1] == ' ') return false;
  for (size_t i = 0; i < length; ++i) {
    const unsigned char ch = static_cast<unsigned char>(name[i]);
    if (ch < 32 || ch > 126) return false;
  }
  return true;
}

// "Type" one key on the laptop: send it pressed, then released.
static void sendKey(uint8_t key) {
  if (!deviceConnected || !pKeyInput) return;
  uint8_t report[8] = {0, 0, key, 0, 0, 0, 0, 0};
  pKeyInput->setValue(report, sizeof(report));
  pKeyInput->notify();
  delay(8);
  uint8_t released[8] = {0};
  pKeyInput->setValue(released, sizeof(released));
  pKeyInput->notify();
}

// Forget every paired phone/computer, then restart.
static void forgetPairedDevices() {
  Serial.println("[PAIR] Forgetting all paired devices");
#if defined(CONFIG_NIMBLE_ENABLED)
  ble_store_clear();
#elif defined(CONFIG_BLUEDROID_ENABLED)
  int count = esp_ble_get_bond_device_num();
  if (count > 0) {
    esp_ble_bond_dev_t* list = (esp_ble_bond_dev_t*)malloc(sizeof(esp_ble_bond_dev_t) * count);
    if (list) {
      esp_ble_get_bond_device_list(&count, list);
      for (int i = 0; i < count; i++) esp_ble_remove_bond_device(list[i].bd_addr);
      free(list);
    }
  }
#endif
  blinkLED(5, 60);
  Serial.println("[PAIR] Done. Restarting; remove the old pairing from your phone's Bluetooth settings");
  delay(100);
  ESP.restart();
}

// Watch for Forward + Back held together for RESET_HOLD_MS.
static void checkPairingReset(uint32_t now) {
  const bool both = digitalRead(BUTTON_FORWARD_PIN) == LOW && digitalRead(BUTTON_BACK_PIN) == LOW;
  if (!both) {
    bothHeldSince = 0;
    return;
  }
  if (bothHeldSince == 0) {
    bothHeldSince = now ? now : 1;
    return;
  }
  if (now - bothHeldSince >= RESET_HOLD_MS) {
    bothHeldSince = 0;
    forgetPairedDevices();
  }
}

// Restart the device so it boots with the new BLE name.
static void restartWithNewName() {
  Serial.print("[BLE] Restarting with new name: ");
  Serial.println(deviceName);
  delay(100);
  ESP.restart();
}

// ===========================================================================
// setup
// ===========================================================================
void setup() {
  Serial.begin(115200);

  if (LED_PIN != 255) {
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(LED_PIN, LOW);
  }

  pinMode(BUTTON_FORWARD_PIN, INPUT_PULLUP);
  pinMode(BUTTON_BACK_PIN,    INPUT_PULLUP);

  // --- Load device name from Preferences (NVS) ---
  preferences.begin(PREF_NAMESPACE, true);  // true = read-only
  String savedName = preferences.getString(PREF_KEY_NAME, DEFAULT_DEVICE_NAME);
  preferences.end();
  if (isValidDeviceName(savedName.c_str(), savedName.length())) {
    savedName.toCharArray(deviceName, sizeof(deviceName));
  } else {
    strncpy(deviceName, DEFAULT_DEVICE_NAME, sizeof(deviceName) - 1);
    deviceName[sizeof(deviceName) - 1] = '\0';
  }

  Serial.println();
  Serial.println("=== ArduinoRemote (ESP32-C3) ===");
  Serial.print("Device name: ");
  Serial.println(deviceName);

  // --- BLE ---
  BLEDevice::init(deviceName);
  BLEDevice::setMTU(247);

  // --- Pairing: no PIN ("Just Works"), encrypted, remembered ---
  BLESecurity* security = new BLESecurity();
  security->setCapability(ESP_IO_CAP_NONE);           // no screen, no keypad
  security->setAuthenticationMode(true, false, true); // bond, no PIN, Secure Connections

  BLEDevice::setSecurityCallbacks(new SecurityCallbacks());
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());

  pService = pServer->createService(SERVICE_UUID);

  // RX: host writes commands ('F' forward, 'B' back, 'S' stop)
  pRxChar = pService->createCharacteristic(
      CHARACTERISTIC_RX_UUID,
      BLECharacteristic::PROPERTY_WRITE |
      BLECharacteristic::PROPERTY_WRITE_NR);
  pRxChar->setCallbacks(new RxCallbacks());

  // TX: ESP32 notifies host of button presses / echoes / rename status
  pTxChar = pService->createCharacteristic(
      CHARACTERISTIC_TX_UUID,
      BLECharacteristic::PROPERTY_NOTIFY);
#if !defined(CONFIG_NIMBLE_ENABLED)
  // Bluedroid (older cores) needs the CCCD added by hand; NimBLE adds it itself.
  pTxChar->addDescriptor(new BLE2902());
#endif

  // RN: host writes a new device name to rename the BLE device
  pRenameChar = pService->createCharacteristic(
      CHARACTERISTIC_RENAME_UUID,
      BLECharacteristic::PROPERTY_WRITE |
      BLECharacteristic::PROPERTY_WRITE_NR);
  pRenameChar->setCallbacks(new RenameCallbacks());

  pService->start();

  // --- Keyboard (HID over GATT): what makes it pair like a normal keyboard ---
  hid = new BLEHIDDevice(pServer);
  pKeyInput = hid->inputReport(KEYBOARD_REPORT_ID);
  hid->manufacturer();
  hid->manufacturer(String("ArduinoRemote"));
  hid->pnp(0x02, 0xE502, 0xA111, 0x0210);   // ID numbers the laptop shows; any values work
  hid->hidInfo(0x00, 0x01);                 // country 0, "remote wake" supported
  hid->reportMap((uint8_t*)HID_REPORT_MAP, sizeof(HID_REPORT_MAP));
  hid->startServices();
  hid->setBatteryLevel(100);

  // --- Advertising: tell laptops "I'm a keyboard called <name>" ---
  // One advertising packet holds 31 bytes. Flags (3) + appearance (4) +
  // keyboard service (4) leave room for an 18-letter name.
  BLEAdvertisementData advData;
  advData.setFlags(0x06);                         // discoverable, BLE only
  advData.setAppearance(HID_KEYBOARD);            // laptop shows a keyboard icon
  advData.setCompleteServices(BLEUUID((uint16_t)0x1812));  // HID service
  if (strlen(deviceName) <= MAX_ADVERTISED_NAME_LEN) {
    advData.setName(deviceName);
  } else {
    advData.setShortName(String(deviceName).substring(0, MAX_ADVERTISED_NAME_LEN));
  }

  // Scan response (a second 31-byte packet): our own service, so the
  // controller page can find the board.
  BLEAdvertisementData scanData;
  scanData.setCompleteServices(BLEUUID(String(SERVICE_UUID)));

  BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->setAdvertisementData(advData);
  pAdvertising->setScanResponseData(scanData);
  pAdvertising->setMinInterval(0x20);
  pAdvertising->setMaxInterval(0x40);
  pAdvertising->setMinPreferred(0x06);  // helps iOS connect
  BLEDevice::startAdvertising();

  Serial.print("BLE advertising started. Connect to ");
  Serial.println(deviceName);
  Serial.println("On your laptop: Bluetooth settings > Add device > pick it. No PIN needed.");
  blinkLED(2, 150);
}

// ===========================================================================
// loop
// ===========================================================================
void loop() {
  // Restart advertising after a client disconnects
  if (!deviceConnected && oldDeviceConnected) {
    delay(500);
    pServer->startAdvertising();
    Serial.println("Advertising restarted");
    oldDeviceConnected = deviceConnected;
  }
  if (deviceConnected && !oldDeviceConnected) {
    oldDeviceConnected = deviceConnected;
  }

  // Restart the device with a new name after a rename
  if (pendingRestart && (int32_t)(millis() - renameRestartAt) >= 0) {
    pendingRestart = false;
    restartWithNewName();
  }

  // Scan buttons with debounce
  uint32_t now = millis();
  checkPairingReset(now);
  checkButton(btnForward, now);
  checkButton(btnBack, now);

  delay(10);
}

// Read one button, debounced, active LOW
// A normal (short) press: tell the phone, type the key, blink.
static void shortPress(Button& b) {
  Serial.print("[BUTTON] ");
  Serial.println(b.name);
  sendNotify(b.cmd);
  sendKey(b.cmd == CMD_FORWARD ? KEY_FORWARD : KEY_BACK);
  handleCommand(b.cmd);
  blinkLED(1, 80);
}

// Read one button, debounced, active LOW.
//   Forward: acts the moment it's pressed (fastest for "next slide").
//   Back:    a tap acts when released; held for LONG_PRESS_MS it sends the
//            blackout key instead, once. If the other button is pressed at
//            the same time (the reset gesture), Back does nothing.
static void checkButton(Button& b, uint32_t now) {
  int reading = digitalRead(b.pin);  // LOW = pressed
  Button& other = (&b == &btnForward) ? btnBack : btnForward;

  if (reading != b.lastState) {
    b.lastDebounceTime = now;
  }

  if ((now - b.lastDebounceTime) > DEBOUNCE_MS && reading != b.currentState) {
    b.currentState = reading;
    if (b.currentState == LOW) {                     // just pressed
      b.pressedAt = now;
      b.longDone = false;
      b.partOfCombo = digitalRead(other.pin) == LOW;
      if (!b.hasLongPress) shortPress(b);
    } else if (b.hasLongPress && !b.longDone && !b.partOfCombo) {
      shortPress(b);                                 // released after a tap
    }
  }

  if (b.hasLongPress && b.currentState == LOW) {
    if (digitalRead(other.pin) == LOW) b.partOfCombo = true;
    if (!b.longDone && !b.partOfCombo && now - b.pressedAt >= LONG_PRESS_MS) {
      b.longDone = true;
      Serial.print("[BUTTON] ");
      Serial.print(b.name);
      Serial.println(" (hold): blackout");
      sendKey(KEY_BLACKOUT);
      blinkLED(2, 60);
    }
  }

  b.lastState = reading;
}

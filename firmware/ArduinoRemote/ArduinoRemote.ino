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
 * Pairing (secure, with a PIN):
 *   - The first time a phone or computer sends a command, it asks for a
 *     6-digit PIN. The PIN is printed on Serial Monitor at every boot.
 *   - After that the device is remembered ("bonded"): no PIN next time.
 *   - Commands and renames only work over a paired, encrypted link, so a
 *     stranger nearby can't drive or rename your remote.
 *   - Hold Forward + Back together for 3 seconds to forget every paired
 *     device and make a new PIN (the LED flashes fast, then it restarts).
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

static const char CMD_PING     = '?'; // harmless command the controller sends to start pairing

static const uint32_t DEBOUNCE_MS = 50;

// Pairing PIN. 0 = make a random 6-digit PIN on first boot and keep it in
// flash (it's printed on Serial Monitor at every boot). Or set your own,
// e.g. 482913. Don't use 123456: everyone tries that first.
static const uint32_t PAIRING_PIN = 0;
static const char* PREF_KEY_PIN = "pin";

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
static bool oldDeviceConnected = false;           // only touched in loop()
static volatile bool pendingRestart = false;
static volatile uint32_t renameRestartAt = 0;

// Device name (loaded from Preferences, mutable)
static char deviceName[32] = {0};

// Pairing PIN in use (see PAIRING_PIN above)
static uint32_t pairingPin = 0;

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
  uint32_t lastDebounceTime;
  int lastState;
  int currentState;
};

Button btnForward = {BUTTON_FORWARD_PIN, CMD_FORWARD, "FORWARD", 0, HIGH, HIGH};
Button btnBack    = {BUTTON_BACK_PIN,    CMD_BACK,    "BACK",    0, HIGH, HIGH};

// ===========================================================================
// BLE server callbacks
// ===========================================================================
class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* s) override {
    (void)s;
    deviceConnected = true;
    if (LED_PIN != 255) digitalWrite(LED_PIN, HIGH);
    Serial.println("[BLE] Client connected");
  }
  void onDisconnect(BLEServer* s) override {
    (void)s;
    deviceConnected = false;
    if (LED_PIN != 255) digitalWrite(LED_PIN, LOW);
    Serial.println("[BLE] Client disconnected");
  }
};

// ===========================================================================
// BLE security / pairing callbacks (PIN pairing)
//
// The board "displays" the PIN (on Serial Monitor) and the phone types it in.
// In Bluetooth terms: the board is DisplayOnly, pairing is Passkey Entry with
// MITM protection and Secure Connections, and the result is bonded (saved).
// ===========================================================================
class SecurityCallbacks : public BLESecurityCallbacks {
  uint32_t onPassKeyRequest() override {
    return pairingPin;
  }
  void onPassKeyNotify(uint32_t pass_key) override {
    Serial.printf("[PAIR] Enter PIN %06lu on your device\n", (unsigned long)pass_key);
  }
  bool onSecurityRequest() override {
    return true;
  }
  bool onConfirmPIN(uint32_t pin) override {
    (void)pin;
    return false;   // we use a typed PIN, never "do these numbers match?"
  }
  bool onAuthorizationRequest(uint16_t connHandle, uint16_t attrHandle, bool isRead) override {
    (void)connHandle; (void)attrHandle; (void)isRead;
    return true;    // encryption + PIN already protect the characteristics
  }
#if defined(CONFIG_NIMBLE_ENABLED)
  void onAuthenticationComplete(ble_gap_conn_desc* desc) override {
    reportPairing(desc->sec_state.encrypted && desc->sec_state.authenticated,
                  desc->sec_state.bonded);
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
    Serial.println("[PAIR] Pairing failed (wrong PIN or cancelled)");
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
    case CMD_PING:    Serial.println("[BLE] Ping: link is paired"); break;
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

// Use PAIRING_PIN, or the PIN saved in flash, or make and save a new one.
static uint32_t loadOrCreatePin() {
  if (PAIRING_PIN >= 1 && PAIRING_PIN <= 999999) return PAIRING_PIN;
  preferences.begin(PREF_NAMESPACE, false);
  uint32_t pin = preferences.getUInt(PREF_KEY_PIN, 0);
  if (pin < 100000 || pin > 999999) {
    pin = (uint32_t)random(100000, 1000000);   // hardware random number
    preferences.putUInt(PREF_KEY_PIN, pin);
  }
  preferences.end();
  return pin;
}

// Forget every paired phone/computer and the saved PIN, then restart.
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
  preferences.begin(PREF_NAMESPACE, false);
  preferences.remove(PREF_KEY_PIN);   // a new random PIN is made on the next boot
  preferences.end();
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

  // --- Pairing: PIN entry, protected against eavesdroppers, remembered ---
  pairingPin = loadOrCreatePin();
  BLESecurity* security = new BLESecurity();
  security->setPassKey(true, pairingPin);         // fixed PIN the phone must type
  security->setCapability(ESP_IO_CAP_OUT);        // board "shows" the PIN (Serial)
  security->setAuthenticationMode(true, true, true);  // bond, MITM, Secure Connections
  BLESecurity::setForceAuthentication(false);     // pair when a command is first sent
  Serial.printf("Pairing PIN: %06lu  (your phone asks for it the first time)\n",
                (unsigned long)pairingPin);

  BLEDevice::setSecurityCallbacks(new SecurityCallbacks());
  pServer = BLEDevice::createServer();
  pServer->setCallbacks(new ServerCallbacks());

  pService = pServer->createService(SERVICE_UUID);

  // RX: host writes commands ('F' forward, 'B' back, 'S' stop)
  // Writes need a paired, encrypted link. NimBLE (ESP32-C3) reads the
  // *_ENC/*_AUTHEN properties; Bluedroid (classic ESP32) reads the access
  // permissions. Setting both works on either.
  pRxChar = pService->createCharacteristic(
      CHARACTERISTIC_RX_UUID,
      BLECharacteristic::PROPERTY_WRITE |
      BLECharacteristic::PROPERTY_WRITE_NR |
      BLECharacteristic::PROPERTY_WRITE_ENC |
      BLECharacteristic::PROPERTY_WRITE_AUTHEN);
  pRxChar->setAccessPermissions(ESP_GATT_PERM_WRITE_ENC_MITM);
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
      BLECharacteristic::PROPERTY_WRITE_NR |
      BLECharacteristic::PROPERTY_WRITE_ENC |
      BLECharacteristic::PROPERTY_WRITE_AUTHEN);
  pRenameChar->setAccessPermissions(ESP_GATT_PERM_WRITE_ENC_MITM);
  pRenameChar->setCallbacks(new RenameCallbacks());

  pService->start();

  // --- Explicit advertisement data so the device NAME shows in the Bluetooth menu ---
  BLEAdvertisementData advData;
  advData.setFlags(0x06);  // General discoverable + BR/EDR not supported
  advData.setName(deviceName);  // <-- this makes the name appear in the scan list
  advData.setCompleteServices(BLEUUID(String(SERVICE_UUID)));

  BLEAdvertisementData scanData;
  scanData.setName(deviceName);  // name also in scan response (Windows reads this)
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
static void checkButton(Button& b, uint32_t now) {
  int reading = digitalRead(b.pin);  // LOW = pressed

  if (reading != b.lastState) {
    b.lastDebounceTime = now;
  }

  if ((now - b.lastDebounceTime) > DEBOUNCE_MS) {
    if (reading != b.currentState) {
      b.currentState = reading;
      if (b.currentState == LOW) {
        Serial.print("[BUTTON] ");
        Serial.println(b.name);
        sendNotify(b.cmd);
        handleCommand(b.cmd);
        blinkLED(1, 80);
      }
    }
  }

  b.lastState = reading;
}

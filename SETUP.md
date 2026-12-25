# Quick setup: from parts to a working remote in about 20 minutes

This is the shortest path to a working ArduinoRemote. Each step says what to do and
what you should see, so you know it worked before you move on.

## 0. What you need

| Part | Qty | Notes |
|---|---|---|
| ESP32-C3 SuperMini | 1 | Get one with the pin headers already soldered if you don't want to solder |
| 6 mm tactile push button | 2 | Forward and Back |
| 220 ohm resistor + 5 mm LED | 1 each | Optional status light |
| Breadboard + jumper wires | 1 set | |
| USB-C data cable | 1 | Some cheap cables only charge. If your computer never sees the board, try another cable |

A priced Thai shop list is at the end.

## 1. Arduino IDE: add the ESP32 boards (one time)

1. **File > Preferences > Additional boards manager URLs**, add:
   `https://espressif.github.io/arduino-esp32/package_esp32_index.json`
2. **Tools > Board > Boards Manager**, search `esp32` (by Espressif), pick version **3.3.10**, Install.
   Don't take 4.x: it removed the BLE library this sketch uses, so it won't compile.

> Windows tip: keep the sketch in a folder whose path is plain English letters, e.g. `C:\code\ArduinoRemote`.
> A path with non-English characters (some OneDrive folders have them) breaks the compiler.

## 2. Pick the right board settings

| Setting (Tools menu) | Value | Why |
|---|---|---|
| Board | **MakerGO ESP32 C3 SuperMini** | Matches the SuperMini's pins |
| USB CDC On Boot | **Enabled** | Without it, Serial Monitor shows nothing on the C3 (the C3 talks over its own USB, not a separate chip) |
| Port | the new COM port that appears when you plug the board in | |

If you pick **ESP32C3 Dev Module** instead, you must turn **USB CDC On Boot** on yourself; it starts off.

## 3. Upload before you wire anything

Open `firmware/ArduinoRemote/ArduinoRemote.ino` and click **Upload**.

**If upload fails** ("No serial data received", "port busy", or the port disappears):
put the board in download mode by hand:
1. Hold the **BOOT** button on the SuperMini.
2. Tap **RESET** (RST) once.
3. Let go of BOOT. Upload again.
4. After it finishes, tap RESET once so the new program starts.

The reason behind this is that a new or crashed C3 sometimes isn't listening on USB, and BOOT forces it into the "waiting for new code" mode.

**What you should see:** open Serial Monitor at **115200** baud and tap RESET:
```
=== ArduinoRemote (ESP32-C3) ===
Device name: ArduinoRemote
Pairing PIN: 482913  (your phone asks for it the first time)   <- yours will be different
BLE advertising started. Connect to ArduinoRemote
```
Write down the **Pairing PIN**: your board makes its own random one the first time it starts and keeps it.
(Want a PIN you choose? Set `PAIRING_PIN` near the top of the sketch.)

## 4. Pair and test Bluetooth before wiring buttons

1. On a phone or laptop, open the controller page in **Chrome or Edge** (`docs/controller.html` on your GitHub Pages site).
   iPhone Safari has no Web Bluetooth; on iPhone use the free **nRF Connect** app instead.
2. Tap **Connect**, pick `ArduinoRemote`.
3. Your phone or computer asks for a PIN. Type the **Pairing PIN** from Serial Monitor.
   Serial Monitor prints `[PAIR] Paired and remembered`, and the page says "Connected".
4. Tap **Forward**. Serial Monitor should print `[BLE] RX command: F` then `[ACTION] FORWARD`.

Next time you connect from the same device, there's no PIN: it's remembered.

**Why a PIN?** Without one, anyone nearby with a phone could connect and press your buttons or rename the
remote. With a PIN, the link is encrypted and only devices you paired can send commands.

**Start over** (new phone, forgot the PIN, pairing stuck): hold **Forward + Back** together for 3 seconds.
The LED flashes fast, the board forgets every paired device, makes a new PIN and restarts.
Then remove `ArduinoRemote` from your phone's Bluetooth settings too, or it will try the old pairing and fail.

If that works, the radio, firmware and page are all good. Anything that goes wrong after this is wiring.

## 5. Wire it

Each button sits across the middle gap of the breadboard. One leg goes to the GPIO, the other to GND.

| SuperMini pin | Goes to |
|---|---|
| GPIO 0 | Forward button, other leg to GND |
| GPIO 1 | Back button, other leg to GND |
| GPIO 10 | 220 ohm resistor, then LED long leg (+); LED short leg to GND |
| GND | the breadboard's GND rail |

No pull-up resistors needed: the code turns on the chip's own (`INPUT_PULLUP`), so the pin reads HIGH
until you press, and LOW while pressed.

Quick check without buttons: touch a jumper wire from GPIO 0 to GND. That is exactly what a button press does.

**What you should see:** pressing Forward prints `[BUTTON] FORWARD`, the LED blinks, and the controller page
shows "Board button: FORWARD" in its log.

Don't move the buttons to GPIO 2, 8 or 9. Those pins decide how the chip boots, and GPIO 9 is the BOOT button.

## 6. Troubleshooting table

| What happens | Most likely cause | Fix |
|---|---|---|
| No COM port appears | Charge-only cable | Try another USB-C cable |
| Upload fails | Board not in download mode | BOOT + RESET trick in step 3 |
| Serial Monitor blank | USB CDC On Boot is off, or wrong baud | Enable it, set 115200, re-upload |
| Compile error about `BLEDevice.h` or `BLESecurity` | ESP32 core 4.x installed | Boards Manager: install 3.3.10 |
| Page says "HTTPS required" | Opened the file straight from disk | Use the GitHub Pages link, or run `python -m http.server` in `docs/` and open `localhost:8000/controller.html` |
| Device not in the picker | Old pairing cached | Forget the device in OS Bluetooth settings, tap RESET, scan again |
| "Pairing failed" every time | Wrong PIN, or the phone still has an old pairing after you reset the board | Check the PIN in Serial Monitor; remove `ArduinoRemote` from the phone's Bluetooth settings; connect again |
| No PIN prompt, and commands do nothing | Phone paired with an old PIN before you reset the board | Remove `ArduinoRemote` from the phone's Bluetooth settings, then connect again |
| Lost the PIN, no USB cable handy | The PIN only shows on Serial Monitor | Hold Forward + Back 3 s to reset, then read the new PIN over USB |
| Button does nothing | Both legs on the same side of the button | Turn the button 90 degrees so it bridges the gap |

## 7. arduino-cli (optional, same thing from a terminal)

```bash
URL=https://espressif.github.io/arduino-esp32/package_esp32_index.json
arduino-cli core update-index --additional-urls $URL
arduino-cli core install esp32:esp32@3.3.10 --additional-urls $URL
arduino-cli compile --fqbn esp32:esp32:makergo_c3_supermini firmware/ArduinoRemote
arduino-cli upload  -p COM3 --fqbn esp32:esp32:makergo_c3_supermini firmware/ArduinoRemote
arduino-cli monitor -p COM3 -c baudrate=115200
```

## Parts in Thailand

Prices read from the shop pages on 24 Dec 2026; check stock before you pay.

| Part | Shop | Price |
|---|---|---|
| ESP32-C3 SuperMini, headers already soldered | Cybertice | 125 baht |
| ESP32-C3 SuperMini (headers may be loose) | mcucity, item M4437 | 80 baht |
| 2 tactile buttons, 220 ohm resistor, 5 mm LED, jumper wires | any of the same shops | about 30 to 60 baht (not checked) |
| Half-size breadboard | any of the same shops | about 40 baht (not checked) |

If you already have a SuperMini and a breadboard from your other projects, you only need the buttons, LED and resistor.

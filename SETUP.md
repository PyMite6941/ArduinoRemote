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
BLE advertising started. Connect to ArduinoRemote
On your laptop: Bluetooth settings > Add device > pick it. No PIN needed.
```

## 4. Pair it with your laptop (no PIN)

The board shows up as a Bluetooth keyboard, so pairing works like any wireless keyboard or clicker.

1. **Windows:** Settings > Bluetooth & devices > **Add device** > Bluetooth > pick `ArduinoRemote`.
   **Mac:** System Settings > Bluetooth > find `ArduinoRemote` > **Connect**.
   **Chromebook / Linux:** Bluetooth settings > pick `ArduinoRemote`.
2. That's it. No PIN, no app. Serial Monitor prints `[PAIR] Paired and remembered`.
3. Open any presentation and start the slideshow. Touch a jumper from GPIO 0 to GND: next slide.
   GPIO 1 to GND: previous slide.

The laptop remembers the remote and reconnects by itself whenever the board is on.

**Presentations:** Forward sends **Page Down** and Back sends **Page Up**, the same keys store-bought clickers send.

| App | Start the slideshow | Then |
|---|---|---|
| PowerPoint (Windows) | **F5**, or Slide Show > From Beginning | Forward / Back flip slides |
| PowerPoint (Mac) | **Cmd + Shift + Enter** | same |
| Google Slides | **Ctrl + Enter** (Mac: Cmd + Enter), or the Slideshow button | same |
| Keynote | **Option + Cmd + P**, or Play | same |
| Canva | **Present** button | same |
| PDF slides | Open full screen | next / previous page |

Click once inside the slideshow window first, so it has the keyboard. In Google Slides that matters most:
the browser tab must be the active window. Holding Forward sends one slide change, not many.

**Black screen:** hold **Back** for about 1 second. The board sends **B**, which blacks out the screen in
PowerPoint, Google Slides and Keynote, so everyone looks at you. Hold Back again to bring the slide back.
A quick tap on Back still goes to the previous slide (it acts when you let go, so it can tell a tap from a hold).
Want a white screen instead? Set `KEY_BLACKOUT = 0x1A` (W) in the sketch.

**Start over** (pair a different laptop, or pairing got stuck): hold **Forward + Back** together for 3 seconds.
The LED flashes fast, the board forgets every paired device and restarts.
Then remove `ArduinoRemote` from the laptop's Bluetooth settings too, or it will try the old pairing and fail.

**Optional, the controller page:** `docs/controller.html` in Chrome or Edge still works for testing and renaming.
Tap **Connect**, pick `ArduinoRemote`, tap **Forward**: Serial Monitor prints `[ACTION] FORWARD`.

If that works, the radio and firmware are good. Anything that goes wrong after this is wiring.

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
| Laptop says "Paired" but keys do nothing | Laptop kept an old pairing after you reset the board | Remove `ArduinoRemote` in the laptop's Bluetooth settings, hold Forward + Back 3 s on the board, pair again |
| `ArduinoRemote` not in the laptop's list | Board already connected to another laptop or phone | Turn Bluetooth off on the other device, or hold Forward + Back 3 s to start over |
| Keys repeat or stick | Very weak signal | Move closer; keep the board away from metal and the battery wires |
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

# Tests (no board needed)

These check the remote's logic on your computer, before you ever plug in an ESP32.

| Folder | What it tests | Run it |
|---|---|---|
| `firmware/` | The real `ArduinoRemote.ino`: buttons, debounce, Bluetooth commands, rename, LED | `make -C tests/firmware` |
| `controller/` | `docs/controller.html`: connect, Forward/Back, board button presses, rename | `cd tests/controller && npm ci && npm test` |

## How the firmware tests work

`tests/firmware/fakes/` holds pretend versions of `Arduino.h`, `Preferences.h` and the BLE headers.
The test file `#include`s the real sketch, so the code you flash is the code being tested.
The test then plays the world around the board:

- **Buttons:** it sets a pin LOW (pressed) or HIGH (released).
- **Time:** `millis()` is a number the test moves forward; every `delay(10)` adds 10 ms.
- **The phone:** it "connects", writes bytes to the RX or rename characteristic, and reads what the board sent back on TX.

Each test runs in its own process, so every test starts from a freshly booted board.

## How the controller tests work

`jsdom` loads the page like a browser would. A fake `navigator.bluetooth` acts like the board:
it records what the page writes and echoes commands back, and the test can "press a board button" by sending a notification.

## What these can't tell you

They don't test the real radio, real buttons or your wiring. After they pass, do the hardware check in [SETUP.md](../SETUP.md) step 4 and 5.

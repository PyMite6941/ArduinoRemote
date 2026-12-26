# Runs the firmware tests on your computer (Linux or macOS). No ESP32 needed.
CXX ?= g++
# The ESP32-C3 uses the NimBLE Bluetooth stack, so the tests build that path.
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Ifakes -Wno-unused-parameter -DCONFIG_NIMBLE_ENABLED

test: test_firmware
	./test_firmware

test_firmware: test_firmware.cpp fakes/*.h fakes/host/*.h ../../firmware/ArduinoRemote/ArduinoRemote.ino
	$(CXX) $(CXXFLAGS) -x c++ test_firmware.cpp -o $@

clean:
	rm -f test_firmware

.PHONY: test clean

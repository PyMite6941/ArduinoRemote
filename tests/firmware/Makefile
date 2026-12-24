# Runs the firmware tests on your computer (Linux or macOS). No ESP32 needed.
CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Ifakes -Wno-unused-parameter

test: test_firmware
	./test_firmware

test_firmware: test_firmware.cpp fakes/*.h ../../firmware/ArduinoRemote/ArduinoRemote.ino
	$(CXX) $(CXXFLAGS) -x c++ test_firmware.cpp -o $@

clean:
	rm -f test_firmware

.PHONY: test clean

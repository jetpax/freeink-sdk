#pragma once

#if defined(ARDUINO)
#error "FreeInk's ESP-IDF Arduino shim must not be built with arduino-esp32; use the real core's headers."
#endif

// FreeInk SDK — the slice of Arduino's Wire FreeInk uses, on ESP-IDF's i2c_master driver
// (idf/src/WireIdf.cpp, which says how the bus is shared). A build whose display path needs
// no I2C can leave that file out: this one alone lets the board headers compile.

#include <Arduino.h>

class TwoWire {
 public:
  bool begin(int sda = -1, int scl = -1, uint32_t frequency = 0);
  void setTimeOut(uint16_t timeoutMs);
  void beginTransmission(uint8_t address);
  size_t write(uint8_t data);
  uint8_t endTransmission(bool sendStop = true);
  uint8_t requestFrom(uint8_t address, uint8_t quantity, uint8_t sendStop = true);
  int read();

 private:
  bool transfer(uint8_t address, uint8_t* rx, size_t rxLength);

  uint8_t _tx[32] = {};
  uint8_t _rx[32] = {};
  uint8_t _txLength = 0, _rxLength = 0, _rxIndex = 0;
  uint8_t _address = 0;
  bool _held = false, _overflow = false;
  uint32_t _hz = 400000;
  uint16_t _timeoutMs = 50;
};
extern TwoWire Wire;

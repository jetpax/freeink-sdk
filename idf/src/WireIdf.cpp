// FreeInk SDK — Arduino Wire on ESP-IDF's i2c_master driver (see idf/include/Wire.h).
//
// The bus on port 0 is shared with whoever opened it: another driver in the firmware, or
// MicroPython. begin() opens it only when nobody has. A device is attached for one transfer
// and let go again, because i2c_del_master_bus() refuses a bus with a device on it, and an
// owner that re-creates its bus would then fail.
//
// Like Arduino's, a transfer is held in this object between calls, so callers on two tasks
// need a lock around the whole of one (freeink::I2cBusLock).

#include <Wire.h>
#include <driver/i2c_master.h>
#include <esp_log.h>

static const char* TAG = "freeink-wire";
static constexpr i2c_port_num_t kPort = I2C_NUM_0;

TwoWire Wire;

namespace {

bool busHandle(i2c_master_bus_handle_t& bus) {
  // Asked every time: the owner may have re-created it
  return i2c_master_get_bus_handle(kPort, &bus) == ESP_OK && bus != nullptr;
}

}  // namespace

bool TwoWire::begin(int sda, int scl, uint32_t frequency) {
  if (frequency) _hz = frequency;
  // Quietly: a bus nobody has opened yet is an error to ESP-IDF, and logged as one
  const esp_log_level_t level = esp_log_level_get("i2c.master");
  esp_log_level_set("i2c.master", ESP_LOG_NONE);
  i2c_master_bus_handle_t bus = nullptr;
  const bool open = busHandle(bus);
  esp_log_level_set("i2c.master", level);
  if (open) return true;
  if (sda < 0 || scl < 0) return false;
  i2c_master_bus_config_t cfg = {};
  cfg.i2c_port = kPort;
  cfg.sda_io_num = static_cast<gpio_num_t>(sda);
  cfg.scl_io_num = static_cast<gpio_num_t>(scl);
  cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  cfg.glitch_ignore_cnt = 7;
  cfg.flags.enable_internal_pullup = true;
  return i2c_new_master_bus(&cfg, &bus) == ESP_OK;
}

void TwoWire::setTimeOut(uint16_t timeoutMs) { _timeoutMs = timeoutMs; }

void TwoWire::beginTransmission(uint8_t address) {
  _address = address;
  _txLength = 0;
  _overflow = false;
}

size_t TwoWire::write(uint8_t data) {
  if (_txLength >= sizeof(_tx)) {
    _overflow = true;
    return 0;
  }
  _tx[_txLength++] = data;
  return 1;
}

// With sendStop false the bytes wait for requestFrom(), which sends them and reads in one
// transfer with a repeated start. A device that isn't there is then seen by requestFrom().
uint8_t TwoWire::endTransmission(bool sendStop) {
  if (_overflow) return 1;
  if (!sendStop) {
    _held = true;
    return 0;
  }
  const bool ok = transfer(_address, nullptr, 0);
  _txLength = 0;
  return ok ? 0 : 2;
}

uint8_t TwoWire::requestFrom(uint8_t address, uint8_t quantity, uint8_t) {
  _rxLength = _rxIndex = 0;
  if (quantity > sizeof(_rx)) quantity = sizeof(_rx);
  if (!_held || address != _address) _txLength = 0;
  _held = false;
  const bool ok = quantity != 0 && transfer(address, _rx, quantity);
  _txLength = 0;
  if (ok) _rxLength = quantity;
  return _rxLength;
}

int TwoWire::read() { return _rxIndex < _rxLength ? _rx[_rxIndex++] : -1; }

bool TwoWire::transfer(uint8_t address, uint8_t* rx, size_t rxLength) {
  i2c_master_bus_handle_t bus = nullptr;
  if (!busHandle(bus)) return false;
  i2c_device_config_t cfg = {};
  cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  cfg.device_address = address;
  cfg.scl_speed_hz = _hz;
  i2c_master_dev_handle_t dev = nullptr;
  if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) return false;
  esp_err_t err = ESP_OK;
  if (rxLength && _txLength) {
    err = i2c_master_transmit_receive(dev, _tx, _txLength, rx, rxLength, _timeoutMs);
  } else if (rxLength) {
    err = i2c_master_receive(dev, rx, rxLength, _timeoutMs);
  } else if (_txLength) {
    err = i2c_master_transmit(dev, _tx, _txLength, _timeoutMs);
  } else {
    err = i2c_master_probe(bus, address, _timeoutMs);  // an empty write asks who is there
  }
  i2c_master_bus_rm_device(dev);
  return err == ESP_OK;
}

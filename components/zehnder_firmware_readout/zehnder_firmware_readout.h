#pragma once

#include "esphome/components/canbus/canbus.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "readout_core.h"
#include <vector>

namespace esphome::zehnder_firmware_readout {

class Readout : public Component {
 public:
  Readout(uint8_t target, uint8_t source) : core_(target, source, send_, report_, this) {}
  void set_parent(canbus::Canbus *parent) { parent_ = parent; }
  void setup() override {
    parent_->add_callback([this](uint32_t id, bool extended, bool rtr, const std::vector<uint8_t> &data) {
      if (data.size() > 8) return;
      Frame f{};
      f.id = id; f.extended = extended; f.rtr = rtr; f.length = data.size();
      for (size_t i = 0; i < data.size(); ++i) f.data[i] = data[i];
      core_.receive(f, millis());
    });
    core_.status();
  }
  void loop() override { core_.tick(millis()); }
  void preflight() { core_.preflight(millis()); }
  void arm() { core_.arm(millis()); }
  void enter_bootloader() { core_.enter_bootloader(millis()); }
  void prepare_read() { core_.prepare_read(millis()); }
  void start_read() { core_.start_read(millis()); }
  void advance(int window) { if (window >= 0) core_.advance(uint32_t(window), millis()); }
  void cancel() { core_.cancel(); }
  void status() { core_.status(); }
  void export_chunk(int window, int part) {
    if (window < 0 || part < 0 || !core_.mark_exported(uint32_t(window), size_t(part))) return;
    const size_t offset = size_t(part) * ReadoutCore::EXPORT_SIZE;
    const size_t remaining = core_.window_bytes() - offset;
    const size_t length = remaining < ReadoutCore::EXPORT_SIZE ? remaining : ReadoutCore::EXPORT_SIZE;
    static constexpr char HEX[] = "0123456789abcdef";
    char text[ReadoutCore::EXPORT_SIZE * 2 + 1];
    for (size_t i = 0; i < length; ++i) {
      const auto b = core_.window()[offset + i];
      text[i * 2] = HEX[b >> 4]; text[i * 2 + 1] = HEX[b & 15];
    }
    text[length * 2] = 0;
    ESP_LOGI("fw_readout", "FWCHUNK window=%d part=%d bytes=%u hex=%s", window, part, unsigned(length), text);
  }

 private:
  static bool send_(void *context, const Frame &f) {
    auto *self = static_cast<Readout *>(context);
    return self->parent_ && self->parent_->send_data(f.id, f.extended, f.rtr, f.data.data(), f.length) == canbus::ERROR_OK;
  }
  static void report_(void *, const char *text) { ESP_LOGI("fw_readout", "%s", text); }
  canbus::Canbus *parent_{};
  ReadoutCore core_;
};

}  // namespace esphome::zehnder_firmware_readout

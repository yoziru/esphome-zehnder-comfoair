#include "readout_core.h"
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

using namespace esphome::zehnder_firmware_readout;

struct Rig {
  std::vector<Frame> sent;
  std::vector<std::string> events;
  bool tx_ok{true};
  ReadoutCore core{1, 60, send, report, this};
  static bool send(void *ctx, const Frame &f) {
    auto &r = *static_cast<Rig *>(ctx);
    if (!r.tx_ok) return false;
    r.sent.push_back(f);
    return true;
  }
  static void report(void *ctx, const char *s) { static_cast<Rig *>(ctx)->events.emplace_back(s); }
  Frame reply(uint32_t value, uint8_t length = 4) {
    Frame f{};
    f.id = 0x1f800000u | (60u << 6) | 1;
    f.length = length;
    for (int i = 0; i < 4; ++i) f.data[i] = value >> (8 * i);
    return f;
  }
  void prepare(uint32_t size) {
    core.prepare_read(100);
    for (auto v : {1u, 0u, size, 65536u, 0xc0200c04u, 0x12345678u}) core.receive(reply(v), 101);
    assert(core.state() == State::READ_READY);
  }
  static std::vector<uint8_t> image(uint32_t size) {
    std::vector<uint8_t> data(size);
    for (size_t i = 0; i < size; ++i) data[i] = uint8_t(i * 37 + 19);
    const uint32_t words[]{size, 0xc0200c04, 0x12345678};
    for (int w = 0; w < 3; ++w) for (int b = 0; b < 4; ++b) data[w * 4 + b] = words[w] >> (8 * b);
    return data;
  }
  void frame(const std::vector<uint8_t> &data, size_t offset, uint32_t now) {
    Frame f{};
    f.extended = false;
    f.length = data.size() - offset >= 8 ? 8 : data.size() - offset;
    f.id = offset + f.length == data.size() ? 0x7e1 : 0x7e0;
    for (size_t i = 0; i < f.length; ++i) f.data[i] = data[offset + i];
    core.receive(f, now);
  }
  void exported() {
    for (size_t i = 0; i < (core.window_bytes() + 127) / 128; ++i) assert(core.mark_exported(core.window_index(), i));
  }
};

int main() {
  { Rig r; r.core.tick(100000); r.core.arm(1); r.core.enter_bootloader(2); r.core.start_read(3); assert(r.sent.empty()); }
  for (uint32_t size : {12u, 16u, 1012u, 1024u, 1028u, 2048u, 2308u}) {
    Rig r;
    r.prepare(size);
    assert(r.sent.size() == 6);
    r.core.start_read(200);
    r.core.receive(r.reply(0, 0), 201);
    auto data = Rig::image(size);
    std::vector<uint8_t> captured;
    for (size_t offset = 0; offset < data.size();) {
      const auto length = std::min<size_t>(1024, data.size() - offset);
      for (size_t i = 0; i < length; i += 8) r.frame(data, offset + i, 202);
      assert(r.core.state() == State::WINDOW_READY);
      assert(r.core.window_bytes() == length);
      captured.insert(captured.end(), r.core.window().begin(), r.core.window().begin() + length);
      const auto before = r.sent.size();
      r.core.advance(r.core.window_index(), 203);
      assert(r.sent.size() == before);  // Cannot resume before all parts were exported.
      r.exported();
      const auto index = r.core.window_index();
      r.core.advance(index, 204);
      assert(r.sent.size() == before + 1);
      r.core.advance(index, 205);
      assert(r.sent.size() == before + 1);
      offset += length;
    }
    assert(captured == data && r.core.state() == State::END_WAIT);
    assert(r.sent.back().data[0] == 9);
    r.core.receive(r.reply(0, 0), 206);
    assert(r.core.state() == State::COMPLETE && r.core.total() == size);
    for (const auto &f : r.sent) assert(f.extended && !f.rtr && (f.data[0] == 1 || f.data[0] == 7 || f.data[0] == 8 || f.data[0] == 9));
  }
  { Rig r; r.prepare(2048); r.core.start_read(200); auto d = Rig::image(2048);
    for (size_t n = 0; n < 1024; n += 8) r.frame(d, n, 201);
    assert(r.core.state() == State::BEGIN); r.core.receive(r.reply(0, 0), 202);
    assert(r.core.state() == State::WINDOW_READY); r.core.tick(30202);
    assert(r.core.state() == State::FAILED && r.sent.back().data[0] == 9); }
  { Rig r; r.prepare(2048); r.core.start_read(200); r.core.receive(r.reply(0, 0), 201);
    auto d = Rig::image(2048); for (size_t n = 0; n < 1024; n += 8) r.frame(d, n, 202);
    r.frame(d, 1024, 203); assert(r.core.state() == State::FAILED); }
  { Rig r; r.prepare(1028); r.core.start_read(200); r.core.receive(r.reply(0, 0), 201);
    auto f = r.reply(0); f.extended = false; f.id = 0x7e1; f.length = 8; r.core.receive(f, 202);
    assert(r.core.state() == State::FAILED); }
  { Rig r; r.core.preflight(100); auto f = r.reply(0xc0200c04); f.id = 0x1f000000u | (60u << 6) | 1;
    r.core.receive(f, 101); r.core.arm(200); r.core.enter_bootloader(201);
    assert(r.core.state() == State::ENTRY_SENT); const auto n = r.sent.size();
    r.core.prepare_read(2701); assert(r.sent.size() == n);
    r.core.prepare_read(12201); assert(r.sent.size() == n + 1); }
  { Rig r; r.core.prepare_read(100); r.core.receive(r.reply(2), 101); assert(r.core.state() == State::FAILED); }
  { Rig r; r.core.preflight(100); auto f = r.reply(0xc0200c04); f.id = 0x1f000000u | (60u << 6) | 1;
    r.core.receive(f, 101); assert(r.core.state() == State::APP_READY);
    r.core.preflight(200); assert(r.core.state() == State::APP_VERSION);
    r.core.receive(f, 201); r.core.prepare_read(300);
    assert(r.core.state() == State::METADATA && r.sent.back().id == (0x1f810000u | (1u << 6) | 60)); }
  { Rig r; r.prepare(1024); r.core.start_read(200); r.core.tick(5200);
    assert(r.core.state() == State::FAILED && r.sent.back().data[0] == 9); const auto n = r.sent.size();
    r.core.cancel(); assert(r.sent.size() == n); }
  { Rig r; r.prepare(1024); Frame f{}; f.id = 0x1f810000u | (1u << 6) | 59; f.length = 1; f.data[0] = 1;
    r.core.receive(f, 200); assert(r.core.state() == State::FAILED); }
  { Rig r; r.prepare(2048); r.core.start_read(200); r.core.receive(r.reply(0, 0), 201);
    auto f = r.reply(31, 1); f.id |= 0x8000; r.core.receive(f, 202);
    assert(r.core.state() == State::FAILED && r.sent.back().data[0] == 9); }
  std::cout << "Readout core checks passed; synthetic frames only\n";
}

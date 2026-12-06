#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace esphome::zehnder_firmware_readout {

struct Frame {
  uint32_t id{};
  bool extended{true};
  bool rtr{};
  uint8_t length{};
  std::array<uint8_t, 8> data{};
};

enum class State {
  IDLE, APP_VERSION, APP_READY, ARMED, ENTRY_SENT, METADATA, READ_READY,
  BEGIN, RECEIVING, WINDOW_READY, END_WAIT, COMPLETE, FAILED
};

class ReadoutCore {
 public:
  static constexpr size_t WINDOW_SIZE = 1024;
  static constexpr size_t EXPORT_SIZE = 128;
  static constexpr uint32_t MAX_APPLICATION_SIZE = 1024 * 1024;
  using Sender = bool (*)(void *, const Frame &);
  using Reporter = void (*)(void *, const char *);

  ReadoutCore(uint8_t target, uint8_t source, Sender sender, Reporter reporter, void *context)
      : target_(target), source_(source), sender_(sender), reporter_(reporter), context_(context) {}

  State state() const { return state_; }
  uint32_t size() const { return size_; }
  uint32_t version() const { return version_; }
  uint32_t stored_crc() const { return stored_crc_; }
  uint32_t total() const { return total_; }
  uint32_t window_index() const { return window_index_; }
  size_t window_bytes() const { return window_bytes_; }
  bool final_window() const { return total_ == size_ && size_ != 0; }
  const std::array<uint8_t, WINDOW_SIZE> &window() const { return window_; }

  void preflight(uint32_t now) {
    if ((state_ != State::IDLE && state_ != State::APP_READY && state_ != State::COMPLETE) || !valid_nodes_()) return;
    state_ = State::APP_VERSION;
    deadline_ = now + 5000;
    Frame f{};
    f.id = rmi_request_(0);
    f.length = 5;
    f.data = {1, 1, 1, 0x10, 6, 0, 0, 0};
    if (!send_(f)) fail_("preflight_tx");
  }

  void arm(uint32_t now) {
    if (state_ != State::APP_READY || now - app_ready_at_ > 60000 || source_seen_) return;
    state_ = State::ARMED;
    deadline_ = now + 15000;
    report_("ARMED");
  }

  void enter_bootloader(uint32_t now) {
    if (state_ != State::ARMED || expired_(now) || entry_sent_ || source_seen_) return;
    entry_sent_ = true;
    entry_at_ = now;
    state_ = State::ENTRY_SENT;
    deadline_ = now + 60000;
    Frame f{};
    f.id = rmi_request_(1);
    f.length = 3;
    f.data = {0x80, 1, 1, 0, 0, 0, 0, 0};
    if (!send_(f)) fail_("entry_tx");
    else report_("ENTRY_SENT");
  }

  void prepare_read(uint32_t now) {
    if (!valid_nodes_() || source_seen_) return;
    if (state_ != State::IDLE && state_ != State::APP_READY && state_ != State::ENTRY_SENT && state_ != State::COMPLETE) return;
    if (state_ == State::ENTRY_SENT && (now - entry_at_ < 12000 || expired_(now))) return;
    metadata_index_ = 0;
    request_metadata_(now);
  }

  void start_read(uint32_t now) {
    if (state_ != State::READ_READY || source_seen_) return;
    total_ = 0;
    window_index_ = 0;
    window_bytes_ = 0;
    exported_ = 0;
    begin_ack_ = false;
    read_attempted_ = true;
    end_sent_ = false;
    state_ = State::BEGIN;
    deadline_ = now + 5000;
    if (!send_(fup_(7, 6))) abort_("begin_tx");
  }

  bool mark_exported(uint32_t index, size_t part) {
    if (state_ != State::WINDOW_READY || index != window_index_ || part >= parts_()) return false;
    exported_ |= uint16_t(1u << part);
    return true;
  }

  void advance(uint32_t index, uint32_t now) {
    if (state_ != State::WINDOW_READY || index != window_index_ || exported_ != required_exports_()) return;
    if (final_window()) {
      end_sent_ = true;
      state_ = State::END_WAIT;
      deadline_ = now + 3000;
      if (!send_(fup_(9, 1))) fail_("end_tx");
    } else {
      ++window_index_;
      window_bytes_ = 0;
      exported_ = 0;
      state_ = State::RECEIVING;
      deadline_ = now + 5000;
      if (!send_(fup_(8, 1))) abort_("resume_tx");
    }
  }

  void cancel() {
    if (state_ != State::IDLE && state_ != State::COMPLETE && state_ != State::FAILED) abort_("operator_cancel");
  }

  void tick(uint32_t now) {
    if (state_ == State::ARMED && expired_(now)) {
      state_ = State::APP_READY;
      report_("ARM_EXPIRED");
    } else if (waiting_() && expired_(now)) {
      abort_(state_ == State::WINDOW_READY ? "host_window_timeout" : "timeout");
    }
  }

  void receive(const Frame &f, uint32_t now) {
    if (f.length > 8 || f.id > (f.extended ? 0x1fffffffu : 0x7ffu)) return;
    if (f.extended && !f.rtr && (f.id & 0xffffffc0u) == 0x10000000u && (f.id & 63) == source_) {
      source_seen_ = true;
      if (state_ == State::ARMED) fail_("source_node_claimed");
    }
    if (state_ == State::APP_VERSION) {
      if (!rmi_reply_(f, 0)) return;
      if ((f.id & 0x8000u) || f.length != 4) { fail_("version_reply"); return; }
      app_version_ = word_(f.data.data());
      app_ready_at_ = now;
      state_ = State::APP_READY;
      report_("APP_READY");
      return;
    }
    if (state_ == State::ENTRY_SENT && rmi_reply_(f, 1)) {
      if (f.id & 0x8000u) fail_("entry_rejected");
      else report_("ENTRY_RMI_REPLY");
      return;
    }
    if ((waiting_() || state_ == State::READ_READY) && state_ != State::APP_VERSION && f.extended && !f.rtr &&
        (f.id & 0xffff0000u) == 0x1f810000u && ((f.id >> 6) & 63) == target_ && (f.id & 63) != source_) {
      fail_("other_fup_controller");
      return;
    }
    if (!f.extended && !f.rtr && (f.id == 0x7e0 || f.id == 0x7e1) && state_ == State::WINDOW_READY) {
      abort_("stream_did_not_pause"); return;
    }
    if (!f.extended && !f.rtr && (f.id == 0x7e0 || f.id == 0x7e1) &&
        (state_ == State::BEGIN || state_ == State::RECEIVING)) {
      receive_data_(f, now);
      return;
    }
    if (!f.extended || f.rtr || (f.id & ~0x8000u) != fup_reply_()) return;
    if ((f.id & 0x8000u) && waiting_() && state_ != State::APP_VERSION && state_ != State::ENTRY_SENT) {
      abort_("fup_error"); return;
    }
    if (state_ != State::METADATA && state_ != State::BEGIN && state_ != State::END_WAIT) return;
    if (state_ == State::METADATA) {
      if (f.length != 4) { fail_("metadata_width"); return; }
      const auto value = word_(f.data.data());
      switch (metadata_index_) {
        case 0: if (value != 1) { fail_("protocol_version"); return; } break;
        case 1: if (value != 0) { fail_("fup_not_idle"); return; } break;
        case 2: size_ = value; break;
        case 3: allocation_ = value; break;
        case 4: version_ = value; break;
        case 5: stored_crc_ = value; break;
      }
      if (++metadata_index_ < 6) { request_metadata_(now); return; }
      if (size_ < 12 || size_ % 4 || size_ > allocation_ || allocation_ > MAX_APPLICATION_SIZE ||
          (app_version_ && app_version_ != version_)) { fail_("metadata_bounds_or_version"); return; }
      state_ = State::READ_READY;
      report_("READ_READY");
    } else if (state_ == State::BEGIN) {
      if (f.length != 0) { abort_("begin_ack_width"); return; }
      begin_ack_ = true;
      state_ = State::RECEIVING;
      if (window_bytes_ == WINDOW_SIZE || final_window()) window_ready_(now);
    } else {
      if (f.length != 0) { fail_("end_ack_width"); return; }
      state_ = State::COMPLETE;
      report_("COMPLETE");
    }
  }

  void status() const { report_(state_name_()); }

 private:
  static uint32_t word_(const uint8_t *p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
  }
  bool valid_nodes_() const { return target_ >= 1 && target_ <= 63 && source_ >= 1 && source_ <= 63 && target_ != source_; }
  bool expired_(uint32_t now) const { return int32_t(now - deadline_) >= 0; }
  bool waiting_() const {
    return state_ == State::APP_VERSION || state_ == State::ENTRY_SENT || state_ == State::METADATA ||
           state_ == State::BEGIN || state_ == State::RECEIVING || state_ == State::WINDOW_READY || state_ == State::END_WAIT;
  }
  uint32_t rmi_request_(uint8_t seq) const { return 0x1f010000u | (uint32_t(seq) << 17) | (uint32_t(target_) << 6) | source_; }
  bool rmi_reply_(const Frame &f, uint8_t seq) const {
    return f.extended && !f.rtr && (f.id & ~0x8000u) == (0x1f000000u | (uint32_t(seq) << 17) | (uint32_t(source_) << 6) | target_);
  }
  uint32_t fup_reply_() const { return 0x1f800000u | (uint32_t(source_) << 6) | target_; }
  Frame fup_(uint8_t op, uint8_t length) const {
    Frame f{};
    f.id = 0x1f810000u | (uint32_t(target_) << 6) | source_;
    f.length = length;
    f.data[0] = op;
    return f;
  }
  bool send_(const Frame &f) {
    if (!sender_ || !f.extended || f.rtr) return false;
    if (f.id == rmi_request_(0) && f.length == 5 && f.data == std::array<uint8_t, 8>{1, 1, 1, 0x10, 6, 0, 0, 0}) return sender_(context_, f);
    if (f.id == rmi_request_(1) && f.length == 3 && f.data == std::array<uint8_t, 8>{0x80, 1, 1, 0, 0, 0, 0, 0}) return sender_(context_, f);
    if (f.id != fup_(0, 0).id) return false;
    if (f.length == 2 && f.data[0] == 1 && (f.data[1] == 0 || f.data[1] == 1 || f.data[1] == 8 ||
        f.data[1] == 16 || f.data[1] == 24 || f.data[1] == 32)) return sender_(context_, f);
    if (f.length == 6 && f.data == std::array<uint8_t, 8>{7, 0, 0, 0, 0, 0, 0, 0}) return sender_(context_, f);
    if (f.length == 1 && (f.data[0] == 8 || f.data[0] == 9)) return sender_(context_, f);
    return false;
  }
  void request_metadata_(uint32_t now) {
    static constexpr uint8_t REGS[]{0, 1, 16, 8, 24, 32};
    state_ = State::METADATA;
    deadline_ = now + 3000;
    auto f = fup_(1, 2);
    f.data[1] = REGS[metadata_index_];
    if (!send_(f)) fail_("metadata_tx");
  }
  void receive_data_(const Frame &f, uint32_t now) {
    const uint32_t remaining = size_ - total_;
    const uint8_t expected = remaining >= 8 ? 8 : remaining;
    const bool last = remaining <= 8;
    if (!expected || f.length != expected || (f.id == 0x7e1) != last || window_bytes_ + f.length > WINDOW_SIZE) {
      abort_("stream_length_or_marker"); return;
    }
    for (uint8_t i = 0; i < f.length; ++i) window_[window_bytes_++] = f.data[i];
    total_ += f.length;
    if (begin_ack_ && (window_bytes_ == WINDOW_SIZE || final_window())) window_ready_(now);
  }
  void window_ready_(uint32_t now) {
    if (window_index_ == 0 && (word_(window_.data()) != size_ || word_(window_.data() + 4) != version_ || word_(window_.data() + 8) != stored_crc_)) {
      abort_("header_metadata_mismatch"); return;
    }
    state_ = State::WINDOW_READY;
    deadline_ = now + 30000;
    report_("WINDOW_READY");
  }
  size_t parts_() const { return (window_bytes_ + EXPORT_SIZE - 1) / EXPORT_SIZE; }
  uint16_t required_exports_() const { return uint16_t((1u << parts_()) - 1); }
  void abort_(const char *why) {
    state_ = State::FAILED;
    if (read_attempted_ && !end_sent_) { end_sent_ = true; send_(fup_(9, 1)); }
    report_(why);
  }
  void fail_(const char *why) { state_ = State::FAILED; report_(why); }
  const char *state_name_() const {
    switch (state_) {
      case State::IDLE: return "IDLE"; case State::APP_VERSION: return "APP_VERSION";
      case State::APP_READY: return "APP_READY"; case State::ARMED: return "ARMED";
      case State::ENTRY_SENT: return "ENTRY_SENT"; case State::METADATA: return "METADATA";
      case State::READ_READY: return "READ_READY"; case State::BEGIN: return "BEGIN";
      case State::RECEIVING: return "RECEIVING"; case State::WINDOW_READY: return "WINDOW_READY";
      case State::END_WAIT: return "END_WAIT"; case State::COMPLETE: return "COMPLETE";
      default: return "FAILED";
    }
  }
  void report_(const char *event) const {
    if (!reporter_) return;
    char text[300];
    std::snprintf(text, sizeof(text), "FWREAD event=%s state=%s version=%08lx size=%lu alloc=%lu crc=%08lx total=%lu window=%lu bytes=%u final=%u target=%u source=%u",
        event, state_name_(), static_cast<unsigned long>(version_ ? version_ : app_version_), static_cast<unsigned long>(size_),
        static_cast<unsigned long>(allocation_), static_cast<unsigned long>(stored_crc_), static_cast<unsigned long>(total_),
        static_cast<unsigned long>(window_index_), unsigned(window_bytes_), unsigned(final_window()), unsigned(target_), unsigned(source_));
    reporter_(context_, text);
  }
  uint8_t target_, source_, metadata_index_{};
  Sender sender_;
  Reporter reporter_;
  void *context_;
  State state_{State::IDLE};
  std::array<uint8_t, WINDOW_SIZE> window_{};
  size_t window_bytes_{};
  uint16_t exported_{};
  uint32_t size_{}, allocation_{}, version_{}, app_version_{}, stored_crc_{}, total_{}, window_index_{};
  uint32_t deadline_{}, entry_at_{}, app_ready_at_{};
  bool entry_sent_{}, source_seen_{}, begin_ack_{}, read_attempted_{}, end_sent_{};
};

}  // namespace esphome::zehnder_firmware_readout

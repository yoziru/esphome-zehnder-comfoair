#pragma once

#include <esphome.h>
#include "airflow_constraints.h"
#include <cmath>
#include "esphome/core/defines.h"
#ifdef USE_ZEHNDER_ACTIVE_ERRORS
#include <deque>
#include <functional>
#endif // USE_ZEHNDER_ACTIVE_ERRORS

using namespace esphome; // needed for ESP_LOGx to work
using namespace esphome::canbus;

namespace zehnder_comfoair_q
{
    static const char *const TAG = "comfoairq";

#ifdef USE_ZEHNDER_ACTIVE_ERRORS
    // RMI units and ERROR unit commands (see PROTOCOL-RMI.md in aiocomfoconnect)
    static const uint8_t RMI_UNIT_ERROR = 0x03;
    static const uint8_t RMI_CMD_GET_ACTIVE_ERRORS = 0x80;
    static const uint8_t RMI_CMD_RESET_ALL_ERRORS = 0x82;
#endif // USE_ZEHNDER_ACTIVE_ERRORS

    enum VentilationLevel : uint8_t
    {
        VENTILATION_LEVEL_AWAY = 0,
        VENTILATION_LEVEL_LOW = 1,
        VENTILATION_LEVEL_MEDIUM = 2,
        VENTILATION_LEVEL_HIGH = 3,
    };
    enum TemperatureProfile : uint8_t
    {
        TEMP_PROFILE_NORMAL = 0,
        TEMP_PROFILE_COOL = 1,
        TEMP_PROFILE_WARM = 2,
    };

    enum BypassMode : uint8_t
    {
        BYPASS_AUTO = 0,
        BYPASS_ACTIVATE = 1,
        BYPASS_DEACTIVATE = 2,
    };

    enum OffAutoOn : uint8_t
    {
        OAO_OFF = 0,
        OAO_AUTO = 1,
        OAO_ON = 2,
    };

    enum BalanceMode : uint8_t
    {
        BALANCE_MODE_BALANCED = 0,
        BALANCE_MODE_SUPPLY_ONLY = 1,
        BALANCE_MODE_EXHAUST_ONLY = 2,
    };

    class ZehnderComfoAirQ : public PollingComponent
    {
    public:
#ifdef USE_ZEHNDER_ACTIVE_ERRORS
        // Invoked once a RMI response has been fully reassembled, has errored, or has timed out.
        using RmiResponseCallback = std::function<void(bool success, const std::vector<uint8_t> &response)>;
#endif // USE_ZEHNDER_ACTIVE_ERRORS

        void setup() override;
        void update() override;

        void set_parent(Canbus *parent) { parent_ = parent; }
        void set_request_ids(const std::vector<uint16_t> &request_ids) { request_ids_ = request_ids; }
        void set_request_delay(uint32_t request_delay) { request_delay_ = request_delay; }
        void set_local_node_id(uint8_t local_node_id) { local_node_id_ = local_node_id; }
#ifdef USE_ZEHNDER_ACTIVE_ERRORS
        // Polling is opt-in: it only runs when active errors are configured (see active_errors.yml).
        void set_error_poll_interval(uint32_t error_poll_interval) { error_poll_interval_ = error_poll_interval; }
        void set_active_errors_text_sensor(text_sensor::TextSensor *sensor) { active_errors_text_sensor_ = sensor; }
        void set_active_error_ids_text_sensor(text_sensor::TextSensor *sensor) { active_error_ids_text_sensor_ = sensor; }
        void set_has_active_errors_binary_sensor(binary_sensor::BinarySensor *sensor) { has_active_errors_binary_sensor_ = sensor; }
#endif // USE_ZEHNDER_ACTIVE_ERRORS

        void set_unit_node_id(uint8_t unit_node_id) { unit_node_id_ = unit_node_id; }

        void request_all_pdos();
        void request_pdo(uint16_t pdo_id);
#ifdef USE_ZEHNDER_ACTIVE_ERRORS
        void request_active_errors();
        // Reads the active errors after `first_delay_ms` and then every error_poll_interval (setup()
        // starts it 15 s after boot when polling is enabled).
        void start_active_errors_polling(uint32_t first_delay_ms);
        void stop_active_errors_polling() { this->cancel_timeout("active_errors_poll"); }
        // Clears the unit's errors (RESETALLERRORS) and then re-reads them so Home Assistant sees the result.
        void reset_all_errors();
#endif // USE_ZEHNDER_ACTIVE_ERRORS

        void set_level(uint8_t level);
        void set_level_float(float state);

        void set_boost(uint32_t duration_secs) { send_command_set_timer(duration_secs > 0, 0x01, 0x06, 3, duration_secs); }
        void set_manual_mode(bool enable) { send_command_set_timer(enable, 0x08, 0x01, enable ? 1 : 0); }
        void set_ventilation_level(VentilationLevel ventilation_level) { set_level(ventilation_level); }
        void set_temp_profile(TemperatureProfile temp_profile) { send_command_set_timer(true, 0x03, 0x01, temp_profile, 0xffffffff); }
        void set_bypass_mode(BypassMode bypass_mode, uint32_t duration_secs) { send_command_set_timer(bypass_mode != BYPASS_AUTO, 0x02, 0x01, bypass_mode, duration_secs); }
        void set_temperature_passive(OffAutoOn oao) { send_command_set_property(0x1d /* TEMPHUMCONTROL */, 0x01, 0x04, oao); }
        void set_humidity_comfort(OffAutoOn oao) { send_command_set_property(0x1d /* TEMPHUMCONTROL */, 0x01, 0x06, oao); }
        void set_humidity_protection(OffAutoOn oao) { send_command_set_property(0x1d /* TEMPHUMCONTROL */, 0x01, 0x07, oao); }
        void set_away(bool enable) { send_command_set_timer(enable, 0x01, 0x0B, 0x00, 0xffffffff); }
        void set_supply_only(bool enable) { send_command_set_timer(enable, 0x06, 0x01, 0x00, 0xffffffff); }
        void set_extract_only(bool enable) { send_command_set_timer(enable, 0x07, 0x01, 0x00, 0xffffffff); }
        void set_balance_mode(BalanceMode balance_mode)
        {
            if (balance_mode == BALANCE_MODE_BALANCED)
            {
                set_supply_only(false);
                set_extract_only(false);
            }
            else if (balance_mode == BALANCE_MODE_SUPPLY_ONLY)
            {
                set_supply_only(true);
                set_extract_only(false);
            }
            else if (balance_mode == BALANCE_MODE_EXHAUST_ONLY)
            {
                set_supply_only(false);
                set_extract_only(true);
            }
            else
            {
                ESP_LOGW(TAG, "Unknown balance mode: %d", balance_mode);
            }
        }

        void send_command_set_timer(bool enable, uint8_t subunit_id, uint8_t property_id, uint8_t property_value = 0x00,
                                    uint32_t duration_secs = 1 /* seems to be the constant for timers with pre-defined durations */);
        void send_command_set_property(uint8_t unit_id, uint8_t subunit_id, uint8_t property_id, uint8_t property_value);
        void send_command_set_property_uint16(uint8_t unit_id, uint8_t subunit_id, uint8_t property_id, uint16_t value)
        {
            send_command({0x03, unit_id, subunit_id, property_id, uint8_t(value), uint8_t(value >> 8)});
        }
        bool set_filter_lifetime(float days)
        {
            if (!std::isfinite(days) || days < 0 || days > 65535 || std::floor(days) != days)
                return false;
            send_command_set_property_uint16(0x1c, 0x01, 0x03, uint16_t(days));
            return true; // Valid request sent, not a device acknowledgement.
        }
        void send_command(const std::vector<uint8_t> &command);

#ifdef USE_ZEHNDER_ACTIVE_ERRORS
        // Sends a RMI request to the ventilation unit and calls `callback` once the (possibly
        // multi-frame) response is reassembled. `callback` gets success=false on a protocol error
        // response or if nothing arrives within `timeout_ms`. Requests are queued and sent one at a
        // time. Responses are not correlated by sequence number, only by there being a single
        // request in flight.
        void send_rmi_request(const std::vector<uint8_t> &command, RmiResponseCallback callback, uint32_t timeout_ms = 2000);

        // Feeds a CAN frame from the RMI response ID space into the framework (called from the
        // canbus on_frame trigger in active_errors.yml). Frames not matching a request are ignored.
        void receive_rmi_frame(uint32_t can_id, const std::vector<uint8_t> &data);
#endif // USE_ZEHNDER_ACTIVE_ERRORS

        // keep template functions in here to make sure they get implemented for all required types by being used from lambdas inside yaml

        template <class T, typename U,
                  typename std::enable_if<std::is_base_of<sensor::Sensor, T>::value || std::is_base_of<binary_sensor::BinarySensor, T>::value, bool>::type = true>
        static void publish_state(T *state_id, U state_value)
        {
            id(state_id).publish_state(state_value);
        }
        template <class T, typename U,
                  typename std::enable_if<std::is_base_of<text_sensor::TextSensor, T>::value, bool>::type = true>
        static void publish_state(T *state_id, U state_value)
        {
            id(state_id).publish_state(to_string(state_value));
        }

        template <class T>
        static void publish_state(T state_id, const std::vector<uint8_t> &can_message, bool is_unsigned = false)
        {
            const auto size = can_message.size();
            if (size != 1 && size != 2 && size != 4)
            {
                ESP_LOGW("comfoair", "Unable to infer type from can message size: %zu", size);
                return;
            }
            uint32_t value = 0;
            for (size_t i = 0; i < size; i++)
                value |= uint32_t(can_message[i]) << (8 * i);
            if (size == 1 || is_unsigned)
                publish_state(state_id, value);
            else
            {
                int64_t signed_value = value;
                if (value & (uint32_t(1) << (size * 8 - 1)))
                    signed_value -= int64_t(1) << (size * 8);
                publish_state(state_id, signed_value);
            }
        }

        static __attribute((always_inline)) inline uint16_t get_pdo_id_from_can_id(uint32_t can_id)
        {
            return can_id >> 14;
        }

        static void publish_duration_state(sensor::Sensor *raw, text_sensor::TextSensor *formatted,
                                           const std::vector<uint8_t> &message)
        {
            if (message.size() != 4)
                return;
            uint32_t seconds = 0;
            for (size_t i = 0; i < 4; i++)
                seconds |= uint32_t(message[i]) << (8 * i);
            raw->publish_state(seconds);
            formatted->publish_state(seconds_to_human_readable(seconds));
        }

        static std::string seconds_to_human_readable(int64_t seconds)
        {
            if (seconds < 0 || seconds == 0xffffffffLL)
                return "n/a";

            std::string output;
            if (output.length() > 0 || seconds >= 86400)
            {
                auto days = seconds / 86400;
                output += to_string(days) + "d";
                seconds -= days * 86400;
            }
            if (output.length() > 0 || seconds >= 3600)
            {
                auto hours = seconds / 3600;
                output += to_string(hours) + "h";
                seconds -= hours * 3600;
            }
            if (output.length() > 0 || seconds >= 60)
            {
                auto minutes = seconds / 60;
                output += to_string(minutes) + "m";
                seconds -= minutes * 60;
            }
            output += to_string(seconds) + "s";

            return output;
        }

    protected:
        Canbus *parent_ = nullptr;

        std::vector<uint16_t> request_ids_{};
        uint32_t request_delay_;
        int request_next_pdo_pos_ = 0;
        void request_next_pdo_();

        uint8_t local_node_id_ = 0x2a;
        uint8_t unit_node_id_ = 0x01;

        // Builds the CAN id of a command frame sent from this node to the ComfoAir Q unit.
        uint32_t get_command_can_id_(bool is_multi_message_command, uint8_t sequence_number);
        uint8_t get_command_next_sequence_number_();
        uint8_t command_sequence_number_ = 0;

        void send_can_message_(uint32_t can_id, bool remote_transmission_request, const std::vector<uint8_t> &data = {});

#ifdef USE_ZEHNDER_ACTIVE_ERRORS
        // Active errors (GETACTIVEERRORS), built on the RMI request/response framework below.
        uint32_t error_poll_interval_ = 0;
        text_sensor::TextSensor *active_errors_text_sensor_ = nullptr;
        text_sensor::TextSensor *active_error_ids_text_sensor_ = nullptr;
        binary_sensor::BinarySensor *has_active_errors_binary_sensor_ = nullptr;
        static std::string format_active_errors_(const std::vector<uint8_t> &data, std::vector<uint16_t> &active_error_ids);
        static std::string format_active_error_ids_(const std::vector<uint16_t> &active_error_ids);

        // RMI request/response framework state: the front of the queue is the request in flight.
        struct RmiRequest
        {
            std::vector<uint8_t> command;
            RmiResponseCallback callback;
            uint32_t timeout_ms;
        };
        std::deque<RmiRequest> rmi_request_queue_;
        bool rmi_request_in_flight_ = false;
        std::vector<uint8_t> rmi_response_buffer_;
        uint8_t rmi_next_block_ = 0;
        RmiResponseCallback rmi_current_callback_ = nullptr;

        void rmi_send_next_request_();
        void rmi_complete_request_(bool success);
#endif // USE_ZEHNDER_ACTIVE_ERRORS
    };
}

#define comfoair_on_frame_case(pdo_id, comfoair_component, sensor_id, unsigned) \
    case pdo_id:                                                                \
        comfoair_component->publish_state(sensor_id, x, unsigned);              \
        break;

#include "zehnder_comfoair_q.h"

namespace zehnder_comfoair_q
{
    void ZehnderComfoAirQ::setup()
    {
        // do a first request of all PDOs some time after starting (helpful for long intervals)
        this->set_timeout(1000 * 10, [this]()
                          { this->update(); });
    }

    void ZehnderComfoAirQ::update()
    {
        if (request_ids_.size() > 0)
            request_all_pdos();
    }

    void ZehnderComfoAirQ::request_all_pdos()
    {
        ESP_LOGD(TAG, "Requesting all registered PDOs (count: %d)", request_ids_.size());

        if (request_next_pdo_pos_ == 0)
            request_next_pdo_();
        else
            ESP_LOGW(TAG, "Skipping PDO request cycle as last cycle is still in progress.");
    }

    void ZehnderComfoAirQ::request_next_pdo_()
    {
        if (request_next_pdo_pos_ >= request_ids_.size())
            return;

        this->request_pdo(request_ids_[request_next_pdo_pos_]);
        request_next_pdo_pos_++;
        if (request_next_pdo_pos_ < request_ids_.size())
        {
            this->set_timeout(this->request_delay_, [this]()
                              { this->request_next_pdo_(); });
        }
        else
        {
            request_next_pdo_pos_ = 0;
        }
    }

    void ZehnderComfoAirQ::request_pdo(uint16_t pdo_id)
    {
        // ZehnderComfoAirQ does not care for the data length to be set corectly on transmission requests, so there is no need to send any data
        this->send_can_message_((pdo_id << 14) + 0x40 + this->local_node_id_, true);
    }

    void ZehnderComfoAirQ::set_level(uint8_t level)
    {
        // permanent timer, with the preset duration the unit falls back to its schedule
        // after a while and the fan turns itself on again
        send_command_set_timer(true, 0x01, 0x01, level, 0xffffffff);
    }

    void ZehnderComfoAirQ::set_level_float(float state)
    {
        uint8_t level;
        if (state >= 1)
            level = 3;
        else if (state >= 0.5)
            level = 2;
        else if (state > 0)
            level = 1;
        else
            level = 0;
        ESP_LOGD(TAG, "send_cmd_level_float: state: %f, level: %d", state, level);

        set_level(level);
    }

    void ZehnderComfoAirQ::send_command_set_timer(bool enable, uint8_t subunit_id, uint8_t property_id, uint8_t property_value, uint32_t duration_secs)
    {
        std::vector<uint8_t> command = {(uint8_t)(enable ? 0x84 : 0x85), 0x15 /* SCHEDULE */, subunit_id, property_id};
        if (enable)
            command.insert(command.end(), {0x00, 0x00, 0x00, 0x00, (uint8_t)(duration_secs), (uint8_t)(duration_secs >> 8),
                                           (uint8_t)(duration_secs >> 16), (uint8_t)(duration_secs >> 24), property_value});
        send_command(command);
    }

    void ZehnderComfoAirQ::send_command_set_property(uint8_t unit_id, uint8_t subunit_id, uint8_t property_id, uint8_t property_value)
    {
        send_command({0x03, unit_id, subunit_id, property_id, property_value});
    }

    void ZehnderComfoAirQ::send_command(const std::vector<uint8_t> &command)
    {
        auto is_multi_message_command = command.size() > 8;
        auto can_id = get_command_can_id_(is_multi_message_command, get_command_next_sequence_number_());

        if (is_multi_message_command)
        {
            std::vector<uint8_t> message_buffer;
            int message_counter = 0;
            for (size_t offset = 0; offset < command.size(); offset += 7)
            {
                auto length = std::min(size_t(7), command.size() - offset);
                auto command_pos = command.begin() + offset;
                auto is_last_message = offset + length == command.size();
                message_buffer.clear();
                message_buffer.push_back(message_counter | (is_last_message ? 0x80 : 0));
                message_buffer.insert(message_buffer.end(), command_pos, command_pos + length);
                send_can_message_(can_id, false, message_buffer);

                message_counter++;
            }
        }
        else
        {
            send_can_message_(can_id, false, command);
        }
    }

    uint32_t ZehnderComfoAirQ::get_command_can_id_(bool is_multi_message_command, uint8_t sequence_number)
    {
        return 0x1f << 24 |
               sequence_number << 17 |
               1 << 16 | // is_request
               (is_multi_message_command ? 1 : 0) << 14 |
               0x01 << 6 | // destination node: the ComfoAir Q unit
               this->local_node_id_;
    }

    uint8_t ZehnderComfoAirQ::get_command_next_sequence_number_()
    {
        this->command_sequence_number_ = (this->command_sequence_number_ + 1) & 0x3;
        return this->command_sequence_number_;
    }

    void ZehnderComfoAirQ::send_can_message_(uint32_t can_id, bool remote_transmission_request, const std::vector<uint8_t> &data)
    {
        ESP_LOGD(TAG, "Send can message: id: 0x%08lx (pdo_id: %ld), rtr: %d, size: %d, content: %s", can_id, can_id >> 14,
                 remote_transmission_request, data.size(), format_hex_pretty(data).c_str());

        if (parent_ == nullptr)
        {
            ESP_LOGE(TAG, "Parent not set, exiting send_can_message_.");
            return;
        }

        // We could have also called send_data directly, but using CanbusSendAction seem to be a bit more future-proof
        // id(parent_).send_data(can_id, true, true, {});

        CanbusSendAction<> canbus_send_action;
        canbus_send_action.set_parent(parent_);
        canbus_send_action.set_can_id(can_id);
        // use_extended_id has already been set globally on parent
        if (remote_transmission_request)
            canbus_send_action.set_remote_transmission_request(true);
        canbus_send_action.set_data_static(data.data(), data.size());
        canbus_send_action.play();
    }
}

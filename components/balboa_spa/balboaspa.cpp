#include "balboaspa.h"

namespace esphome
{
    namespace balboa_spa
    {

        static const char *TAG = "BalboaSpa.component";
        static const char *CRC_TAG = "BalboaSpa.CRC";

        // Protocol byte indices for status update (0x13) message
        static const uint8_t STATUS_UPDATE_REMINDER_BYTE = 6;
        static const uint8_t CLEANUP_CYCLE_ACTIVE_VALUE = 0x0C;

        // Client hash sent in our ID request (FE BF 01). The pack echoes it in
        // its channel assignment (FE BF 02), which is how we tell our
        // assignment apart from one meant for another client (e.g. the topside).
        static const uint8_t CLIENT_HASH_HI = 0xF1;
        static const uint8_t CLIENT_HASH_LO = 0x73;

        // If the bus is alive but the pack hasn't polled our channel with a
        // Clear to Send for this long, assume the channel is dead and re-register.
        static const uint32_t CTS_TIMEOUT_MS = 10000;

        // Collision detection: this many frames on our channel that we didn't
        // send, within this window, mean another client holds the channel.
        static const uint8_t COLLISION_FRAME_THRESHOLD = 3;
        static const uint32_t COLLISION_WINDOW_MS = 10000;

        // Message types only a client sends to the pack (never the other way),
        // so seeing one on our channel means a client transmitted on it.
        // 0x23 is left out: it is also the pack's filter cycle response.
        static bool is_client_message_type(uint8_t type)
        {
            switch (type)
            {
            case 0x07: // Nothing to Send
            case 0x11: // Toggle Item
            case 0x20: // Set Temperature
            case 0x21: // Set Time
            case 0x22: // Settings Request
            case 0x27: // Set Preference
                return true;
            default:
                return false;
            }
        }

        void BalboaSpa::setup()
        {
            input_queue.clear();
            output_queue.clear();
        }

        void BalboaSpa::update()
        {
            uint32_t now = millis();
            if (last_received_time + 10000 < now)
            {
                ESP_LOGW(TAG, "No new message since %u Seconds! Mark as dead!", (unsigned int)((now - last_received_time) / 1000));
                status_set_error(LOG_STR("No Communication with Balboa Mainboard!"));
                // The spa is off or the bus is down, not a problem with our channel
                drop_client_id(false);
                // Take the first reading after reconnecting as-is
                current_temp_baseline_c = NAN;
                pending_current_temp_c = NAN;
            }
            else if (status_has_error())
            {
                status_clear_error();
            }

            // Clear to Send watchdog.
            //
            // Status broadcasts keep the bus alive, so the silence check above
            // never fires when only our channel has gone dead (the pack leaked
            // it after an ESP reboot, or we took a channel that isn't ours).
            // Without this we would stay registered on a channel nobody polls.
            // Only while other traffic is arriving: when the whole bus goes quiet
            // (spa off) the silence check above handles it.
            if (client_id != 0 && now - last_cts_time >= CTS_TIMEOUT_MS &&
                now - last_received_time < CTS_TIMEOUT_MS)
            {
                ESP_LOGW(TAG, "Spa/node/id: no Clear to Send for channel 0x%02X (%d) in %u s, re-registering",
                         client_id, client_id, (unsigned int)((now - last_cts_time) / 1000));
                drop_client_id(true);
            }

            // Config request timeout guard.
            //
            // The spa does not always answer the first request, and without a
            // retry the status sits at 1 forever, so the hardware configuration
            // is never reported.
            if (config_request_status == 1 &&
                now - config_request_time >= ESPHOME_BALBOASPA_RESPONSE_TIMEOUT_MS)
            {
                if (config_retries < 3)
                {
                    config_retries++;
                    config_request_status = 0; // ask again
                    ESP_LOGW(TAG, "Spa/config/status: no response, retry %d/3", config_retries);
                }
                else
                {
                    config_request_status = 3; // give up, unblock the chain
                    ESP_LOGW(TAG, "Spa/config/status: %s", "no response after 3 retries, giving up");
                }
            }

            // Fault log timeout guard.
            //
            // The request chain only asks for the filter settings once the fault
            // log has come back. If the spa never answers, the status stays at 1
            // forever and the filter schedule is never refreshed again. Retry a
            // few times, then mark it abandoned so the chain can move on.
            if (faultlog_request_status == 1 &&
                now - faultlog_request_time >= ESPHOME_BALBOASPA_RESPONSE_TIMEOUT_MS)
            {
                if (faultlog_retries < 3)
                {
                    faultlog_retries++;
                    faultlog_request_status = 0; // ask again
                    ESP_LOGW(TAG, "Spa/debug/faultlog_request_status: no response, retry %d/3", faultlog_retries);
                }
                else
                {
                    faultlog_request_status = 3; // give up, unblock the chain
                    ESP_LOGW(TAG, "Spa/debug/faultlog_request_status: %s", "no response after 3 retries, giving up");
                }
            }

            check_request_timeout(info_request_status, info_request_time, info_retries, "info", now);
            check_request_timeout(preferences_request_status, preferences_request_time, preferences_retries, "preferences", now);

            // Filter settings periodic update timer (every 5 minutes)
            if (filtersettings_request_status == 2 &&
                now - filtersettings_received_time >= ESPHOME_BALBOASPA_FILTERSETTINGS_REFRESH_MS)
            {
                filtersettings_request_status = 0; // Reset to request again
                ESP_LOGD(TAG, "Spa/debug/filtersettings_request_status: %s", "resetting for periodic update");
            }

            while (available())
            {
                read_serial();
            }

            // Run through listeners
            for (const auto &listener : this->listeners_)
            {
                listener(&spaState);
            }
        }

        float BalboaSpa::get_setup_priority() const { return esphome::setup_priority::LATE; }

        SpaConfig BalboaSpa::get_current_config() { return spaConfig; }
        SpaState *BalboaSpa::get_current_state() { return &spaState; }
        SpaFilterSettings *BalboaSpa::get_current_filter_settings() { return &spaFilterSettings; }
        SpaFaultLog *BalboaSpa::get_current_fault_log() { return &spaFaultLog; }

        void BalboaSpa::set_temp(float temp)
        {
            float target_temp = 0.0;

            if (esphome_temp_scale == TEMP_SCALE::C &&
                temp >= ESPHOME_BALBOASPA_MIN_TEMPERATURE_C &&
                temp <= ESPHOME_BALBOASPA_MAX_TEMPERATURE_C)
            {
                target_temp = temp;
            }
            else if (esphome_temp_scale == TEMP_SCALE::F &&
                     temp >= ESPHOME_BALBOASPA_MIN_TEMPERATURE_F &&
                     temp <= ESPHOME_BALBOASPA_MAX_TEMPERATURE_F)
            {
                target_temp = convert_f_to_c(temp);
            }
            else
            {
                ESP_LOGW(TAG, "set_temp(%f): is INVALID! %d", temp, esphome_temp_scale);
                return;
            }

            if (spa_temp_scale == TEMP_SCALE::C)
            {
                target_temperature = target_temp * 2.0f;
            }
            else if (spa_temp_scale == TEMP_SCALE::F)
            {
                target_temperature = convert_c_to_f(target_temp);
            }
            else
            {
                ESP_LOGW(TAG, "set_temp(%f): spa_temp_scale not set. Ignoring %d", temp, spa_temp_scale);
                return;
            }

            send_command = 0xff;
        }

        void BalboaSpa::set_highrange(bool high)
        {
            ESP_LOGD(TAG, "highrange=%d to %d requested", spaState.highrange, high);
            if (high != spaState.highrange)
            {
                send_command = 0x50;
            }
        }

        bool BalboaSpa::get_restmode()
        {
            return spaState.rest_mode == 1;
        }

        void BalboaSpa::toggle_heat()
        {
            ESP_LOGD("balboa_spa", "Send 0x51 to toggle heat/rest");
            send_command = 0x51;
        }

        void BalboaSpa::request_config_update()
        {
            ESP_LOGD(TAG, "Requesting spa config update");
            config_request_status = 0; // Reset to request config again
        }

        void BalboaSpa::request_filter_settings_update()
        {
            ESP_LOGD(TAG, "Requesting spa filter settings update");
            filtersettings_request_status = 0; // Reset to request filter settings again
        }

        void BalboaSpa::request_fault_log_update()
        {
            ESP_LOGD(TAG, "Requesting spa fault log update");
            faultlog_request_status = 0; // Reset to request fault log again
        }

        void BalboaSpa::request_preferences_update()
        {
            ESP_LOGD(TAG, "Requesting spa preferences update");
            preferences_request_status = 0;
            preferences_retries = 0;
        }

        void BalboaSpa::request_info_update()
        {
            ESP_LOGD(TAG, "Requesting spa information update");
            info_request_status = 0;
            info_retries = 0;
        }

        // Retry an unanswered settings request a few times, then give up so it
        // stops being sent (the spa may not support it).
        void BalboaSpa::check_request_timeout(char &status, uint32_t request_time, uint8_t &retries, const char *name, uint32_t now)
        {
            if (status != 1 || now - request_time < ESPHOME_BALBOASPA_RESPONSE_TIMEOUT_MS)
            {
                return;
            }
            if (retries < 3)
            {
                retries++;
                status = 0;
                ESP_LOGW(TAG, "Spa/%s/status: no response, retry %d/3", name, retries);
            }
            else
            {
                status = 3;
                ESP_LOGW(TAG, "Spa/%s/status: no response after 3 retries, giving up", name);
            }
        }

        void BalboaSpa::set_hour(int hour)
        {
            if (hour >= 0 && hour <= 23)
            {
                target_hour = hour;
                send_command = 0x21;
            }
        }

        void BalboaSpa::set_minute(int minute)
        {
            if (minute >= 0 && minute <= 59)
            {
                target_minute = minute;
                send_command = 0x21;
            }
        }

        void BalboaSpa::set_timescale(bool is_24h)
        {
            send_preference_data = is_24h ? 0x01 : 0x00;
            send_command = 0x27;
            send_preference_code = 0x02;
        }

        void BalboaSpa::set_cleanup_cycle_duration(uint8_t half_hours)
        {
            // 0 = off, 1-8 = 30 minute steps (0.5 h - 4 h)
            if (half_hours > 8)
            {
                ESP_LOGW(TAG, "set_cleanup_cycle_duration(%u): must be 0-8", half_hours);
                return;
            }
            send_preference_code = 0x03;
            send_preference_data = half_hours;
            send_command = 0x27;
        }

        void BalboaSpa::set_m8(bool enable)
        {
            send_preference_code = 0x06;
            send_preference_data = enable ? 0x01 : 0x00;
            send_command = 0x27;
        }

        void BalboaSpa::set_filter1_config(uint8_t start_hour, uint8_t start_minute, uint8_t duration_hour, uint8_t duration_minute)
        {
            if (start_hour < 24 && start_minute < 60 && duration_hour < 24 && duration_minute < 60)
            {
                target_filter1_start_hour = start_hour;
                target_filter1_start_minute = start_minute;
                target_filter1_duration_hour = duration_hour;
                target_filter1_duration_minute = duration_minute;
                send_command = 0x25; // Filter configuration command
            }
        }

        void BalboaSpa::set_filter2_config(uint8_t start_hour, uint8_t start_minute, uint8_t duration_hour, uint8_t duration_minute)
        {
            if (start_hour < 24 && start_minute < 60 && duration_hour < 24 && duration_minute < 60)
            {
                target_filter2_start_hour = start_hour;
                target_filter2_start_minute = start_minute;
                target_filter2_duration_hour = duration_hour;
                target_filter2_duration_minute = duration_minute;
                target_filter2_enable = true;
                send_command = 0x25; // Filter configuration command
            }
        }

        void BalboaSpa::disable_filter2()
        {
            target_filter2_enable = false;
            send_command = 0x25; // Filter configuration command
        }

        void BalboaSpa::set_filter1_start_time(uint8_t hour, uint8_t minute)
        {
            if (hour < 24 && minute < 60)
            {
                target_filter1_start_hour = hour;
                target_filter1_start_minute = minute;
                send_command = 0x25; // Filter configuration command
                ESP_LOGI(TAG, "Filter 1 start time set to %02d:%02d", hour, minute);
            }
        }

        void BalboaSpa::set_filter1_duration(uint8_t hour, uint8_t minute)
        {
            if (hour < 24 && minute < 60)
            {
                target_filter1_duration_hour = hour;
                target_filter1_duration_minute = minute;
                send_command = 0x25; // Filter configuration command
                ESP_LOGI(TAG, "Filter 1 duration set to %02d:%02d", hour, minute);
            }
        }

        void BalboaSpa::set_filter2_start_time(uint8_t hour, uint8_t minute)
        {
            if (hour < 24 && minute < 60)
            {
                target_filter2_start_hour = hour;
                target_filter2_start_minute = minute;
                target_filter2_enable = true;
                send_command = 0x25; // Filter configuration command
                ESP_LOGI(TAG, "Filter 2 start time set to %02d:%02d", hour, minute);
            }
        }

        void BalboaSpa::set_filter2_duration(uint8_t hour, uint8_t minute)
        {
            if (hour < 24 && minute < 60)
            {
                target_filter2_duration_hour = hour;
                target_filter2_duration_minute = minute;
                target_filter2_enable = true;
                send_command = 0x25; // Filter configuration command
                ESP_LOGI(TAG, "Filter 2 duration set to %02d:%02d", hour, minute);
            }
        }

        void BalboaSpa::toggle_light()
        {
            send_command = 0x11;
        }

        void BalboaSpa::toggle_light2()
        {
            send_command = 0x12;
        }

        void BalboaSpa::toggle_jet1()
        {
            send_command = 0x04;
        }

        void BalboaSpa::toggle_jet2()
        {
            send_command = 0x05;
        }

        void BalboaSpa::toggle_jet3()
        {
            send_command = 0x06;
        }

        void BalboaSpa::toggle_jet4()
        {
            send_command = 0x07;
        }

        void BalboaSpa::toggle_blower()
        {
            send_command = 0x0C;
        }

        bool BalboaSpa::toggle_settled(uint32_t toggle_time, uint32_t retry_delay) const
        {
            uint32_t now = millis();
            uint32_t since_toggle = now - toggle_time;
            if (since_toggle < retry_delay)
            {
                return false;
            }

            // Don't wait forever if we never get a Clear to Send or a status
            // update, so the caller can use up its attempts and give up.
            if (since_toggle - retry_delay >= ESPHOME_BALBOASPA_TOGGLE_TIMEOUT_MS)
            {
                return true;
            }

            // Still queued, waiting for a Clear to Send. There is only one slot,
            // so this also keeps a retry from overwriting another command.
            if (send_command != 0x00)
            {
                return false;
            }

            uint32_t since_sent = now - last_command_time;
            return since_sent >= retry_delay && now - last_status_time < since_sent;
        }

        void BalboaSpa::clear_reminder()
        {
            send_command = 0x03;
            ESP_LOGI(TAG, "Clearing spa reminder");
        }

        void BalboaSpa::read_serial()
        {
            if (!read_byte(&received_byte))
            {
                return;
            }

            // Drop until SOF is seen.
            //
            // An empty buffer is the normal state between frames, so check for it
            // explicitly rather than reading first() off an empty deque.
            if (input_queue.size() == 0)
            {
                if (received_byte != 0x7E)
                {
                    return;
                }
            }
            else if (input_queue.first() != 0x7E && received_byte != 0x7E)
            {
                input_queue.clear();
                return;
            }

            // Double SOF-marker, drop the second SOF byte
            //
            // Checking input_queue[1] after the fact dropped the length byte that
            // followed a duplicate SOF instead of the duplicate itself.
            if (input_queue.size() == 1 && input_queue.first() == 0x7E && received_byte == 0x7E)
            {
                return;
            }

            input_queue.push(received_byte);

            // Reject impossible lengths as soon as the length byte arrives.
            //
            // Otherwise a corrupted length swallows real packets until the CRC
            // check fails, or overflows the buffer if it is 99 or more. 5 is the
            // shortest frame (a clear-to-send poll). The upper bound is kept loose
            // because packet lengths vary by model.
            if (input_queue.size() == 2 && (received_byte < 5 || received_byte > 64))
            {
                ESP_LOGD(TAG, "Invalid packet length %u, dropping", received_byte);
                input_queue.clear();
                return;
            }

            // Complete package
            // if (received_byte == 0x7E && input_queue[0] == 0x7E && input_queue[1] != 0x7E) {
            if (received_byte == 0x7E && input_queue.size() > 2 && input_queue.size() >= input_queue[1] + 2)
            {
                auto calculated_crc = this->crc8(input_queue, true);
                auto packet_crc = input_queue[input_queue[1]];
                if (calculated_crc != packet_crc)
                {
                    ESP_LOGD(CRC_TAG, "CRC %d != Packet crc %d end=0x%X", calculated_crc, packet_crc, input_queue[input_queue[1] + 1]);
                    // If this frame was cut short, the 0x7E that closed it is
                    // really the next frame's SOF, so keep it. If it was a genuine
                    // end marker, the next frame's SOF follows and the double-SOF
                    // check drops it.
                    input_queue.clear();
                    input_queue.push(0x7E);
                    return;
                }

                // Unregistered or yet in progress
                if (client_id == 0)
                {
                    ESP_LOGD(TAG, "Spa/node/id: %s", "Unregistered");
                    // if (input_queue[2] == 0xFE) print_msg(input_queue);
                    print_msg(input_queue);
                    // FE BF 02:got new client ID
                    // Payload is <channel> <hash hi> <hash lo>. Only accept the
                    // assignment that echoes our own hash: after a spa power cut
                    // the topside registers at the same moment, and taking its
                    // assignment puts two clients on one channel.
                    if (input_queue[2] == 0xFE && input_queue[4] == 0x02 &&
                        (input_queue[1] < 0x08 || input_queue[6] != CLIENT_HASH_HI || input_queue[7] != CLIENT_HASH_LO))
                    {
                        ESP_LOGD(TAG, "Spa/node/id: ignoring channel assignment for another client");
                    }
                    else if (input_queue[2] == 0xFE && input_queue[4] == 0x02)
                    {
                        if (use_client_id_override)
                        {
                            client_id = client_id_override;
                            ESP_LOGD(TAG, "Spa/node/id: Using override ID: %d, acknowledging", client_id);
                        }
                        else
                        {
                            client_id = input_queue[5];
                            if (client_id > 0x2F)
                                client_id = 0x2F;
                            ESP_LOGD(TAG, "Spa/node/id: Got ID: %d, acknowledging", client_id);
                        }
                        ID_ack();
                        last_cts_time = millis();
                        ESP_LOGD(TAG, "Spa/node/id: %d", client_id);
                    }

                    // FE BF 00:Any new clients?
                    if (input_queue[2] == 0xFE && input_queue[4] == 0x00)
                    {
                        ESP_LOGD(TAG, "Spa/node/id: %s", "Requesting ID");
                        ID_request();
                    }
                }
                else if (input_queue[2] == client_id && input_queue[4] == 0x06)
                { // we have an ID, do clever stuff
                    // client_id BF 06:Ready to Send
                    last_cts_time = millis();
                    // Our reply to this CTS may come back to us as an echo
                    echo_pending = true;
                    if (send_command == 0x21)
                    {
                        output_queue.push(client_id);
                        output_queue.push(0xBF);
                        output_queue.push(0x21);
                        // Bit 7 of the hour byte selects 24h display; preserve the panel's current mode
                        output_queue.push(spaConfig.clock_mode ? (target_hour | 0x80) : target_hour);
                        output_queue.push(target_minute);
                    }
                    else if (send_command == 0xff)
                    {
                        // 0xff marks dirty temperature for now
                        output_queue.push(client_id);
                        output_queue.push(0xBF);
                        output_queue.push(0x20);
                        output_queue.push(target_temperature);
                    }
                    else if (send_command == 0x00)
                    {
                        if (config_request_status == 0)
                        { // Get configuration of the hot tub
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x22);
                            output_queue.push(0x00);
                            output_queue.push(0x00);
                            output_queue.push(0x01);
                            ESP_LOGD(TAG, "Spa/config/status: %s", "Getting config");
                            config_request_status = 1;
                            config_request_time = millis();
                        }
                        else if (want_info_ && info_request_status == 0)
                        { // Get system information (model, software, setup, DIP switches)
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x22);
                            output_queue.push(0x02);
                            output_queue.push(0x00);
                            output_queue.push(0x00);
                            ESP_LOGD(TAG, "Spa/info/status: %s", "Getting information");
                            info_request_status = 1;
                            info_request_time = millis();
                        }
                        else if (want_preferences_ && preferences_request_status == 0)
                        { // Get preferences (clean-up cycle, M8, ...)
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x22);
                            output_queue.push(0x08);
                            output_queue.push(0x00);
                            output_queue.push(0x00);
                            ESP_LOGD(TAG, "Spa/preferences/status: %s", "Getting preferences");
                            preferences_request_status = 1;
                            preferences_request_time = millis();
                        }
                        else if (faultlog_request_status == 0)
                        { // Get the fault log
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x22);
                            output_queue.push(0x20);
                            output_queue.push(0xFF);
                            output_queue.push(0x00);
                            faultlog_request_status = 1;
                            faultlog_request_time = millis();
                            ESP_LOGD(TAG, "Spa/debug/faultlog_request_status: %s", "requesting fault log, #1");
                        }
                        else if (filtersettings_request_status == 0 &&
                                 faultlog_request_status != 1)
                        { // Get the filter cycles log once the fault log request has
                          // finished, whether it succeeded (2), was already processed
                          // (3) or was abandoned. Waiting only for status 2 meant an
                          // unanswered fault log blocked this branch permanently.
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x22);
                            output_queue.push(0x01);
                            output_queue.push(0x00);
                            output_queue.push(0x00);
                            ESP_LOGD(TAG, "Spa/debug/filtersettings_request_status: %s", "requesting filter settings");
                            filtersettings_request_status = 1;
                        }
                        else
                        {
                            // A Nothing to Send message is sent by a client immediately after a Clear to Send message if the client has no messages to send.
                            output_queue.push(client_id);
                            output_queue.push(0xBF);
                            output_queue.push(0x07);
                        }
                    }
                    else if (send_command == 0x27)
                    {
                        output_queue.push(client_id);
                        output_queue.push(0xBF);
                        output_queue.push(0x27);
                        output_queue.push(send_preference_code);
                        output_queue.push(send_preference_data);
                    }
                    else if (send_command == 0x25)
                    {
                        // Filter configuration command
                        output_queue.push(client_id);
                        output_queue.push(0xBF);
                        output_queue.push(0x23);
                        output_queue.push(target_filter1_start_hour);
                        output_queue.push(target_filter1_start_minute);
                        output_queue.push(target_filter1_duration_hour);
                        output_queue.push(target_filter1_duration_minute);
                        output_queue.push(target_filter2_enable ? (target_filter2_start_hour | 0x80) : 0x00);
                        output_queue.push(target_filter2_start_minute);
                        output_queue.push(target_filter2_duration_hour);
                        output_queue.push(target_filter2_duration_minute);
                    }
                    else
                    {
                        output_queue.push(client_id);
                        output_queue.push(0xBF);
                        output_queue.push(0x11);
                        output_queue.push(send_command);
                        output_queue.push(0x00);
                    }

                    rs485_send();
                    if (send_command != 0x00)
                    {
                        last_command_time = millis();
                    }
                    send_command = 0x00;
                }
                else if (input_queue[2] == client_id && is_client_message_type(input_queue[4]))
                { // A client transmitted on our channel: us (echo) or someone else
                    check_channel_collision();
                }
                else if (input_queue[2] == client_id && input_queue[4] == 0x2E)
                {
                    if (last_state_crc != input_queue[input_queue[1]])
                    {
                        decodeSettings();
                    }
                }
                else if (input_queue[2] == client_id && input_queue[4] == 0x28)
                {
                    if (last_state_crc != input_queue[input_queue[1]])
                    {
                        decodeFault();
                    }
                }
                else if (input_queue[2] == client_id && input_queue[4] == 0x24)
                { // Information Response, sent on the requester's channel
                    decodeInfo();
                }
                else if ((input_queue[2] == client_id || input_queue[2] == 0xFF) && input_queue[4] == 0x26)
                { // Preferences Response: on our channel when we ask, broadcast
                  // after any client (topside, app, us) sends a Set Preference
                    decodePreferences();
                }
                else if (input_queue[2] == 0xFF && input_queue[4] == 0x13)
                { // FF AF 13:Status Update - Packet index offset 5
                    // Unchanged updates count too: they confirm the current state
                    last_status_time = millis();
                    if (last_state_crc != input_queue[input_queue[1]])
                    {
                        decodeState();
                    }
                }
                else if (input_queue[2] == client_id && input_queue[4] == 0x23)
                { // FF AF 23:Filter Cycle Message - Packet index offset 5
                    if (last_state_crc != input_queue[input_queue[1]])
                    {
                        ESP_LOGD(TAG, "Spa/debug/faultlog_request_status: %s", "decoding filter settings");
                        decodeFilterSettings();
                    }
                }
                else
                {
                    // DEBUG for finding meaning
                    // if (input_queue[2] & 0xFE || input_queue[2] == id)
                    // print_msg(input_queue);
                }

                // Clean up queue
                input_queue.clear();
            }
            last_received_time = millis();
        }

        uint8_t BalboaSpa::crc8(CircularBuffer<uint8_t, 100> &data, bool ignore_delimiter)
        {
            unsigned long crc_value;
            int bit_index;
            uint8_t data_length = ignore_delimiter ? data.size() - 2 : data.size();

            crc_value = 0x02;
            for (size_t byte_index = ignore_delimiter; byte_index < data_length; byte_index++)
            {
                crc_value ^= data[byte_index];
                for (bit_index = 0; bit_index < 8; bit_index++)
                {
                    if ((crc_value & 0x80) != 0)
                    {
                        crc_value <<= 1;
                        crc_value ^= 0x7;
                    }
                    else
                    {
                        crc_value <<= 1;
                    }
                }
            }
            return crc_value ^ 0x02;
        }

        void BalboaSpa::check_channel_collision()
        {
            // Some RS-485 transceivers echo what we transmit back to RX, so the
            // first frame matching our last reply is ours. Anything else is
            // another client answering our Clear to Send: after a short spa power
            // blip the pack renumbers its channels and the topside can be given
            // the number we still hold, or a client_id override can pick a
            // channel in use. Both then answer every CTS and commands get lost.
            uint8_t len = input_queue[1];
            uint8_t crc = input_queue[len];
            if (echo_pending && len == last_sent_len && crc == last_sent_crc)
            {
                echo_pending = false;
                return;
            }

            uint32_t now = millis();
            if (foreign_frame_count == 0 || now - foreign_frame_window_start > COLLISION_WINDOW_MS)
            {
                foreign_frame_window_start = now;
                foreign_frame_count = 0;
            }
            foreign_frame_count++;
            ESP_LOGD(TAG, "Spa/node/id: frame on channel 0x%02X (%d) that we did not send (type 0x%02X), %u/%u",
                     client_id, client_id, input_queue[4], (unsigned int)foreign_frame_count, (unsigned int)COLLISION_FRAME_THRESHOLD);

            if (foreign_frame_count >= COLLISION_FRAME_THRESHOLD)
            {
                ESP_LOGW(TAG, "Spa/node/id: another client is using channel 0x%02X (%d), re-registering", client_id, client_id);
                drop_client_id(true);
            }
        }

        void BalboaSpa::drop_client_id(bool channel_failed)
        {
            // channel_failed: the channel itself was bad (not polled, or shared
            // with another client), as opposed to the whole bus going quiet.
            if (channel_failed && use_client_id_override)
            {
                // Re-applying the same override after re-registering would fail
                // the same way and use up a new spa channel every cycle, so fall
                // back to the channel the spa assigns until the next reboot.
                ESP_LOGW(TAG, "Spa/node/id: client_id override 0x%02X (%d) does not work on this bus; "
                              "using the channel the spa assigns instead. Remove client_id from the config.",
                         client_id_override, client_id_override);
                use_client_id_override = false;
            }
            client_id = 0;
            foreign_frame_count = 0;
            echo_pending = false;
        }

        void BalboaSpa::ID_request()
        {
            output_queue.push(0xFE);
            output_queue.push(0xBF);
            output_queue.push(0x01);
            output_queue.push(0x02);
            output_queue.push(CLIENT_HASH_HI);
            output_queue.push(CLIENT_HASH_LO);

            rs485_send();
        }

        void BalboaSpa::ID_ack()
        {
            output_queue.push(client_id);
            output_queue.push(0xBF);
            output_queue.push(0x03);

            rs485_send();
        }

        void BalboaSpa::rs485_send()
        {
            // Add telegram length
            output_queue.unshift(output_queue.size() + 2);

            // Add CRC
            output_queue.push(crc8(output_queue, false));

            // Remember what we sent so check_channel_collision() can recognise its echo
            last_sent_len = output_queue[0];
            last_sent_crc = output_queue[output_queue.size() - 1];

            // Wrap telegram in SOF/EOF
            output_queue.unshift(0x7E);
            output_queue.push(0x7E);

            for (loop_index = 0; loop_index < output_queue.size(); loop_index++)
            {
                write(output_queue[loop_index]);
            }

            // print_msg(output_queue);

            flush();

            // DEBUG: print_msg(output_queue);
            output_queue.clear();
        }

        void BalboaSpa::print_msg(CircularBuffer<uint8_t, 100> &data)
        {
            std::stringstream debug_stream;
            // for (loop_index = 0; loop_index < (input_queue[1] + 2); loop_index++) {
            for (loop_index = 0; loop_index < data.size(); loop_index++)
            {
                received_byte = data[loop_index];
                if (received_byte < 0x0A)
                    debug_stream << "0";
                debug_stream << std::hex << received_byte;
                debug_stream << " ";
            }
            yield();
        }

        void BalboaSpa::decodeSettings()
        {
            ESP_LOGD(TAG, "Spa/config/status: Got config");
            spaConfig.pump1 = input_queue[5] & 0x03;
            spaConfig.pump2 = (input_queue[5] & 0x0C) >> 2;
            spaConfig.pump3 = (input_queue[5] & 0x30) >> 4;
            spaConfig.pump4 = (input_queue[5] & 0xC0) >> 6;
            spaConfig.pump5 = (input_queue[6] & 0x03);
            spaConfig.pump6 = (input_queue[6] & 0xC0) >> 6;
            spaConfig.light1 = (input_queue[7] & 0x03);
            spaConfig.light2 = (input_queue[7] >> 2) & 0x03;
            spaConfig.circ = ((input_queue[8] & 0x80) != 0);
            spaConfig.blower = ((input_queue[8] & 0x03) != 0);
            spaConfig.mister = ((input_queue[9] & 0x30) != 0);
            spaConfig.aux1 = ((input_queue[9] & 0x01) != 0);
            spaConfig.aux2 = ((input_queue[9] & 0x02) != 0);
            spaConfig.temperature_scale = input_queue[3] & 0x01; // Read temperature scale - 0 -> Farenheit, 1-> Celcius
            spaConfig.clock_mode = (input_queue[3] >> 1) & 0x1;  // Read clock mode - 0 -> 12h, 1-> 24h
            ESP_LOGD(TAG, "Spa/config/pumps1: %d", spaConfig.pump1);
            ESP_LOGD(TAG, "Spa/config/pumps2: %d", spaConfig.pump2);
            ESP_LOGD(TAG, "Spa/config/pumps3: %d", spaConfig.pump3);
            ESP_LOGD(TAG, "Spa/config/pumps4: %d", spaConfig.pump4);
            ESP_LOGD(TAG, "Spa/config/pumps5: %d", spaConfig.pump5);
            ESP_LOGD(TAG, "Spa/config/pumps6: %d", spaConfig.pump6);
            ESP_LOGD(TAG, "Spa/config/light1: %d", spaConfig.light1);
            ESP_LOGD(TAG, "Spa/config/light2: %d", spaConfig.light2);
            ESP_LOGD(TAG, "Spa/config/circ: %d", spaConfig.circ);
            ESP_LOGD(TAG, "Spa/config/blower: %d", spaConfig.blower);
            ESP_LOGD(TAG, "Spa/config/mister: %d", spaConfig.mister);
            ESP_LOGD(TAG, "Spa/config/aux1: %d", spaConfig.aux1);
            ESP_LOGD(TAG, "Spa/config/aux2: %d", spaConfig.aux2);
            ESP_LOGD(TAG, "Spa/config/temperature_scale: %d", spaConfig.temperature_scale);
            ESP_LOGD(TAG, "Spa/config/clock_mode: %d", spaConfig.clock_mode);
            spaConfig.valid = 1;
            config_request_status = 2;
            config_retries = 0;

            if (spa_temp_scale == TEMP_SCALE::UNDEFINED)
            {
                spa_temp_scale = static_cast<TEMP_SCALE>(spaConfig.temperature_scale);
            }
        }

        bool BalboaSpa::accept_current_temp(float temp_c)
        {
            // Spike filter for the current temperature, in Celsius so it does
            // not depend on the ESPHome display scale.
            //
            // Some spas report single out-of-line readings (heater or pump
            // start-up noise). A jump of more than 5 C from the last accepted
            // reading is only accepted once it has held within 0.5 C for 60
            // seconds, e.g. after refilling with cold water. Status packets are
            // only decoded when they change, so in practice that can take until
            // the next clock minute after the 60 seconds are up.
            static const float JUMP_THRESHOLD_C = 5.0f;
            static const float SETTLE_TOLERANCE_C = 0.5f;
            static const uint32_t SETTLE_TIME_MS = 60000;

            if (std::isnan(current_temp_baseline_c) ||
                std::fabs(temp_c - current_temp_baseline_c) <= JUMP_THRESHOLD_C)
            {
                current_temp_baseline_c = temp_c;
                pending_current_temp_c = NAN;
                return true;
            }

            uint32_t now = millis();
            if (std::isnan(pending_current_temp_c) ||
                std::fabs(temp_c - pending_current_temp_c) > SETTLE_TOLERANCE_C)
            {
                ESP_LOGD(TAG, "Spa/temperature/current: jump to %.2f C from %.2f C, waiting for it to settle",
                         temp_c, current_temp_baseline_c);
                pending_current_temp_c = temp_c;
                pending_current_temp_start = now;
                return false;
            }

            if (now - pending_current_temp_start < SETTLE_TIME_MS)
            {
                return false;
            }

            ESP_LOGD(TAG, "Spa/temperature/current: %.2f C held for %u s, accepting as new baseline",
                     temp_c, (unsigned int)(SETTLE_TIME_MS / 1000));
            current_temp_baseline_c = temp_c;
            pending_current_temp_c = NAN;
            return true;
        }

        void BalboaSpa::decodeState()
        {
            // 25:Flag Byte 20 - Set Temperature
            float temp_read = 0.0f;

            if (spa_temp_scale == TEMP_SCALE::C)
            {
                temp_read = input_queue[25] / 2.0f;
            }
            else if (spa_temp_scale == TEMP_SCALE::F)
            {
                temp_read = convert_f_to_c(input_queue[25]);
            }

            if (esphome_temp_scale == TEMP_SCALE::C &&
                temp_read >= ESPHOME_BALBOASPA_MIN_TEMPERATURE_C &&
                temp_read <= ESPHOME_BALBOASPA_MAX_TEMPERATURE_C)
            {
                spaState.target_temp = temp_read;
                ESP_LOGD(TAG, "Spa/temperature/target: %.2f C", temp_read);
            }
            else if (esphome_temp_scale == TEMP_SCALE::F &&
                     temp_read >= ESPHOME_BALBOASPA_MIN_TEMPERATURE_F &&
                     temp_read <= ESPHOME_BALBOASPA_MAX_TEMPERATURE_F)
            {
                spaState.target_temp = convert_c_to_f(temp_read);
                ESP_LOGD(TAG, "Spa/temperature/target: %.2f F", temp_read);
            }
            else
            {
                ESP_LOGW(TAG, "Spa/temperature/target INVALID %u %.2f %d %d",
                         input_queue[25], temp_read, spaConfig.temperature_scale, esphome_temp_scale);
            }

            // 7:Flag Byte 2 - Actual temperature
            if (input_queue[7] != 0xFF)
            {
                if (spa_temp_scale == TEMP_SCALE::C)
                {
                    temp_read = input_queue[7] / 2.0f;
                }
                else if (spa_temp_scale == TEMP_SCALE::F)
                {
                    temp_read = convert_f_to_c(input_queue[7]);
                }

                if (temp_read < 1.0f || temp_read > 80.0f)
                {
                    // Below freezing, near boiling, or the spa scale is still
                    // unknown (temp_read stays 0). Definitely invalid.
                    ESP_LOGW(TAG, "Spa/temperature/current INVALID %u %.2f %d",
                             input_queue[7], temp_read, spaConfig.temperature_scale);
                }
                else if (!accept_current_temp(temp_read))
                {
                    // Sudden jump, held back until it settles
                }
                else if (esphome_temp_scale == TEMP_SCALE::C)
                {
                    spaState.current_temp = temp_read;
                    ESP_LOGD(TAG, "Spa/temperature/current: %.2f C", temp_read);
                }
                else if (esphome_temp_scale == TEMP_SCALE::F)
                {
                    spaState.current_temp = convert_c_to_f(temp_read);
                    ESP_LOGD(TAG, "Spa/temperature/current: %.2f F", temp_read);
                }
                else
                {
                    ESP_LOGW(TAG, "Spa/temperature/current INVALID %u %.2f %d %d",
                             input_queue[7], temp_read, spaConfig.temperature_scale, esphome_temp_scale);
                }
            }

            // 8:Flag Byte 3 Hour & 9:Flag Byte 4 Minute => Time

            target_hour = input_queue[8];
            target_minute = input_queue[9];

            if (target_hour != spaState.hour || target_minute != spaState.minutes)
            {
                // Do not trigger a new state for clock
                // newState = true;
                // ESP_LOGD(TAG, "Spa/time/state %s", s.c_str());
                spaState.hour = target_hour;
                spaState.minutes = target_minute;
            }

            spaState.rest_mode = input_queue[10];

            // 15:Flags Byte 10 / Heat status, Temp Range
            spaState.heat_state = bitRead(input_queue[15], 4);

            double spa_component_state = bitRead(input_queue[15], 2);
            if (spa_component_state != spaState.highrange)
            {
                ESP_LOGD(TAG, "Spa/highrange/state: %.0f", spa_component_state); // LOW
                spaState.highrange = spa_component_state;
            }

            // 16:Flags Byte 11 - Multi-speed jet pumps (2 bits each: 0=OFF, 1=LOW, 2=HIGH)
            spa_component_state = (input_queue[16] & 0x03); // Bits 0-1 for jet1
            if (spa_component_state != spaState.jet1)
            {
                ESP_LOGD(TAG, "Spa/jet_1/state: %.0f", spa_component_state);
                spaState.jet1 = spa_component_state;
            }

            spa_component_state = (input_queue[16] & 0x0C) >> 2; // Bits 2-3 for jet2
            if (spa_component_state != spaState.jet2)
            {
                ESP_LOGD(TAG, "Spa/jet_2/state: %.0f", spa_component_state);
                spaState.jet2 = spa_component_state;
            }

            spa_component_state = (input_queue[16] & 0x30) >> 4; // Bits 4-5 for jet3
            if (spa_component_state != spaState.jet3)
            {
                ESP_LOGD(TAG, "Spa/jet_3/state: %.0f", spa_component_state);
                spaState.jet3 = spa_component_state;
            }

            spa_component_state = (input_queue[16] & 0xC0) >> 6; // Bits 6-7 for jet4
            if (spa_component_state != spaState.jet4)
            {
                ESP_LOGD(TAG, "Spa/jet_4/state: %.0f", spa_component_state);
                spaState.jet4 = spa_component_state;
            }

            // 18:Flags Byte 13
            spa_component_state = bitRead(input_queue[18], 1);
            if (spa_component_state != spaState.circulation)
            {
                ESP_LOGD(TAG, "Spa/circ/state: %.0f", spa_component_state);
                spaState.circulation = spa_component_state;
            }

            spa_component_state = bitRead(input_queue[18], 2);
            if (spa_component_state != spaState.blower)
            {
                ESP_LOGD(TAG, "Spa/blower/state: %.0f", spa_component_state);
                spaState.blower = spa_component_state;
            }

            spa_component_state = input_queue[19] == 0x03;
            // 19:Flags Byte 14
            if (spa_component_state != spaState.light)
            {
                ESP_LOGD(TAG, "Spa/light/state: %.0f", spa_component_state);
                spaState.light = spa_component_state;
            }

            spa_component_state = (input_queue[19] & 0x0C) >> 2; // Check bits 2-3 for light2;
            if (spa_component_state != spaState.light2)
            {
                ESP_LOGD(TAG, "Spa/light2/state: %.0f", spa_component_state);
                spaState.light2 = spa_component_state;
            }

            // 24:Flags Byte 19 - Cleanup Cycle (bits 0-3: 0x0C=ON, 0x04=OFF, 0x00=N/A)
            spa_component_state = ((input_queue[24] & 0x0F) == CLEANUP_CYCLE_ACTIVE_VALUE) ? 1 : 0;
            if (spa_component_state != spaState.cleanup_cycle)
            {
                ESP_LOGD(TAG, "Spa/cleanup_cycle/state: %.0f", spa_component_state);
                spaState.cleanup_cycle = spa_component_state;
            }

            // Parse reminder type from byte 6 of the status update (0x13 message)
            // 0x00=None, 0x04=Clean filter, 0x0A=Check pH, 0x09=Check sanitizer, 0x1E=Fault
            uint8_t reminder_value = input_queue[STATUS_UPDATE_REMINDER_BYTE];
            if (reminder_value != spaState.reminder)
            {
                ESP_LOGD(TAG, "Spa/reminder/state: 0x%02X", reminder_value);
                spaState.reminder = reminder_value;
            }

            // 29:M8 cycle time (payload byte 24): 0 = off, else minutes.
            // Only present in the longer status messages of newer firmware.
            if (input_queue[1] >= 30)
            {
                uint8_t m8_cycle_time = input_queue[29];
                if (m8_cycle_time != spaState.m8_cycle_time)
                {
                    ESP_LOGD(TAG, "Spa/m8_cycle_time/state: %u", m8_cycle_time);
                    spaState.m8_cycle_time = m8_cycle_time;
                }
            }

            // TODO: callback on newState

            last_state_crc = input_queue[input_queue[1]];
        }

        void BalboaSpa::decodeFilterSettings()
        {
            spaFilterSettings.filter1_hour = input_queue[5];
            spaFilterSettings.filter1_minute = input_queue[6];
            spaFilterSettings.filter1_duration_hour = input_queue[7];
            spaFilterSettings.filter1_duration_minute = input_queue[8];
            spaFilterSettings.filter2_enable = bitRead(input_queue[9], 7);                             // check
            spaFilterSettings.filter2_hour = input_queue[9] ^ (spaFilterSettings.filter2_enable << 7); // check
            spaFilterSettings.filter2_minute = input_queue[10];
            spaFilterSettings.filter2_duration_hour = input_queue[11];
            spaFilterSettings.filter2_duration_minute = input_queue[12];

            // Filter 1 time conversion
            static PROGMEM const char *format_string = R"({"start":"%.2i:%.2i","duration":"%.2i:%.2i"} )";
            const auto payload_length = std::snprintf(nullptr, 0, format_string, spaFilterSettings.filter1_hour, spaFilterSettings.filter1_minute, spaFilterSettings.filter1_duration_hour, spaFilterSettings.filter1_duration_minute);

            char filter_payload[payload_length + 1];
            std::memset(filter_payload, 0, payload_length + 1);
            std::snprintf(filter_payload, payload_length + 1, format_string, spaFilterSettings.filter1_hour, spaFilterSettings.filter1_minute, spaFilterSettings.filter1_duration_hour, spaFilterSettings.filter1_duration_minute);
            ESP_LOGD(TAG, "Spa/filter1/state: %s", filter_payload);

            // Filter 2 time conversion
            ESP_LOGD(TAG, "Spa/filter2_enabled/state: %s", spaFilterSettings.filter2_enable == 1 ? STRON : STROFF);
            std::snprintf(filter_payload, payload_length + 1, format_string, spaFilterSettings.filter2_hour, spaFilterSettings.filter2_minute, spaFilterSettings.filter2_duration_hour, spaFilterSettings.filter2_duration_minute);
            ESP_LOGD(TAG, "Spa/filter2/state: %s", filter_payload);

            filtersettings_request_status = 2;
            filtersettings_received_time = millis(); // Restart the periodic refresh window

            // Notify listeners about filter settings update
            for (const auto &listener : this->listeners_)
            {
                listener(&spaState);
            }

            // Notify filter listeners about filter settings update
            for (const auto &filter_listener : this->filter_listeners_)
            {
                filter_listener(&spaFilterSettings);
            }

            // Update CRC state to prevent reprocessing the same message
            last_state_crc = input_queue[input_queue[1]];
        }

        void BalboaSpa::decodeInfo()
        {
            // Payload byte N is input_queue[5 + N]; the payload ends before the
            // CRC at input_queue[len]. Need through byte 20 (DIP switches).
            uint8_t len = input_queue[1];
            if (len < 26)
            {
                ESP_LOGW(TAG, "Spa/info: response too short (%u bytes)", len);
                return;
            }

            char buf[24];
            // 0-3: software ID, shown as M<b0>_<b1> V<b2>.<b3>
            snprintf(buf, sizeof(buf), "M%u_%u V%u.%u", input_queue[5], input_queue[6], input_queue[7], input_queue[8]);
            spaInfo.software_id = buf;

            // 4-11: system model number, ASCII
            spaInfo.model.clear();
            for (uint8_t i = 9; i <= 16; i++)
            {
                char ch = (char)input_queue[i];
                if (ch >= 0x20 && ch < 0x7F)
                    spaInfo.model += ch;
            }
            while (!spaInfo.model.empty() && spaInfo.model.back() == ' ')
                spaInfo.model.pop_back();

            // 12: current configuration setup number
            snprintf(buf, sizeof(buf), "%u", input_queue[17]);
            spaInfo.setup_number = buf;

            // 13-16: configuration signature
            snprintf(buf, sizeof(buf), "%02X%02X%02X%02X", input_queue[18], input_queue[19], input_queue[20], input_queue[21]);
            spaInfo.config_signature = buf;

            // 19-20: DIP switches, LSB first (bit 0 of byte 19 = position 1)
            uint16_t dips = input_queue[24] | (input_queue[25] << 8);
            spaInfo.dip_switches.clear();
            for (uint8_t i = 0; i < 10; i++)
                spaInfo.dip_switches += ((dips >> i) & 0x01) ? '1' : '0';

            spaInfo.valid = true;
            info_request_status = 2;
            info_retries = 0;
            ESP_LOGI(TAG, "Spa/info: software %s, model %s, setup %s, signature %s, DIP %s",
                     spaInfo.software_id.c_str(), spaInfo.model.c_str(), spaInfo.setup_number.c_str(),
                     spaInfo.config_signature.c_str(), spaInfo.dip_switches.c_str());
        }

        void BalboaSpa::decodePreferences()
        {
            // Need through payload byte 8 (M8) at input_queue[13]
            uint8_t len = input_queue[1];
            if (len < 14)
            {
                ESP_LOGW(TAG, "Spa/preferences: response too short (%u bytes)", len);
                return;
            }

            // 5: clean-up cycle, 0 = off, 1-8 = 30 min steps
            uint8_t cleanup = input_queue[10];
            if (cleanup <= 8 && cleanup != spaState.cleanup_cycle_duration)
            {
                ESP_LOGD(TAG, "Spa/cleanup_cycle_duration/state: %u min", cleanup * 30);
                spaState.cleanup_cycle_duration = cleanup;
            }

            // 8: M8 artificial intelligence, 0 = off, 1 = on
            uint8_t m8 = input_queue[13] ? 1 : 0;
            if (m8 != spaState.m8)
            {
                ESP_LOGD(TAG, "Spa/m8/state: %u", m8);
                spaState.m8 = m8;
            }

            preferences_request_status = 2;
            preferences_retries = 0;
        }

        void BalboaSpa::decodeFault()
        {
            spaFaultLog.total_entries = input_queue[5];
            spaFaultLog.current_entry = input_queue[6];
            spaFaultLog.fault_code = input_queue[7];
            switch (spaFaultLog.fault_code)
            { // this is a inelegant way to do it, a lookup table would be better
            case 15:
                spaFaultLog.fault_message = "Sensors are out of sync";
                break;
            case 16:
                spaFaultLog.fault_message = "The water flow is low";
                break;
            case 17:
                spaFaultLog.fault_message = "The water flow has failed";
                break;
            case 18:
                spaFaultLog.fault_message = "The settings have been reset";
                break;
            case 19:
                spaFaultLog.fault_message = "Priming Mode";
                break;
            case 20:
                spaFaultLog.fault_message = "The clock has failed";
                break;
            case 21:
                spaFaultLog.fault_message = "The settings have been reset";
                break;
            case 22:
                spaFaultLog.fault_message = "Program memory failure";
                break;
            case 26:
                spaFaultLog.fault_message = "Sensors are out of sync -- Call for service";
                break;
            case 27:
                spaFaultLog.fault_message = "The heater is dry";
                break;
            case 28:
                spaFaultLog.fault_message = "The heater may be dry";
                break;
            case 29:
                spaFaultLog.fault_message = "The water is too hot";
                break;
            case 30:
                spaFaultLog.fault_message = "The heater is too hot";
                break;
            case 31:
                spaFaultLog.fault_message = "Sensor A Fault";
                break;
            case 32:
                spaFaultLog.fault_message = "Sensor B Fault";
                break;
            case 34:
                spaFaultLog.fault_message = "A pump may be stuck on";
                break;
            case 35:
                spaFaultLog.fault_message = "Hot fault";
                break;
            case 36:
                spaFaultLog.fault_message = "The GFCI test failed";
                break;
            case 37:
                spaFaultLog.fault_message = "Standby Mode (Hold Mode)";
                break;
            default:
                spaFaultLog.fault_message = "Unknown error";
                break;
            }
            spaFaultLog.days_ago = input_queue[8];
            spaFaultLog.hour = input_queue[9];
            spaFaultLog.minutes = input_queue[10];
            ESP_LOGD(TAG, "Spa/fault/Entries: %d", spaFaultLog.total_entries);
            ESP_LOGD(TAG, "Spa/fault/Entry: %d", spaFaultLog.current_entry);
            ESP_LOGD(TAG, "Spa/fault/Code: %d", spaFaultLog.fault_code);
            ESP_LOGD(TAG, "Spa/fault/Message: %s", spaFaultLog.fault_message.c_str());
            ESP_LOGD(TAG, "Spa/fault/DaysAgo: %d", spaFaultLog.days_ago);
            ESP_LOGD(TAG, "Spa/fault/Hours: %d", spaFaultLog.hour);
            ESP_LOGD(TAG, "Spa/fault/Minutes: %d", spaFaultLog.minutes);
            faultlog_request_status = 2;
            faultlog_retries = 0;
            // ESP_LOGD(TAG, "Spa/debug/faultlog_request_status: have the faultlog, #2");

            // Notify fault log listeners
            for (const auto &listener : this->fault_log_listeners_)
            {
                listener(&spaFaultLog);
            }

            // Update CRC state to prevent reprocessing the same message
            last_state_crc = input_queue[input_queue[1]];
        }

        bool BalboaSpa::is_communicating()
        {
            return client_id != 0;
        }

        void BalboaSpa::set_spa_temp_scale(TEMP_SCALE scale)
        {
            spa_temp_scale = scale;
        }

        void BalboaSpa::set_esphome_temp_scale(TEMP_SCALE scale)
        {
            esphome_temp_scale = scale;
        }

        void BalboaSpa::set_client_id(uint8_t id)
        {
            if (id >= 1 && id <= 0x2F)
            {
                client_id_override = id;
                use_client_id_override = true;
                ESP_LOGD(TAG, "Client ID override set to %d", id);
            }
            else
            {
                ESP_LOGW(TAG, "Invalid client ID override %d, must be between 1 and 47", id);
            }
        }

        float BalboaSpa::convert_c_to_f(float c)
        {
            return (c * 9.0 / 5.0) + 32.0;
        }

        float BalboaSpa::convert_f_to_c(float f)
        {
            return (f - 32.0) * 5.0 / 9.0;
        }
    } // namespace balboa_spa
} // namespace esphome

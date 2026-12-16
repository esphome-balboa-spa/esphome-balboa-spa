#include "cleanup_cycle_select.h"
#include "esphome/core/log.h"

namespace esphome
{
    namespace balboa_spa
    {
        static const char *TAG = "balboa_spa.select";

        // Must match the options list in select/__init__.py
        static const char *const CLEANUP_OPTIONS[] = {"Off", "0.5 h", "1 h", "1.5 h", "2 h", "2.5 h", "3 h", "3.5 h", "4 h"};
        static const uint8_t CLEANUP_OPTION_COUNT = sizeof(CLEANUP_OPTIONS) / sizeof(CLEANUP_OPTIONS[0]);

        void CleanupCycleSelect::set_parent(BalboaSpa *parent)
        {
            parent_ = parent;
            parent->enable_preferences_requests();
            parent->register_listener([this](SpaState *spaState)
                                      { this->update(spaState); });
        }

        void CleanupCycleSelect::update(SpaState *spaState)
        {
            uint8_t value = spaState->cleanup_cycle_duration;
            if (value >= CLEANUP_OPTION_COUNT || value == last_value_)
            {
                return; // not reported yet (254) or unchanged
            }
            last_value_ = value;
            this->publish_state(std::string(CLEANUP_OPTIONS[value]));
        }

        void CleanupCycleSelect::control(const std::string &value)
        {
            for (uint8_t i = 0; i < CLEANUP_OPTION_COUNT; i++)
            {
                if (value == CLEANUP_OPTIONS[i])
                {
                    // The spa broadcasts its preferences after the change,
                    // which updates this select through update().
                    parent_->set_cleanup_cycle_duration(i);
                    return;
                }
            }
            ESP_LOGW(TAG, "Unknown clean-up cycle option: %s", value.c_str());
        }

    } // namespace balboa_spa
} // namespace esphome

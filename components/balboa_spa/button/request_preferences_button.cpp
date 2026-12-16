#include "request_preferences_button.h"
#include "esphome/core/log.h"

namespace esphome
{
    namespace balboa_spa
    {
        static const char *TAG = "balboa_spa.button";

        void RequestPreferencesButton::set_parent(BalboaSpa *parent)
        {
            parent_ = parent;
            parent->enable_preferences_requests();
        }

        void RequestPreferencesButton::press_action()
        {
            ESP_LOGD(TAG, "Request preferences button pressed");
            parent_->request_preferences_update();
        }

    } // namespace balboa_spa
} // namespace esphome

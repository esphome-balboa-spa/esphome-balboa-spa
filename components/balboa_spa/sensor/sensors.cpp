#include "esphome/core/log.h"
#include "sensors.h"

namespace esphome
{
    namespace balboa_spa
    {

        static const char *TAG = "BalboaSpa.sensors";

        void BalboaSpaSensors::set_parent(BalboaSpa *parent)
        {
            parent_ = parent;
            parent->register_listener([this](SpaState *spaState)
                                      { this->update(spaState); });
        }

        void BalboaSpaSensors::update(SpaState *spaState)
        {
            uint8_t sensor_state_value;

            switch (sensor_type)
            {
            case BalboaSpaSensorType::BLOWER:
                sensor_state_value = spaState->blower;
                break;
            case BalboaSpaSensorType::HIGHRANGE:
                sensor_state_value = spaState->highrange;
                break;
            case BalboaSpaSensorType::CIRCULATION:
                sensor_state_value = spaState->circulation;
                break;
            case BalboaSpaSensorType::RESTMODE:
                sensor_state_value = spaState->rest_mode;
                if (sensor_state_value == 254)
                {
                    // This indicate no value
                    return;
                }
                break;
            case BalboaSpaSensorType::HEATSTATE:
                sensor_state_value = spaState->heat_state;
                if (sensor_state_value == 254)
                {
                    // no value
                    return;
                }
                break;
            case BalboaSpaSensorType::CHANNEL:
                // Channel the spa assigned us on the RS-485 bus; 0 = unregistered.
                // Status updates keep arriving while unregistered, so a drop to 0
                // is published too.
                sensor_state_value = parent_->get_client_id();
                break;
            case BalboaSpaSensorType::M8_CYCLE_TIME:
                sensor_state_value = spaState->m8_cycle_time;
                if (sensor_state_value == 254)
                {
                    // not reported by this spa's firmware (yet)
                    return;
                }
                break;
            default:
                ESP_LOGD(TAG, "Spa/Sensors/UnknownSensorType: SensorType Number: %d", static_cast<int>(sensor_type));
                // Unknown enum value. Ignore
                return;
            }

            if (this->state != sensor_state_value)
            {
                this->publish_state(sensor_state_value);
            }
        }
    }
}
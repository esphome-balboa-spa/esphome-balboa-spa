#include "spa_info_text_sensor.h"

namespace esphome
{
    namespace balboa_spa
    {

        void SpaInfoTextSensor::set_parent(BalboaSpa *parent)
        {
            this->parent_ = parent;
            parent->enable_info_requests();
            parent->register_listener([this](SpaState *spaState)
                                      { this->update(this->parent_->get_current_info()); });
        }

        void SpaInfoTextSensor::update(const SpaInfo &info)
        {
            if (!info.valid)
            {
                return;
            }

            const std::string *value;
            switch (field_)
            {
            case Field::SOFTWARE_ID:
                value = &info.software_id;
                break;
            case Field::MODEL:
                value = &info.model;
                break;
            case Field::SETUP_NUMBER:
                value = &info.setup_number;
                break;
            case Field::CONFIG_SIGNATURE:
                value = &info.config_signature;
                break;
            case Field::DIP_SWITCHES:
                value = &info.dip_switches;
                break;
            default:
                return;
            }

            // Static for a given spa, but re-requesting it may change nothing,
            // so only publish on change.
            if (!this->has_state() || this->state != *value)
            {
                this->publish_state(*value);
            }
        }

    } // namespace balboa_spa
} // namespace esphome

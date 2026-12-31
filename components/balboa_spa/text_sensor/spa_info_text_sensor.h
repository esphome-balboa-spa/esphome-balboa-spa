#pragma once

#include "esphome/components/text_sensor/text_sensor.h"
#include "../balboaspa.h"

namespace esphome
{
    namespace balboa_spa
    {

        // One field of the Information Response (0x24): software ID, model,
        // setup number, configuration signature or DIP switch positions.
        class SpaInfoTextSensor : public text_sensor::TextSensor
        {
        public:
            enum class Field : uint8_t
            {
                SOFTWARE_ID = 1,
                MODEL = 2,
                SETUP_NUMBER = 3,
                CONFIG_SIGNATURE = 4,
                DIP_SWITCHES = 5,
            };

            void set_parent(BalboaSpa *parent);
            void set_field(Field field) { field_ = field; }
            void update(const SpaInfo &info);

        private:
            BalboaSpa *parent_{nullptr};
            Field field_{Field::SOFTWARE_ID};
        };

    } // namespace balboa_spa
} // namespace esphome

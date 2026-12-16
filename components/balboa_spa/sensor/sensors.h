#pragma once

#include <string>

#include "esphome/components/sensor/sensor.h"
#include "../balboaspa.h"

namespace esphome
{
  namespace balboa_spa
  {

    class BalboaSpaSensors : public sensor::Sensor
    {
    public:
      enum class BalboaSpaSensorType : uint8_t
      {
        BLOWER = 1,
        HIGHRANGE = 2,
        CIRCULATION = 3,
        RESTMODE = 4,
        HEATSTATE = 5,
        CHANNEL = 6,
        M8_CYCLE_TIME = 7,
      };

    public:
      BalboaSpaSensors() {};
      void update(SpaState *spaState);

      void set_parent(BalboaSpa *parent);
      void set_sensor_type(BalboaSpaSensorType _type) { sensor_type = _type; }

    private:
      BalboaSpaSensorType sensor_type;
      BalboaSpa *parent_ = nullptr;
    };

  } // namespace balboa_spa
} // namespace esphome

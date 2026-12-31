#pragma once

#include "esphome/core/component.h"
#include "esphome/components/switch/switch.h"
#include "../balboaspa.h"

namespace esphome
{
  namespace balboa_spa
  {

    class BlowerSwitch : public switch_::Switch
    {
    public:
      BlowerSwitch() {};
      void update(const SpaState *spaState);
      void set_parent(BalboaSpa *parent);
      void set_toggle_retry_delay(uint32_t value) { this->toggle_retry_delay_ = value; }
      void set_max_toggle_attempts(uint8_t value) { this->max_toggle_attempts_ = value; }

    protected:
      void write_state(bool state) override;

    private:
      void toggle_blower();
      BalboaSpa *spa = nullptr;
      ToggleStateMaybe setState = ToggleStateMaybe::DONT_KNOW;
      uint32_t toggle_time_ = 0; // millis() when the last toggle was queued
      uint32_t toggle_retry_delay_ = ESPHOME_BALBOASPA_TOGGLE_RETRY_DELAY_MS;
      uint8_t toggle_attempts_ = 0;
      uint8_t max_toggle_attempts_ = 5;
    };

  } // namespace balboa_spa
} // namespace esphome

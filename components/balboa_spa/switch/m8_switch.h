#pragma once

#include "esphome/core/component.h"
#include "esphome/components/switch/switch.h"
#include "../balboaspa.h"

namespace esphome
{
  namespace balboa_spa
  {

    // M8 artificial intelligence (Set Preference 0x27, code 0x06)
    class M8Switch : public switch_::Switch
    {
    public:
      M8Switch() {};
      void update(SpaState *spaState);
      void set_parent(BalboaSpa *parent);

    protected:
      void write_state(bool state) override;

    private:
      BalboaSpa *spa{nullptr};
      bool published_ = false;
    };

  } // namespace balboa_spa
} // namespace esphome

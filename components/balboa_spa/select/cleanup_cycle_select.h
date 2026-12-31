#pragma once

#include "esphome/components/select/select.h"
#include "../balboaspa.h"

namespace esphome
{
    namespace balboa_spa
    {

        // Clean-up cycle duration preference (Set Preference 0x27, code 0x03).
        // Options are, in order: Off, 0.5 h, 1 h, ... 4 h; the option index is
        // the value the spa uses (0 = off, 1-8 = 30 minute steps).
        class CleanupCycleSelect : public select::Select
        {
        public:
            void set_parent(BalboaSpa *parent);
            void update(SpaState *spaState);

        protected:
            void control(const std::string &value) override;

        private:
            BalboaSpa *parent_{nullptr};
            uint8_t last_value_{254};
        };

    } // namespace balboa_spa
} // namespace esphome

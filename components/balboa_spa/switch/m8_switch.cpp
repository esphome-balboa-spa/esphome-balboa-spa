#include "m8_switch.h"

namespace esphome
{
    namespace balboa_spa
    {
        void M8Switch::update(SpaState *spaState)
        {
            // 254 until the spa has sent its preferences
            if (spaState->m8 == 254)
            {
                return;
            }
            bool on = spaState->m8 == 1;
            if (!published_ || this->state != on)
            {
                this->publish_state(on);
                published_ = true;
            }
        }

        void M8Switch::set_parent(BalboaSpa *parent)
        {
            spa = parent;
            parent->enable_preferences_requests();
            parent->register_listener([this](SpaState *spaState)
                                      { this->update(spaState); });
        }

        void M8Switch::write_state(bool state)
        {
            // The spa broadcasts its preferences after the change, which
            // updates the switch through update().
            spa->set_m8(state);
        }

    } // namespace balboa_spa
} // namespace esphome

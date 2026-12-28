import logging

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_ID

_LOGGER = logging.getLogger(__name__)

DEPENDENCIES = ['uart']

CONF_SPA_ID = "balboa_spa_id"
CONF_SPA_TEMP_SCALE = "spa_temp_scale"
CONF_ESPHOME_TEMP_SCALE = "esphome_temp_scale"
CONF_CLIENT_ID = "client_id"
CONF_MAX_TOGGLE_ATTEMPTS = "max_toggle_attempts"
CONF_TOGGLE_RETRY_DELAY = "toggle_retry_delay"
CONF_DISCARD_UPDATES = "discard_updates"

# discard_updates counted polls, back when the polling interval was fixed at 50ms
DISCARD_UPDATE_MS = 50

balboa_spa_ns = cg.esphome_ns.namespace('balboa_spa')
BalboaSpa = balboa_spa_ns.class_('BalboaSpa', cg.PollingComponent, uart.UARTDevice)

TEMP_SCALE = balboa_spa_ns.enum("TEMP_SCALE")
# AUTO leaves the scale undefined so it is read from the spa's config message
SPA_TEMP_SCALES = {
 "AUTO": TEMP_SCALE.UNDEFINED,
 "F": TEMP_SCALE.F,
 "C": TEMP_SCALE.C,
}
ESPHOME_TEMP_SCALES = {
 "F": TEMP_SCALE.F,
 "C": TEMP_SCALE.C,
}

def _deprecated_discard_updates(value):
    value = cv.positive_int(value)
    _LOGGER.warning(
        "'discard_updates' is deprecated, use 'toggle_retry_delay: %dms' instead",
        value * DISCARD_UPDATE_MS,
    )
    return value

# Options shared by the jet switches, jet fans and blower switch
TOGGLE_SCHEMA = {
    cv.Optional(CONF_MAX_TOGGLE_ATTEMPTS, default=5): cv.positive_int,
    cv.Exclusive(CONF_TOGGLE_RETRY_DELAY, "toggle_retry"): cv.positive_time_period_milliseconds,
    cv.Exclusive(CONF_DISCARD_UPDATES, "toggle_retry"): _deprecated_discard_updates,
}

def apply_toggle_options(var, conf):
    if CONF_MAX_TOGGLE_ATTEMPTS in conf:
        cg.add(var.set_max_toggle_attempts(conf[CONF_MAX_TOGGLE_ATTEMPTS]))
    if CONF_TOGGLE_RETRY_DELAY in conf:
        cg.add(var.set_toggle_retry_delay(conf[CONF_TOGGLE_RETRY_DELAY]))
    elif CONF_DISCARD_UPDATES in conf:
        cg.add(var.set_toggle_retry_delay(conf[CONF_DISCARD_UPDATES] * DISCARD_UPDATE_MS))

CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(BalboaSpa),
    cv.Optional(CONF_SPA_TEMP_SCALE, default="AUTO"): cv.enum(SPA_TEMP_SCALES, upper=True),
    cv.Optional(CONF_ESPHOME_TEMP_SCALE, default="C"): cv.enum(ESPHOME_TEMP_SCALES, upper=True),
    cv.Optional(CONF_CLIENT_ID): cv.int_range(min=1, max=47),
}).extend(cv.polling_component_schema("10ms")).extend(uart.UART_DEVICE_SCHEMA)

def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    yield cg.register_component(var, config)

    if spa_temp_scale_conf := config.get(CONF_SPA_TEMP_SCALE):
        cg.add(var.set_spa_temp_scale(spa_temp_scale_conf))

    if esphome_temp_scale_conf := config.get(CONF_ESPHOME_TEMP_SCALE):
        cg.add(var.set_esphome_temp_scale(esphome_temp_scale_conf))

    if client_id_conf := config.get(CONF_CLIENT_ID):
        cg.add(var.set_client_id(client_id_conf))

    yield uart.register_uart_device(var, config)

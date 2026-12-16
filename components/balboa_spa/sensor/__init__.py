import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import DEVICE_CLASS_DURATION, ENTITY_CATEGORY_DIAGNOSTIC, UNIT_MINUTE

from .. import (
    balboa_spa_ns,
    BalboaSpa,
    CONF_SPA_ID
)

DEPENDENCIES = ["balboa_spa"]

SpaSensor = balboa_spa_ns.class_("BalboaSpaSensors", sensor.Sensor)
SpaSensorTypeEnum = SpaSensor.enum("BalboaSpaSensorType", True)

SpaFaultLogSensor = balboa_spa_ns.class_("BalboaSpaFaultLogSensors", sensor.Sensor)
SpaFaultLogSensorTypeEnum = SpaFaultLogSensor.enum("BalboaSpaFaultLogSensorType", True)

CONF_BLOWER = "blower"
CONF_HIGHRANGE = "highrange"
CONF_CIRCULATION = "circulation"
CONF_RESTMODE = "restmode"
CONF_HEATSTATE = "heatstate"
CONF_CHANNEL = "channel"
CONF_M8_CYCLE_TIME = "m8_cycle_time"
CONF_FAULT_CODE = "fault_code"
CONF_FAULT_TOTAL_ENTRIES = "fault_total_entries"
CONF_FAULT_CURRENT_ENTRY = "fault_current_entry"
CONF_FAULT_DAYS_AGO = "fault_days_ago"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_SPA_ID): cv.use_id(BalboaSpa),
        cv.Optional(CONF_BLOWER): sensor.sensor_schema(
            SpaSensor,
        ),
        cv.Optional(CONF_HIGHRANGE): sensor.sensor_schema(
            SpaSensor,
        ),
        cv.Optional(CONF_CIRCULATION): sensor.sensor_schema(
            SpaSensor,
        ),
        cv.Optional(CONF_RESTMODE): sensor.sensor_schema(
            SpaSensor,
        ),
        cv.Optional(CONF_HEATSTATE): sensor.sensor_schema(
            SpaSensor,
        ),
        cv.Optional(CONF_CHANNEL): sensor.sensor_schema(
            SpaSensor,
            icon="mdi:lan",
            accuracy_decimals=0,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ),
        cv.Optional(CONF_M8_CYCLE_TIME): sensor.sensor_schema(
            SpaSensor,
            unit_of_measurement=UNIT_MINUTE,
            device_class=DEVICE_CLASS_DURATION,
            accuracy_decimals=0,
            icon="mdi:timer-cog-outline",
        ),
        cv.Optional(CONF_FAULT_CODE): sensor.sensor_schema(
            SpaFaultLogSensor,
        ),
        cv.Optional(CONF_FAULT_TOTAL_ENTRIES): sensor.sensor_schema(
            SpaFaultLogSensor,
        ),
        cv.Optional(CONF_FAULT_CURRENT_ENTRY): sensor.sensor_schema(
            SpaFaultLogSensor,
        ),
        cv.Optional(CONF_FAULT_DAYS_AGO): sensor.sensor_schema(
            SpaFaultLogSensor,
        ),
    })

async def to_code(config):
    parent = await cg.get_variable(config[CONF_SPA_ID])

    for sensor_type in [CONF_BLOWER, CONF_HIGHRANGE, CONF_CIRCULATION, CONF_RESTMODE, CONF_HEATSTATE, CONF_CHANNEL, CONF_M8_CYCLE_TIME]:
        if conf := config.get(sensor_type):
            var = await sensor.new_sensor(conf)
            cg.add(var.set_parent(parent))
            sensor_type_value = getattr(SpaSensorTypeEnum, sensor_type.upper())
            cg.add(var.set_sensor_type(sensor_type_value))
    
    for sensor_type in [CONF_FAULT_CODE, CONF_FAULT_TOTAL_ENTRIES, CONF_FAULT_CURRENT_ENTRY, CONF_FAULT_DAYS_AGO]:
        if conf := config.get(sensor_type):
            var = await sensor.new_sensor(conf)
            cg.add(var.set_parent(parent))
            sensor_type_value = getattr(SpaFaultLogSensorTypeEnum, sensor_type.upper())
            cg.add(var.set_sensor_type(sensor_type_value))

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select
from esphome.const import ENTITY_CATEGORY_CONFIG

from .. import balboa_spa_ns, BalboaSpa, CONF_SPA_ID

DEPENDENCIES = ["balboa_spa"]

CleanupCycleSelect = balboa_spa_ns.class_("CleanupCycleSelect", select.Select)

CONF_CLEANUP_CYCLE = "cleanup_cycle"

# Index = value the spa uses: 0 = off, 1-8 = 30 minute steps.
# Must match CLEANUP_OPTIONS in cleanup_cycle_select.cpp
CLEANUP_CYCLE_OPTIONS = ["Off", "0.5 h", "1 h", "1.5 h", "2 h", "2.5 h", "3 h", "3.5 h", "4 h"]

CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(CONF_SPA_ID): cv.use_id(BalboaSpa),
    cv.Optional(CONF_CLEANUP_CYCLE): select.select_schema(
        CleanupCycleSelect,
        icon="mdi:broom",
        entity_category=ENTITY_CATEGORY_CONFIG,
    ),
})

async def to_code(config):
    parent = await cg.get_variable(config[CONF_SPA_ID])
    if conf := config.get(CONF_CLEANUP_CYCLE):
        var = await select.new_select(conf, options=CLEANUP_CYCLE_OPTIONS)
        cg.add(var.set_parent(parent))

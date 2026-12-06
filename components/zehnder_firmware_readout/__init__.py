import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import canbus
from esphome.const import CONF_ID

DEPENDENCIES = ["canbus"]
ns = cg.esphome_ns.namespace("zehnder_firmware_readout")
Readout = ns.class_("Readout", cg.Component)


def distinct_nodes(config):
    if config["target_node"] == config["source_node"]:
        raise cv.Invalid("Target and source nodes must differ")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema({
        cv.GenerateID(): cv.declare_id(Readout),
        cv.Required("canbus_id"): cv.use_id(canbus.CanbusComponent),
        cv.Required("target_node"): cv.int_range(min=1, max=63),
        cv.Required("source_node"): cv.int_range(min=1, max=63),
    }).extend(cv.COMPONENT_SCHEMA),
    distinct_nodes,
)


async def to_code(config):
    parent = await cg.get_variable(config["canbus_id"])
    var = cg.new_Pvariable(config[CONF_ID], config["target_node"], config["source_node"])
    await cg.register_component(var, config)
    cg.add(var.set_parent(parent))

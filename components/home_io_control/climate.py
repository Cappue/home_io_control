## @file
## @brief ESPHome climate platform schema and code generation.
## @ingroup hioc_codegen

import functools

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate, light
from esphome.components import number as number_component
from esphome.components import select as select_component
from esphome.components import switch as switch_component
from esphome.const import (
    CONF_ID,
    CONF_MAX_TEMPERATURE,
    CONF_MIN_TEMPERATURE,
    CONF_NAME,
    CONF_OUTPUT_ID,
    ENTITY_CATEGORY_CONFIG,
)

from . import home_io_control_ns
from .generated_entities import create_generated_entity, declare_generated_entity
from .hub_names import (
    CONF_ATLANTIC_CONTROLS,
    CONF_COMFORT_TEMPERATURE,
    CONF_SUB_NODE_ID,
    CONF_SYNC_CLOCK,
)
from .hub_validators import (
    INSTANT_LIGHT_TRANSITION,
    device_type_name,
    inherit_device_into_nested,
    inherit_esphome_device,
    validate_device_id,
)
from .platform_common import (
    CLIMATE_PLATFORM,
    CONF_DEVICE_TYPE,
    CONF_HOME_IO_CONTROL_ID,
    CONF_IO_DEVICE_ID,
    CONF_MODEL,
    CONF_SUBTYPE,
    companion_entity_name,
    companion_id_base,
    create_companion_sensors,
    declared_has_feature,
    inject_companion_sensor_ids,
    inject_reading_companion_ids,
    nested_companion_keys,
    platform_schema_extension,
    reading_companions_to_code,
    reading_keys_schema,
    reading_keys_to_code,
    validate_device_model,
    validate_reading_keys,
    validate_register_poll_interval,
    warn_if_experimental_kind,
    wire_device_binding,
)

DEPENDENCIES = ["home_io_control"]

IOHomeClimate = home_io_control_ns.class_("IOHomeClimate", climate.Climate, cg.Component)
IOHomeAtlanticClimate = home_io_control_ns.class_("IOHomeAtlanticClimate", IOHomeClimate)
IOHomeHeaterNightLight = home_io_control_ns.class_(
    "IOHomeHeaterNightLight", light.LightOutput, cg.Component
)
IOHomeAtlanticPowerSwitch = home_io_control_ns.class_(
    "IOHomeAtlanticPowerSwitch", switch_component.Switch, cg.Component
)
IOHomeAtlanticModeSelect = home_io_control_ns.class_(
    "IOHomeAtlanticModeSelect", select_component.Select, cg.Component
)
IOHomeAtlanticPresetSelect = home_io_control_ns.class_(
    "IOHomeAtlanticPresetSelect", select_component.Select, cg.Component
)
IOHomeAtlanticComfortNumber = home_io_control_ns.class_(
    "IOHomeAtlanticComfortNumber", number_component.Number, cg.Component
)

CONF_NIGHT_LIGHT = "night_light"

CONF_ATLANTIC_POWER_SWITCH_ID = "_atlantic_power_switch_id"
CONF_ATLANTIC_MODE_SELECT_ID = "_atlantic_mode_select_id"
CONF_ATLANTIC_PRESET_SELECT_ID = "_atlantic_preset_select_id"
CONF_ATLANTIC_COMFORT_NUMBER_ID = "_atlantic_comfort_number_id"

ATLANTIC_MODE_OPTIONS = ["Basic", "Prog", "Auto"]
ATLANTIC_SETPOINT_PRESET_OPTIONS = [
    "Confort+",
    "Confort",
    "Confort-1",
    "Confort-2",
    "Éco",
    "Hors-gel",
]
ATLANTIC_PILOT_WIRE_PRESET_OPTIONS = [
    "Confort",
    "Confort-1",
    "Confort-2",
    "Éco",
    "Hors-gel",
]


def _is_pilot_wire_entry(config):
    return config.get(CONF_SUBTYPE, 0) == 0 and config.get(CONF_MODEL) == "pilot_wire_interface"


def _validate_night_light(config):
    """Accept `night_light:` only on a heater kind that has one (the NIGHT_LIGHT capability of its row)."""
    if CONF_NIGHT_LIGHT not in config or declared_has_feature(config, "NIGHT_LIGHT"):
        return config
    raise cv.Invalid(
        "night_light needs a heater with a night light: set io_device_type: electrical_heater, "
        "io_subtype: 1 and io_model: heater_with_light",
        path=[CONF_NIGHT_LIGHT],
    )


def _validate_sync_clock(config):
    """Accept `sync_clock: true` only on a heater kind with a clock (the HEATER_CLOCK capability of its row)."""
    if not config.get(CONF_SYNC_CLOCK) or declared_has_feature(config, "HEATER_CLOCK"):
        return config
    raise cv.Invalid(
        "sync_clock needs a heater with a clock: set io_device_type: electrical_heater and io_subtype: 1 "
        "(a radiator, io_model: towel_dryer or io_model: heater_with_light)",
        path=[CONF_SYNC_CLOCK],
    )


def _validate_sub_node_id(config):
    """Accept `sub_node_id:` only on a register-protocol heater, and never equal to its own `io_device_id`."""
    if CONF_SUB_NODE_ID not in config:
        return config
    if not declared_has_feature(config, "HEATER_CLOCK"):
        raise cv.Invalid(
            "sub_node_id applies to register-protocol heaters only: set io_device_type: electrical_heater "
            "and io_subtype: 1",
            path=[CONF_SUB_NODE_ID],
        )
    if config[CONF_SUB_NODE_ID] == config.get(CONF_IO_DEVICE_ID):
        raise cv.Invalid(
            f"sub_node_id ({config[CONF_SUB_NODE_ID]}) must differ from io_device_id",
            path=[CONF_SUB_NODE_ID],
        )
    return config


def _validate_atlantic_controls(config):
    """Accept `atlantic_controls: true` and `comfort_temperature:` only on supported Atlantic radiator or
    pilot-wire kinds."""
    if CONF_COMFORT_TEMPERATURE in config and not config.get(CONF_ATLANTIC_CONTROLS):
        raise cv.Invalid(
            "comfort_temperature requires atlantic_controls: true",
            path=[CONF_COMFORT_TEMPERATURE],
        )
    if not config.get(CONF_ATLANTIC_CONTROLS):
        return config

    type_name = device_type_name(config.get(CONF_DEVICE_TYPE)) if CONF_DEVICE_TYPE in config else None
    subtype = config.get(CONF_SUBTYPE, 0)
    model = config.get(CONF_MODEL)
    valid_radiator = type_name == "electrical_heater" and subtype == 1 and model != "towel_dryer"
    valid_pilot_wire = type_name == "electrical_heater" and _is_pilot_wire_entry(config)
    if not (valid_radiator or valid_pilot_wire):
        raise cv.Invalid(
            "atlantic_controls applies to Atlantic electrical heaters (io_device_type: electrical_heater "
            "with io_subtype: 1, or io_subtype: 0 and io_model: pilot_wire_interface)",
            path=[CONF_ATLANTIC_CONTROLS],
        )
    if CONF_COMFORT_TEMPERATURE in config and valid_pilot_wire:
        raise cv.Invalid(
            "comfort_temperature applies to adjustable-setpoint radiators (io_subtype: 1) only: a pilot-wire "
            "interface sets its comfort temperature on the heater itself",
            path=[CONF_COMFORT_TEMPERATURE],
        )
    return config


def _inject_companion_ids(config):
    """Declare the heater companion IDs during validation (ESPHome 2026.x StaticVector sizing)."""
    inject_reading_companion_ids(config, CONF_ID, CLIMATE_PLATFORM)
    inject_companion_sensor_ids(config, CONF_ID)

    if config.get(CONF_ATLANTIC_CONTROLS):
        config[CONF_ID].type = IOHomeAtlanticClimate
        base = companion_id_base(config, CONF_ID)
        declare_generated_entity(
            config,
            CONF_ATLANTIC_POWER_SWITCH_ID,
            f"{base}_power_switch",
            IOHomeAtlanticPowerSwitch,
        )
        declare_generated_entity(
            config,
            CONF_ATLANTIC_PRESET_SELECT_ID,
            f"{base}_preset_select",
            IOHomeAtlanticPresetSelect,
        )
        if not _is_pilot_wire_entry(config):
            declare_generated_entity(
                config,
                CONF_ATLANTIC_MODE_SELECT_ID,
                f"{base}_mode_select",
                IOHomeAtlanticModeSelect,
            )
            declare_generated_entity(
                config,
                CONF_ATLANTIC_COMFORT_NUMBER_ID,
                f"{base}_comfort_temperature",
                IOHomeAtlanticComfortNumber,
            )
    return config


DEFAULT_TEMPERATURE_RANGE_C = (-40.0, 80.0)
TEMPERATURE_RANGE_BOUNDS_C = (-50.0, 100.0)


def _validate_temperature_range(config):
    if CONF_MIN_TEMPERATURE not in config and CONF_MAX_TEMPERATURE not in config:
        return config
    if not declared_has_feature(config, "TEMPERATURE_RANGE"):
        raise cv.Invalid(
            "min_temperature and max_temperature apply to io_device_type: heating_temperature_interface "
            "only: a heat pump uses a fixed range, and every other device has no temperature range"
        )
    low, high = TEMPERATURE_RANGE_BOUNDS_C
    for key in (CONF_MIN_TEMPERATURE, CONF_MAX_TEMPERATURE):
        if key in config and not low <= config[key] <= high:
            raise cv.Invalid(
                f"{key} must be between {low:g} and {high:g} degrees Celsius",
                path=[key],
            )
    minimum = config.get(CONF_MIN_TEMPERATURE, DEFAULT_TEMPERATURE_RANGE_C[0])
    maximum = config.get(CONF_MAX_TEMPERATURE, DEFAULT_TEMPERATURE_RANGE_C[1])
    if minimum >= maximum:
        raise cv.Invalid(
            f"min_temperature ({minimum:g}) must be below max_temperature ({maximum:g}): they are the "
            "range the device encodes its temperature over, not the range of the card"
        )
    return config


CONFIG_SCHEMA = cv.All(
    inherit_device_into_nested(nested_companion_keys(CLIMATE_PLATFORM, (CONF_NIGHT_LIGHT,))),
    climate.climate_schema(IOHomeClimate)
    .extend(platform_schema_extension())
    .extend(
        {
            cv.Optional(CONF_SUB_NODE_ID): validate_device_id,
            cv.Optional(CONF_ATLANTIC_CONTROLS, default=False): cv.boolean,
            cv.Optional(CONF_COMFORT_TEMPERATURE): cv.float_range(min=7.0, max=28.0),
            cv.Optional(CONF_MIN_TEMPERATURE): cv.temperature,
            cv.Optional(CONF_MAX_TEMPERATURE): cv.temperature,
            cv.Optional(CONF_SYNC_CLOCK, default=False): cv.boolean,
            cv.Optional(CONF_NIGHT_LIGHT): light.light_schema(
                IOHomeHeaterNightLight, light.LightType.BRIGHTNESS_ONLY
            )
            .extend(INSTANT_LIGHT_TRANSITION)
            .extend(cv.COMPONENT_SCHEMA),
            **reading_keys_schema(CLIMATE_PLATFORM),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    functools.partial(validate_register_poll_interval, platform="climate"),
    _validate_temperature_range,
    validate_device_model,
    _validate_night_light,
    _validate_sync_clock,
    _validate_sub_node_id,
    _validate_atlantic_controls,
    functools.partial(validate_reading_keys, platform=CLIMATE_PLATFORM),
    warn_if_experimental_kind,
    _inject_companion_ids,
)


async def _atlantic_controls_to_code(var, config):
    if CONF_COMFORT_TEMPERATURE in config:
        cg.add(var.set_default_comfort_temperature(config[CONF_COMFORT_TEMPERATURE]))

    power_sw = await create_generated_entity(
        config,
        CONF_ATLANTIC_POWER_SWITCH_ID,
        None,
        schema=switch_component.switch_schema(
            IOHomeAtlanticPowerSwitch,
            default_restore_mode="DISABLED",
            icon="mdi:power",
        ),
        new_entity=switch_component.new_switch,
        values=inherit_esphome_device(
            {CONF_NAME: companion_entity_name(config, "Marche / Arrêt")}, config
        ),
        new_args=(var,),
    )
    cg.add(var.set_power_switch(power_sw))

    if CONF_ATLANTIC_MODE_SELECT_ID in config:
        mode_sel = await create_generated_entity(
            config,
            CONF_ATLANTIC_MODE_SELECT_ID,
            None,
            schema=select_component.select_schema(
                IOHomeAtlanticModeSelect,
                icon="mdi:thermostat",
            ),
            new_entity=select_component.new_select,
            values=inherit_esphome_device(
                {CONF_NAME: companion_entity_name(config, "Mode")}, config
            ),
            new_args=(var,),
            options=ATLANTIC_MODE_OPTIONS,
        )
        cg.add(var.set_mode_select(mode_sel))

    preset_opts = (
        ATLANTIC_PILOT_WIRE_PRESET_OPTIONS
        if _is_pilot_wire_entry(config)
        else ATLANTIC_SETPOINT_PRESET_OPTIONS
    )
    preset_sel = await create_generated_entity(
        config,
        CONF_ATLANTIC_PRESET_SELECT_ID,
        None,
        schema=select_component.select_schema(
            IOHomeAtlanticPresetSelect,
            icon="mdi:tune-variant",
        ),
        new_entity=select_component.new_select,
        values=inherit_esphome_device(
            {CONF_NAME: companion_entity_name(config, "Réglage")}, config
        ),
        new_args=(var,),
        options=preset_opts,
    )
    cg.add(var.set_preset_select(preset_sel))

    if CONF_ATLANTIC_COMFORT_NUMBER_ID in config:
        comfort_schema = number_component.number_schema(
            IOHomeAtlanticComfortNumber,
            unit_of_measurement="°C",
            device_class="temperature",
            icon="mdi:home-thermometer",
            entity_category=ENTITY_CATEGORY_CONFIG,
        )
        comfort_values = inherit_esphome_device(
            {CONF_NAME: companion_entity_name(config, "Température de confort")}, config
        )
        if "mode" in comfort_schema.schema:
            comfort_values["mode"] = "BOX"
        comfort_num = await create_generated_entity(
            config,
            CONF_ATLANTIC_COMFORT_NUMBER_ID,
            None,
            schema=comfort_schema,
            new_entity=number_component.new_number,
            values=comfort_values,
            new_args=(var,),
            min_value=7.0,
            max_value=28.0,
            step=0.5,
        )
        cg.add(var.set_comfort_number(comfort_num))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await climate.register_climate(var, config)

    if CONF_SUB_NODE_ID in config:
        cg.add(var.set_push_sub_node_id(config[CONF_SUB_NODE_ID]))

    parent = await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])
    await wire_device_binding(var, parent, config)
    await create_companion_sensors(config, parent)

    if CONF_MIN_TEMPERATURE in config or CONF_MAX_TEMPERATURE in config:
        cg.add(
            var.set_temperature_range(
                config.get(CONF_MIN_TEMPERATURE, DEFAULT_TEMPERATURE_RANGE_C[0]),
                config.get(CONF_MAX_TEMPERATURE, DEFAULT_TEMPERATURE_RANGE_C[1]),
            )
        )

    if config[CONF_SYNC_CLOCK]:
        cg.add(var.set_sync_clock(True))

    await reading_companions_to_code(config, parent, CLIMATE_PLATFORM)
    await reading_keys_to_code(var, parent, config, CLIMATE_PLATFORM)

    if CONF_NIGHT_LIGHT in config:
        night_light_config = config[CONF_NIGHT_LIGHT]
        night_light = cg.new_Pvariable(night_light_config[CONF_OUTPUT_ID])
        await cg.register_component(night_light, night_light_config)
        await light.register_light(night_light, night_light_config)
        cg.add(night_light.set_parent(parent))
        cg.add(night_light.set_device_id(config[CONF_IO_DEVICE_ID]))

    if config.get(CONF_ATLANTIC_CONTROLS):
        await _atlantic_controls_to_code(var, config)

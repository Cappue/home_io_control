## @file
## @brief Checks that need the whole YAML: every device declared once, no hub address used twice, and the
## UART and one-way settings a Bridle co-processor allows.
## @ingroup hioc_codegen
##
## FINAL_VALIDATE_SCHEMA of the hub block (`final_validate()`). Only final validation sees the entries of the
## device-bound platforms next to `home_io_control:`; each platform entry is validated on its own before that.

import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.const import CONF_ID

from .hub_names import (
    CONF_CLOCK_DIFFERENCE,
    CONF_HOME_IO_CONTROL_ID,
    CONF_IO_DEVICE_ID,
    CONF_LINKED_REMOTES,
    CONF_NODE_ID,
    CONF_ONEWAY_CONTROLLERS,
    CONF_SUB_NODE_ID,
    CONF_SYNC_CLOCK,
    CONF_TIME_ID,
)
from .hub_validators import (
    declared_device_entries,
    final_validate_bridle_uart,
    final_validate_no_oneway_on_io_2g4,
)
from .oneway_controllers import final_validate_oneway_controller_addresses, final_validate_oneway_drives


def final_validate_one_main_entity_per_device(config):
    """Reject an `io_device_id:` that two main entities declare.

    A device is declared by one main entity (a cover, a light, a climate, a `sensor:` entry, ...); a second
    declaration would register the same device twice with possibly different kinds, of which the hub keeps the
    first and drops the other silently. The message names both entries.
    """
    declared = {}
    for domain, entry, owner_name in declared_device_entries(fv.full_config.get()):
        device_id = entry.get(CONF_IO_DEVICE_ID)
        owner = f"{domain} '{owner_name}'"
        if device_id in declared:
            raise cv.Invalid(
                f"io_device_id {device_id} is declared by {declared[device_id]} and by {owner}: "
                "a device is declared by one main entity; remove one of the two entries, or use "
                "another device"
            )
        if device_id:
            declared[device_id] = owner
    return config


def final_validate_sync_clock_needs_time_source(config):
    """Reject a climate or water heater entry with `sync_clock: true`, or a water heater entry with a
    `clock_difference:` sensor, on a hub that has no `time_id:`.

    The clock is set from, or shown against, the hub's time source, so without one the key could never do anything;
    the message names the key, the entry and `time_id:`.
    """
    if CONF_TIME_ID in config:
        return config
    for domain, entry, owner_name in declared_device_entries(fv.full_config.get()):
        if entry.get(CONF_HOME_IO_CONTROL_ID, config[CONF_ID]) != config[CONF_ID]:
            continue
        # `sync_clock` is a switch; `clock_difference` is a sensor block that counts by being present.
        asked = (entry.get(CONF_SYNC_CLOCK) and "sync_clock: true") or (
            CONF_CLOCK_DIFFERENCE in entry and "clock_difference:"
        )
        if asked:
            raise cv.Invalid(
                f"{domain} '{owner_name}' sets {asked}, which needs a time source: add time_id: "
                "(the id of a time: entry) to home_io_control:",
                path=[CONF_TIME_ID],
            )
    return config


def final_validate_sub_node_ids(config):
    """Reject a `sub_node_id:` that collides with a hub's `node_id`, a `oneway_controllers` identity, a
    declared `io_device_id`, a `linked_remotes` entry, or another heater's `sub_node_id:`."""
    full_cfg = fv.full_config.get()
    hub_id = config.get(CONF_ID)
    hub_node_id = config.get(CONF_NODE_ID)

    claimed_addresses = {}
    if hub_node_id:
        claimed_addresses[hub_node_id] = f"home_io_control node_id {hub_node_id}"

    hub_blocks = full_cfg.get("home_io_control", [])
    if isinstance(hub_blocks, dict):
        hub_blocks = [hub_blocks]
    for hub_entry in hub_blocks:
        other_node_id = hub_entry.get(CONF_NODE_ID)
        if other_node_id and other_node_id not in claimed_addresses:
            claimed_addresses[other_node_id] = f"home_io_control node_id {other_node_id}"
        for identity in hub_entry.get(CONF_ONEWAY_CONTROLLERS, []):
            ow_node_id = identity.get(CONF_NODE_ID)
            if ow_node_id:
                claimed_addresses[ow_node_id] = f"oneway_controllers id '{identity.get(CONF_ID)}'"

    for identity in config.get(CONF_ONEWAY_CONTROLLERS, []):
        ow_node_id = identity.get(CONF_NODE_ID)
        if ow_node_id:
            claimed_addresses[ow_node_id] = f"oneway_controllers id '{identity.get(CONF_ID)}'"

    entries = list(declared_device_entries(full_cfg))
    for domain, entry, owner_name in entries:
        device_id = entry.get(CONF_IO_DEVICE_ID)
        if device_id:
            claimed_addresses[device_id] = f"io_device_id of {domain} '{owner_name}'"
        for remote in entry.get(CONF_LINKED_REMOTES, []):
            if isinstance(remote, str) and not remote.startswith("class:"):
                claimed_addresses[remote] = f"linked_remotes of {domain} '{owner_name}'"

    seen_sub_nodes = {}
    for domain, entry, owner_name in entries:
        if hub_id is not None and entry.get(CONF_HOME_IO_CONTROL_ID, hub_id) != hub_id:
            continue
        sub_id = entry.get(CONF_SUB_NODE_ID)
        if not sub_id:
            continue
        owner = f"{domain} '{owner_name}'"
        if sub_id in claimed_addresses:
            raise cv.Invalid(
                f"sub_node_id {sub_id} on {owner} collides with {claimed_addresses[sub_id]}"
            )
        if sub_id in seen_sub_nodes:
            raise cv.Invalid(
                f"sub_node_id {sub_id} is declared by {seen_sub_nodes[sub_id]} and by {owner}"
            )
        seen_sub_nodes[sub_id] = owner
    return config


def final_validate(config):
    """Every check across the whole YAML, in the order they are reported."""
    config = final_validate_one_main_entity_per_device(config)
    config = final_validate_sub_node_ids(config)
    config = final_validate_oneway_controller_addresses(config)
    config = final_validate_oneway_drives(config)
    config = final_validate_bridle_uart(config)
    config = final_validate_sync_clock_needs_time_source(config)
    return final_validate_no_oneway_on_io_2g4(config)

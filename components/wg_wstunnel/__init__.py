import re

import esphome.codegen as cg
from esphome.components import text_sensor
from esphome.components.esp32 import (
    add_idf_component,
    add_idf_sdkconfig_option,
    request_tls,
    require_certificate_bundle,
)
from esphome.components.wireguard import CONF_WIREGUARD_ID, Wireguard
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PATH, ENTITY_CATEGORY_DIAGNOSTIC
from esphome.core import CORE

from .request import headers, subprotocol, uri

DEPENDENCIES = ["esp32", "wireguard"]
AUTO_LOAD = ["text_sensor"]

CONF_HOST = "host"
CONF_PATH_PREFIX = "path_prefix"
CONF_ACCESS_CLIENT_ID = "access_client_id"
CONF_ACCESS_CLIENT_SECRET = "access_client_secret"
CONF_TARGET_HOST = "target_host"
CONF_TARGET_PORT = "target_port"

WgWstunnel = cg.esphome_ns.namespace("wg_wstunnel").class_(
    "WgWstunnel", cg.PollingComponent
)


# These end up in a URL and in HTTP headers, so nothing that could break out of them.
def _token(value):
    value = cv.string_strict(value)
    if re.fullmatch(r"[A-Za-z0-9._-]+", value) is None:
        raise cv.Invalid("Only letters, digits, '.', '_' and '-' are allowed")
    return value


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(WgWstunnel),
            cv.GenerateID(CONF_WIREGUARD_ID): cv.use_id(Wireguard),
            cv.Required(CONF_HOST): _token,
            cv.Required(CONF_PATH_PREFIX): cv.sensitive(_token),
            cv.Required(CONF_ACCESS_CLIENT_ID): cv.sensitive(_token),
            cv.Required(CONF_ACCESS_CLIENT_SECRET): cv.sensitive(_token),
            cv.Required(CONF_TARGET_HOST): cv.ipv4address,
            cv.Required(CONF_TARGET_PORT): cv.port,
            cv.Optional(CONF_PATH): text_sensor.text_sensor_schema(
                icon="mdi:routes", entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
        }
    ).extend(cv.polling_component_schema("1s")),
    cv.only_on_esp32,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_wireguard(await cg.get_variable(config[CONF_WIREGUARD_ID])))
    cg.add(var.set_uri(uri(config[CONF_HOST], config[CONF_PATH_PREFIX])))
    cg.add(
        var.set_subprotocol(
            subprotocol(CORE.name, str(config[CONF_TARGET_HOST]), config[CONF_TARGET_PORT])
        )
    )
    cg.add(
        var.set_headers(
            headers(config[CONF_ACCESS_CLIENT_ID], config[CONF_ACCESS_CLIENT_SECRET])
        )
    )
    if CONF_PATH in config:
        cg.add(var.set_path_sensor(await text_sensor.new_text_sensor(config[CONF_PATH])))

    request_tls()
    require_certificate_bundle()
    add_idf_component(name="espressif/esp_websocket_client", ref="1.9.0")
    # Must hold the whole upgrade request and the whole reply (about 650 bytes each on 2026-12-23), with room to grow.
    add_idf_sdkconfig_option("CONFIG_WS_BUFFER_SIZE", 4096)
    # ESPHome turns per-tag log levels off, and then setup() could not silence the error that prints the Access secret.
    add_idf_sdkconfig_option("CONFIG_LOG_DYNAMIC_LEVEL_CONTROL", True)
    add_idf_sdkconfig_option("CONFIG_LOG_TAG_LEVEL_IMPL_NONE", False)
    add_idf_sdkconfig_option("CONFIG_LOG_TAG_LEVEL_IMPL_LINKED_LIST", True)

"""Controllo frigo via API web locale di ESPHome (componente web_server).

Il termostato (isteresi, tempi minimi del compressore, ritardo all'avvio,
spegnimento se il sensore si guasta) gira SUL DISPOSITIVO: vedi
esphome/frigo.yaml. Questo modulo legge lo stato e cambia solo parametri
"sicuri": setpoint (entro limiti), termostato acceso/spento, luce.
Il relè del compressore non e' comandabile da qui, di proposito.

API ESPHome usata (https://esphome.io/web-api):
  GET  /<dominio>/<entita>               -> {"id", "state", "value"}
  POST /switch/<entita>/turn_on|turn_off|toggle
  POST /number/<entita>/set?value=<n>
Le entita' hanno nomi di una sola parola minuscola, cosi' l'URL e' lo stesso
sia con lo schema vecchio (object_id) sia con quello nuovo (nome).
"""
from __future__ import annotations

import json
import math
import time
import urllib.error
import urllib.parse
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from typing import Any

HTTP_TIMEOUT_SECONDS = 4

# chiave logica -> (dominio ESPHome, nome entita')
ENTITIES = {
    "temperature": ("sensor", "temperatura"),
    "humidity": ("sensor", "umidita"),
    "setpoint": ("number", "setpoint"),
    "thermostat_on": ("switch", "termostato"),
    "compressor_on": ("binary_sensor", "compressore"),
    "light_on": ("switch", "luce"),
    "sensor_fault": ("binary_sensor", "guasto"),
    "temp_alarm": ("binary_sensor", "allarme"),
}
OPTIONAL_KEYS = {"humidity", "light_on", "temp_alarm"}

ACTIONS = {"set_setpoint", "thermostat_on", "thermostat_off", "light_on", "light_off", "light_toggle"}


def _opener(fridge: dict):
    handlers = []
    if fridge.get("username") and fridge.get("password"):
        mgr = urllib.request.HTTPPasswordMgrWithDefaultRealm()
        mgr.add_password(None, f"http://{fridge['ip']}/", fridge["username"], fridge["password"])
        handlers += [urllib.request.HTTPDigestAuthHandler(mgr), urllib.request.HTTPBasicAuthHandler(mgr)]
    return urllib.request.build_opener(*handlers)


def _url(fridge: dict, domain: str, entity: str, action: str = "", query: dict | None = None) -> str:
    path = f"/{domain}/{urllib.parse.quote(entity, safe='')}"
    if action:
        path += f"/{action}"
    if query:
        path += "?" + urllib.parse.urlencode(query)
    return f"http://{fridge['ip']}{path}"


def _get(fridge: dict, domain: str, entity: str) -> dict:
    with _opener(fridge).open(_url(fridge, domain, entity), timeout=HTTP_TIMEOUT_SECONDS) as resp:
        return json.loads(resp.read() or b"{}")


def _post(fridge: dict, domain: str, entity: str, action: str, query: dict | None = None) -> None:
    req = urllib.request.Request(_url(fridge, domain, entity, action, query), data=b"", method="POST")
    with _opener(fridge).open(req, timeout=HTTP_TIMEOUT_SECONDS) as resp:
        resp.read()


def _value(domain: str, body: dict) -> Any:
    value = body.get("value")
    if domain in ("switch", "binary_sensor"):
        if isinstance(value, bool):
            return value
        return str(body.get("state", "")).upper() == "ON"
    try:
        number = float(value)
    except (TypeError, ValueError):
        return None
    return None if math.isnan(number) else round(number, 1)


def read_status(fridge: dict) -> dict:
    """Legge tutte le entita'. ok=False se mancano quelle obbligatorie."""
    fields: dict[str, Any] = {}
    errors: dict[str, str] = {}
    for key, (domain, entity) in ENTITIES.items():
        try:
            fields[key] = _value(domain, _get(fridge, domain, entity))
        except urllib.error.HTTPError as exc:
            if exc.code == 404 and key in OPTIONAL_KEYS:
                fields[key] = None
                continue
            errors[key] = f"HTTP {exc.code}"
        except Exception as exc:  # timeout, rete, JSON
            errors[key] = str(exc)
            if not fields:  # il primo fallisce: dispositivo offline, inutile insistere
                break
    required_missing = [k for k in errors if k not in OPTIONAL_KEYS]
    return {
        "ok": not required_missing,
        "fields": fields,
        "errors": errors,
        "updated_at": time.strftime("%Y-%m-%dT%H:%M:%S"),
    }


def read_all(fridges: list[dict]) -> dict[str, dict]:
    if not fridges:
        return {}
    with ThreadPoolExecutor(max_workers=min(4, len(fridges))) as pool:
        results = pool.map(read_status, fridges)
    return {f["ip"]: r for f, r in zip(fridges, results)}


def execute(fridge: dict, action: str, value: Any = None) -> dict:
    if action not in ACTIONS:
        raise ValueError(f"azione non valida: {action}")
    if action == "set_setpoint":
        try:
            target = float(value)
        except (TypeError, ValueError):
            raise ValueError("setpoint non numerico")
        low, high = fridge["setpoint_min"], fridge["setpoint_max"]
        if math.isnan(target) or not low <= target <= high:
            raise ValueError(f"setpoint fuori range ({low}-{high} °C)")
        _post(fridge, "number", ENTITIES["setpoint"][1], "set", {"value": f"{target:.1f}"})
    elif action.startswith("thermostat_"):
        _post(fridge, "switch", ENTITIES["thermostat_on"][1], "turn_on" if action == "thermostat_on" else "turn_off")
    else:
        verb = {"light_on": "turn_on", "light_off": "turn_off", "light_toggle": "toggle"}[action]
        _post(fridge, "switch", ENTITIES["light_on"][1], verb)
    return {"ok": True, "action": action, "value": value}

"""Frigo con firmware proprio (firmware/frigo-esp32): lettura stato e comandi.

Il termostato, la protezione del compressore e il failsafe del sensore girano
SUL DISPOSITIVO. Da qui si leggono lo stato e si cambiano solo parametri che il
firmware riporta comunque nei suoi limiti di sicurezza (setpoint, acceso/spento,
luce, isteresi e tempi). Il rele' del compressore non e' comandabile.

Due modi di collegamento per ogni frigo (config.json, sezione "fridges"):

  "transport": "http"  frigo nella stessa rete del server
      GET  http://<ip>/api/status       POST http://<ip>/api/set
      autenticazione HTTP Basic, utente "admin"

  "transport": "mqtt"  frigo altrove, tramite broker (sezione "mqtt")
      <topic>/state (retained)  <topic>/availability  <topic>/set  <topic>/result
      richiede il pacchetto paho-mqtt sul server
"""
from __future__ import annotations

import base64
import json
import threading
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from typing import Any

HTTP_TIMEOUT_SECONDS = 5
MQTT_STALE_SECONDS = 120          # il frigo pubblica ogni 30 s

# Comandi ammessi e tipo atteso (stesse chiavi del firmware).
COMMAND_KEYS: dict[str, type] = {
    "setpoint": float,
    "enabled": bool,
    "light": bool,
    "diff_on": float,
    "diff_off": float,
    "min_off_s": int,
    "min_on_s": int,
    "max_on_s": int,
    "alarm_delta": float,
    "alarm_delay_s": int,
}


def validate_command(command: Any) -> dict[str, Any]:
    if not isinstance(command, dict) or not command:
        raise ValueError("comando vuoto o non valido")
    clean: dict[str, Any] = {}
    for key, value in command.items():
        expected = COMMAND_KEYS.get(key)
        if expected is None:
            raise ValueError(f"chiave non ammessa: {key}")
        if expected is bool:
            if not isinstance(value, bool):
                raise ValueError(f"{key} deve essere true o false")
            clean[key] = value
        else:
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise ValueError(f"{key} deve essere un numero")
            clean[key] = expected(value)
    return clean


def _now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S")


# ---------------------------------------------------------------------------
# HTTP (stessa rete)
# ---------------------------------------------------------------------------

def _http(fridge: dict, method: str, path: str, body: dict | None = None) -> dict:
    data = json.dumps(body).encode() if body is not None else None
    req = urllib.request.Request(f"http://{fridge['ip']}{path}", data=data, method=method)
    if data is not None:
        req.add_header("Content-Type", "application/json")
    if fridge.get("password"):
        token = base64.b64encode(f"admin:{fridge['password']}".encode()).decode()
        req.add_header("Authorization", f"Basic {token}")
    try:
        with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT_SECONDS) as resp:
            return json.loads(resp.read() or b"{}")
    except urllib.error.HTTPError as exc:
        try:
            detail = json.loads(exc.read()).get("error")
        except Exception:
            detail = None
        raise RuntimeError(detail or f"HTTP {exc.code}") from None


def _http_status(fridge: dict) -> dict:
    try:
        return {"ok": True, "online": True, "state": _http(fridge, "GET", "/api/status"), "updated_at": _now_iso()}
    except Exception as exc:
        return {"ok": False, "online": False, "error": str(exc), "updated_at": _now_iso()}


# ---------------------------------------------------------------------------
# MQTT (frigo fuori casa)
# ---------------------------------------------------------------------------

class MqttLink:
    """Un client verso il broker, condiviso da tutti i frigo MQTT."""

    def __init__(self, cfg: dict, fridges: list[dict]):
        import paho.mqtt.client as mqtt  # import qui: serve solo se ci sono frigo MQTT

        self._lock = threading.Lock()
        self._by_topic = {f["topic"]: f["id"] for f in fridges}
        self._cache: dict[str, dict] = {f["id"]: {} for f in fridges}
        try:
            self._client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cfg.get("client_id", "server-clima"))
        except AttributeError:  # paho-mqtt 1.x
            self._client = mqtt.Client(client_id=cfg.get("client_id", "server-clima"))
        if cfg.get("username"):
            self._client.username_pw_set(cfg["username"], cfg.get("password") or None)
        if cfg.get("tls", True):
            self._client.tls_set()
        self._client.on_connect = self._on_connect
        self._client.on_message = self._on_message
        self._client.reconnect_delay_set(min_delay=2, max_delay=60)
        self._client.connect_async(cfg["host"], int(cfg.get("port", 8883)), keepalive=60)
        self._client.loop_start()

    def _on_connect(self, client, userdata, flags, reason_code, properties=None):
        for topic in self._by_topic:
            client.subscribe([(f"{topic}/state", 1), (f"{topic}/availability", 1), (f"{topic}/result", 1)])

    def _on_message(self, client, userdata, msg):
        base, _, leaf = msg.topic.rpartition("/")
        fridge_id = self._by_topic.get(base)
        if fridge_id is None:
            return
        payload = msg.payload.decode("utf-8", "replace")
        with self._lock:
            entry = self._cache[fridge_id]
            if leaf == "state":
                try:
                    entry["state"] = json.loads(payload)
                    entry["received"] = time.time()
                except ValueError:
                    pass
            elif leaf == "availability":
                entry["availability"] = payload
            elif leaf == "result":
                entry["last_result"] = payload

    def status(self, fridge: dict) -> dict:
        with self._lock:
            entry = dict(self._cache.get(fridge["id"], {}))
        received = entry.get("received")
        fresh = received is not None and time.time() - received < MQTT_STALE_SECONDS
        online = entry.get("availability") == "online" and fresh
        result = {
            "ok": online,
            "online": online,
            "state": entry.get("state"),
            "updated_at": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(received)) if received else None,
        }
        if not online:
            result["error"] = "nessun dato recente dal broker" if entry.get("availability") != "offline" else "frigo offline"
        if entry.get("last_result"):
            result["last_result"] = entry["last_result"]
        return result

    def send(self, fridge: dict, command: dict) -> None:
        info = self._client.publish(f"{fridge['topic']}/set", json.dumps(command), qos=1)
        if info.rc != 0:
            raise RuntimeError("broker MQTT non raggiungibile")


# ---------------------------------------------------------------------------
# Interfaccia per server.py
# ---------------------------------------------------------------------------

class FridgeHub:
    def __init__(self, fridges: list[dict], mqtt_cfg: dict | None):
        self.fridges = {f["id"]: f for f in fridges}
        self._mqtt: MqttLink | None = None
        self.mqtt_error: str | None = None
        mqtt_fridges = [f for f in fridges if f["transport"] == "mqtt"]
        if mqtt_fridges:
            if not mqtt_cfg or not mqtt_cfg.get("host"):
                self.mqtt_error = "manca la sezione mqtt in config.json"
            else:
                try:
                    self._mqtt = MqttLink(mqtt_cfg, mqtt_fridges)
                except ImportError:
                    self.mqtt_error = "installa paho-mqtt sul server (pip install paho-mqtt)"
                except Exception as exc:
                    self.mqtt_error = f"MQTT: {exc}"

    def get(self, fridge_id: str) -> dict:
        fridge = self.fridges.get(fridge_id)
        if fridge is None:
            raise ValueError(f"frigo sconosciuto: {fridge_id}")
        return fridge

    def status(self, fridge: dict) -> dict:
        if fridge["transport"] == "http":
            return _http_status(fridge)
        if self._mqtt is None:
            return {"ok": False, "online": False, "error": self.mqtt_error, "updated_at": _now_iso()}
        return self._mqtt.status(fridge)

    def status_all(self, ids: list[str] | None = None) -> dict[str, dict]:
        targets = [f for f in self.fridges.values() if ids is None or f["id"] in ids]
        if not targets:
            return {}
        with ThreadPoolExecutor(max_workers=min(4, len(targets))) as pool:
            return dict(zip((f["id"] for f in targets), pool.map(self.status, targets)))

    def command(self, fridge_id: str, command: Any) -> dict:
        fridge = self.get(fridge_id)
        clean = validate_command(command)
        if fridge["transport"] == "http":
            state = _http(fridge, "POST", "/api/set", clean)
            return {"ok": True, "status": {"ok": True, "online": True, "state": state, "updated_at": _now_iso()}}
        if self._mqtt is None:
            raise RuntimeError(self.mqtt_error or "MQTT non disponibile")
        self._mqtt.send(fridge, clean)
        return {"ok": True, "queued": True}

#!/usr/bin/env python3
"""Controllo locale degli Shelly (API HTTP in LAN, niente cloud).

Supporta:
- Gen1 (es. Shelly 1 SHSW-1, Shelly 2.5 SHSW-25 in modalita' relay o roller,
  Dimmer SHDM-1/SHDM-2): /shelly, /settings, /status, /relay/N, /roller/N, /light/N.
  Autenticazione Basic opzionale.
- Gen2+ (Plus/Pro/Mini): /shelly e RPC Shelly.GetStatus, Switch.Set, Cover.*,
  Light.Set. Solo dispositivi SENZA password (la Digest SHA-256 non e' gestita).

Ogni dispositivo fisico espone uno o piu' "canali" (relay, tapparella, luce
dimmerabile). Nome, stanza e funzione di ogni canale si impostano dalla
webapp e sono salvati in shelly.json (ignorato da Git), insieme all'elenco
dei dispositivi trovati dalla scansione. L'id del canale usa il MAC, quindi
resta stabile anche se cambia l'IP.
"""
from __future__ import annotations

import argparse
import base64
import concurrent.futures
import ipaddress
import json
import os
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any


ROOT = Path(__file__).resolve().parent
REGISTRY_FILE = ROOT / "shelly.json"

HTTP_TIMEOUT = 3.0
DISCOVERY_TIMEOUT = 1.0

# Funzioni assegnabili a un canale (chiave -> etichetta). La funzione decide
# icona, raggruppamento e se serve conferma prima di spegnere.
FUNCTIONS: dict[str, str] = {
    "luce": "Luce",
    "presa": "Presa",
    "tapparella": "Tapparella",
    "caldaia": "Caldaia",
    "riscaldamento": "Riscaldamento",
    "acqua_calda": "Acqua calda",
    "pompa": "Pompa",
    "irrigazione": "Irrigazione",
    "ventilazione": "Ventilazione",
    "cancello": "Cancello",
    "altro": "Altro",
}
# Funzioni critiche: la webapp chiede conferma prima di spegnere/cambiare.
CRITICAL_FUNCTIONS = {"caldaia", "riscaldamento", "acqua_calda", "pompa"}

ACTIONS_BY_KIND: dict[str, set[str]] = {
    "relay": {"on", "off", "toggle"},
    "light": {"on", "off", "toggle", "brightness"},
    "roller": {"open", "close", "stop", "position"},
}

MODEL_NAMES = {
    "SHSW-1": "Shelly 1",
    "SHSW-PM": "Shelly 1PM",
    "SHSW-L": "Shelly 1L",
    "SHSW-21": "Shelly 2",
    "SHSW-25": "Shelly 2.5",
    "SHSW-44": "Shelly 4Pro",
    "SHDM-1": "Shelly Dimmer",
    "SHDM-2": "Shelly Dimmer 2",
    "SHPLG-S": "Shelly Plug S",
    "SHPLG-1": "Shelly Plug",
    "SHPLG2-1": "Shelly Plug",
    "SHIX3-1": "Shelly i3",
    "SHEM": "Shelly EM",
    "SHEM-3": "Shelly 3EM",
    "SHRGBW2": "Shelly RGBW2",
    "SHBDUO-1": "Shelly Duo",
    "SHBLB-1": "Shelly Bulb",
}

DIMMER_TYPES = {"SHDM-1", "SHDM-2", "SHBDUO-1", "SHVIN-1"}


class ShellyError(RuntimeError):
    pass


# --------------------------------------------------------------------------
# HTTP
# --------------------------------------------------------------------------
def http_get_json(ip: str, path: str, params: dict[str, Any] | None = None,
                  auth: tuple[str, str] | None = None, timeout: float = HTTP_TIMEOUT) -> Any:
    query = ""
    if params:
        query = "?" + urllib.parse.urlencode(
            {k: (str(v).lower() if isinstance(v, bool) else v) for k, v in params.items()}
        )
    req = urllib.request.Request(f"http://{ip}{path}{query}")
    if auth and auth[1]:
        token = base64.b64encode(f"{auth[0]}:{auth[1]}".encode()).decode()
        req.add_header("Authorization", f"Basic {token}")
    # Niente proxy: gli Shelly sono in LAN.
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(req, timeout=timeout) as resp:
            body = resp.read(256 * 1024)
    except urllib.error.HTTPError as exc:
        if exc.code == 401:
            raise ShellyError("password richiesta: impostala in config.json (shelly.password)") from exc
        raise ShellyError(f"HTTP {exc.code}") from exc
    except (urllib.error.URLError, OSError) as exc:
        reason = getattr(exc, "reason", exc)
        raise ShellyError(f"non raggiungibile ({reason})") from exc
    try:
        return json.loads(body or b"null")
    except json.JSONDecodeError as exc:
        raise ShellyError("risposta non JSON") from exc


def probe(ip: str, timeout: float = DISCOVERY_TIMEOUT) -> dict[str, Any] | None:
    """Ritorna le info di /shelly se all'IP c'e' uno Shelly, altrimenti None."""
    try:
        info = http_get_json(ip, "/shelly", timeout=timeout)
    except ShellyError:
        return None
    if not isinstance(info, dict) or not info.get("mac"):
        return None
    if "gen" in info or "type" in info:
        return info
    return None


def normalize_mac(mac: str) -> str:
    return "".join(ch for ch in str(mac).lower() if ch in "0123456789abcdef")


# --------------------------------------------------------------------------
# Descrizione dispositivo e canali
# --------------------------------------------------------------------------
def describe_device(ip: str, info: dict[str, Any], auth: tuple[str, str] | None) -> dict[str, Any]:
    """Dalle info di /shelly (e /settings per Gen1) ricava modello e canali."""
    mac = normalize_mac(info["mac"])
    gen = int(info.get("gen", 1) or 1)
    device: dict[str, Any] = {
        "mac": mac,
        "ip": ip,
        "gen": gen,
        "auth": bool(info.get("auth") or info.get("auth_en")),
        "fw": str(info.get("fw") or info.get("fw_id") or info.get("ver") or ""),
        "channels": [],
        "default_names": {},
        "default_functions": {},
        "seen_at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
    }
    if gen == 1:
        model = str(info.get("type", ""))
        device["model"] = model
        device["model_name"] = MODEL_NAMES.get(model, model or "Shelly")
        settings: dict[str, Any] = {}
        try:
            settings = http_get_json(ip, "/settings", auth=auth) or {}
        except ShellyError:
            pass
        mode = str(settings.get("mode") or info.get("mode") or "relay")
        device["mode"] = mode
        device["device_name"] = str(settings.get("name") or "")
        if model in DIMMER_TYPES:
            lights = settings.get("lights") or [{}]
            for index, light in enumerate(lights):
                device["channels"].append({"kind": "light", "index": index})
                device["default_names"][f"light{index}"] = str((light or {}).get("name") or "")
                device["default_functions"][f"light{index}"] = "luce"
        elif mode == "roller":
            rollers = settings.get("rollers") or [{}] * int(info.get("num_rollers", 1) or 1)
            for index, _roller in enumerate(rollers):
                device["channels"].append({"kind": "roller", "index": index})
                device["default_functions"][f"roller{index}"] = "tapparella"
        else:
            relays = settings.get("relays")
            count = len(relays) if isinstance(relays, list) else int(info.get("num_outputs", 1) or 0)
            for index in range(count):
                relay = relays[index] if isinstance(relays, list) else {}
                device["channels"].append({"kind": "relay", "index": index})
                device["default_names"][f"relay{index}"] = str((relay or {}).get("name") or "")
                appliance = str((relay or {}).get("appliance_type") or "").lower()
                device["default_functions"][f"relay{index}"] = "luce" if "light" in appliance else (
                    "presa" if model.startswith("SHPLG") else "altro")
    else:
        model = str(info.get("model") or info.get("app") or "")
        device["model"] = model
        device["model_name"] = str(info.get("app") or model or "Shelly")
        device["mode"] = str(info.get("profile") or "")
        device["device_name"] = str(info.get("name") or "")
        status: dict[str, Any] = {}
        if not device["auth"]:
            try:
                status = http_get_json(ip, "/rpc/Shelly.GetStatus") or {}
            except ShellyError:
                pass
        for key in sorted(status):
            comp, _, idx = key.partition(":")
            if not idx.isdigit():
                continue
            kind = {"switch": "relay", "cover": "roller", "light": "light"}.get(comp)
            if kind:
                device["channels"].append({"kind": kind, "index": int(idx)})
                device["default_functions"][f"{kind}{idx}"] = {
                    "relay": "altro", "roller": "tapparella", "light": "luce"}[kind]
    return device


def channel_id(mac: str, kind: str, index: int) -> str:
    return f"{mac}-{kind}{index}"


# --------------------------------------------------------------------------
# Lettura stato
# --------------------------------------------------------------------------
class IdentityMismatch(ShellyError):
    """All'IP salvato risponde un altro dispositivo (es. DHCP ha riassegnato l'IP)."""


def check_mac(device: dict[str, Any], reported: Any) -> None:
    mac = normalize_mac(reported or "")
    if mac and mac != device["mac"]:
        raise IdentityMismatch(
            f"all'IP {device['ip']} ora risponde un altro dispositivo ({mac}): rilancia la ricerca Shelly"
        )


def verify_identity(device: dict[str, Any], timeout: float = HTTP_TIMEOUT) -> None:
    """Controlla con /shelly che all'IP salvato ci sia ancora lo stesso MAC."""
    info = http_get_json(device["ip"], "/shelly", timeout=timeout)
    if not isinstance(info, dict) or not info.get("mac"):
        raise IdentityMismatch(f"all'IP {device['ip']} non risponde piu' uno Shelly")
    check_mac(device, info.get("mac"))


def read_status(device: dict[str, Any], auth: tuple[str, str] | None) -> dict[str, dict[str, Any]]:
    """Ritorna {channel_key: stato} per tutti i canali del dispositivo.

    Verifica anche il MAC riportato nello stato, cosi' uno Shelly diverso
    finito sullo stesso IP non viene scambiato per quello registrato."""
    ip = device["ip"]
    result: dict[str, dict[str, Any]] = {}
    if device.get("gen", 1) == 1:
        st = http_get_json(ip, "/status", auth=auth) or {}
        check_mac(device, st.get("mac"))
        meters = st.get("meters") or []
        common = {
            "temperature": st.get("temperature") if isinstance(st.get("temperature"), (int, float)) else
            (st.get("tmp") or {}).get("tC"),
            "overtemperature": bool(st.get("overtemperature")),
            "rssi": (st.get("wifi_sta") or {}).get("rssi"),
            "update_available": bool((st.get("update") or {}).get("has_update")),
        }
        for ch in device["channels"]:
            kind, index = ch["kind"], ch["index"]
            key = f"{kind}{index}"
            meter = meters[index] if index < len(meters) and isinstance(meters[index], dict) else {}
            item: dict[str, Any] = {**common, "power_w": meter.get("power")}
            if kind == "relay":
                relay = (st.get("relays") or [{}])[index] if index < len(st.get("relays") or []) else {}
                item.update(on=bool(relay.get("ison")), overpower=bool(relay.get("overpower")),
                            timer=bool(relay.get("has_timer")))
            elif kind == "light":
                light = (st.get("lights") or [{}])[index] if index < len(st.get("lights") or []) else {}
                item.update(on=bool(light.get("ison")), brightness=light.get("brightness"))
            elif kind == "roller":
                roller = (st.get("rollers") or [{}])[index] if index < len(st.get("rollers") or []) else {}
                item.update(state=roller.get("state"), position=roller.get("current_pos"),
                            positioning=bool(roller.get("positioning")),
                            power_w=roller.get("power", item.get("power_w")),
                            last_direction=roller.get("last_direction"))
            result[key] = item
    else:
        st = http_get_json(ip, "/rpc/Shelly.GetStatus") or {}
        check_mac(device, (st.get("sys") or {}).get("mac"))
        for ch in device["channels"]:
            kind, index = ch["kind"], ch["index"]
            comp = {"relay": "switch", "roller": "cover", "light": "light"}[kind]
            data = st.get(f"{comp}:{index}") or {}
            item = {
                "power_w": data.get("apower"),
                "temperature": (data.get("temperature") or {}).get("tC"),
                "rssi": (st.get("wifi") or {}).get("rssi"),
            }
            if kind in ("relay", "light"):
                item.update(on=bool(data.get("output")), brightness=data.get("brightness"))
            else:
                item.update(state=data.get("state"), position=data.get("current_pos"),
                            positioning=data.get("pos_control", data.get("current_pos") is not None))
            result[f"{kind}{index}"] = item
    return result


# --------------------------------------------------------------------------
# Comandi
# --------------------------------------------------------------------------
def send_command(device: dict[str, Any], kind: str, index: int, action: str, value: Any,
                 auth: tuple[str, str] | None) -> Any:
    if action not in ACTIONS_BY_KIND.get(kind, set()):
        raise ValueError(f"azione '{action}' non valida per {kind}")
    ip = device["ip"]
    if device.get("gen", 1) == 1:
        if kind in ("relay", "light"):
            params: dict[str, Any] = {}
            if action == "brightness":
                params = {"turn": "on", "brightness": clamp_percent(value, 1)}
            else:
                params = {"turn": action}
            return http_get_json(ip, f"/{kind}/{index}", params, auth=auth)
        if action == "position":
            return http_get_json(ip, f"/roller/{index}", {"go": "to_pos", "roller_pos": clamp_percent(value)}, auth=auth)
        return http_get_json(ip, f"/roller/{index}", {"go": action}, auth=auth)
    # Gen2+
    if kind == "relay":
        if action == "toggle":
            return http_get_json(ip, "/rpc/Switch.Toggle", {"id": index})
        return http_get_json(ip, "/rpc/Switch.Set", {"id": index, "on": action == "on"})
    if kind == "light":
        if action == "toggle":
            return http_get_json(ip, "/rpc/Light.Toggle", {"id": index})
        if action == "brightness":
            return http_get_json(ip, "/rpc/Light.Set", {"id": index, "on": True, "brightness": clamp_percent(value, 1)})
        return http_get_json(ip, "/rpc/Light.Set", {"id": index, "on": action == "on"})
    if action == "position":
        return http_get_json(ip, "/rpc/Cover.GoToPosition", {"id": index, "pos": clamp_percent(value)})
    method = {"open": "Cover.Open", "close": "Cover.Close", "stop": "Cover.Stop"}[action]
    return http_get_json(ip, f"/rpc/{method}", {"id": index})


def clamp_percent(value: Any, minimum: int = 0) -> int:
    try:
        number = int(round(float(value)))
    except (TypeError, ValueError) as exc:
        raise ValueError("valore percentuale non valido") from exc
    return max(minimum, min(100, number))


# --------------------------------------------------------------------------
# Hub: registro persistente + cache stato
# --------------------------------------------------------------------------
class ShellyHub:
    def __init__(self, options: dict[str, Any] | None = None, registry_file: Path = REGISTRY_FILE):
        options = options or {}
        self.network = str(options.get("network") or "192.168.1.0/24")
        self.hosts = [str(h) for h in options.get("hosts") or []]
        password = str(options.get("password") or "")
        self.auth = (str(options.get("username") or "admin"), password) if password else None
        self.registry_file = registry_file
        self.lock = threading.RLock()
        self.status: dict[str, dict[str, Any]] = {}   # channel id -> stato
        self.device_errors: dict[str, str] = {}       # mac -> errore ultimo polling
        self.last_poll: str | None = None
        self.last_discovery: str | None = None
        self.registry = self._load()

    # -- persistenza ------------------------------------------------------
    def _load(self) -> dict[str, Any]:
        try:
            with self.registry_file.open("r", encoding="utf-8") as fh:
                data = json.load(fh)
        except FileNotFoundError:
            data = {}
        except json.JSONDecodeError as exc:
            raise ValueError(f"{self.registry_file.name} non e' JSON valido: {exc}") from exc
        if not isinstance(data, dict):
            data = {}
        data.setdefault("devices", {})
        data.setdefault("channels", {})
        return data

    def _save(self) -> None:
        tmp = self.registry_file.with_suffix(".json.tmp")
        with tmp.open("w", encoding="utf-8") as fh:
            json.dump(self.registry, fh, indent=2, sort_keys=True, ensure_ascii=False)
            fh.write("\n")
        os.replace(tmp, self.registry_file)

    @property
    def empty(self) -> bool:
        return not self.registry["devices"]

    # -- scansione --------------------------------------------------------
    def discover(self) -> dict[str, Any]:
        candidates: list[str] = list(dict.fromkeys(
            [*self.hosts, *(d["ip"] for d in self.registry["devices"].values()),
             *(str(ip) for ip in ipaddress.ip_network(self.network, strict=False).hosts())]
        ))
        with concurrent.futures.ThreadPoolExecutor(max_workers=64) as pool:
            infos = list(zip(candidates, pool.map(probe, candidates)))
        found = []
        for ip, info in infos:
            if not info:
                continue
            try:
                found.append(describe_device(ip, info, self.auth))
            except Exception as exc:  # un dispositivo strano non blocca gli altri
                print(f"Shelly {ip}: descrizione fallita: {exc}", flush=True)
        with self.lock:
            new_devices = 0
            for device in found:
                previous = self.registry["devices"].get(device["mac"])
                if previous is None:
                    new_devices += 1
                defaults_names = device.pop("default_names")
                defaults_functions = device.pop("default_functions")
                self.registry["devices"][device["mac"]] = device
                for ch in device["channels"]:
                    key = f"{ch['kind']}{ch['index']}"
                    cid = channel_id(device["mac"], ch["kind"], ch["index"])
                    meta = self.registry["channels"].get(cid)
                    if meta is None:
                        base = defaults_names.get(key) or device.get("device_name") or device["model_name"]
                        suffix = f" {ch['index'] + 1}" if len(device["channels"]) > 1 and not defaults_names.get(key) else ""
                        self.registry["channels"][cid] = {
                            "name": f"{base}{suffix}",
                            "function": defaults_functions.get(key, "altro"),
                            "location": "",
                            "hidden": False,
                        }
            self.last_discovery = time.strftime("%Y-%m-%dT%H:%M:%S%z")
            self._save()
        self.poll()
        return {"ok": True, "found": len(found), "new": new_devices,
                "devices": [{"ip": d["ip"], "model": d["model_name"], "gen": d["gen"]} for d in found]}

    # -- polling ----------------------------------------------------------
    def poll(self, channel_ids: list[str] | None = None) -> None:
        with self.lock:
            devices = list(self.registry["devices"].values())
        if channel_ids:
            macs = {cid.split("-", 1)[0] for cid in channel_ids}
            devices = [d for d in devices if d["mac"] in macs]

        def one(device: dict[str, Any]) -> tuple[dict[str, Any], dict | None, str | None]:
            try:
                return device, read_status(device, self.auth), None
            except Exception as exc:
                return device, None, str(exc)

        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(one, devices))
        now = time.strftime("%Y-%m-%dT%H:%M:%S%z")
        with self.lock:
            for device, statuses, error in results:
                if error:
                    self.device_errors[device["mac"]] = error
                    for ch in device["channels"]:
                        cid = channel_id(device["mac"], ch["kind"], ch["index"])
                        previous = self.status.get(cid, {})
                        self.status[cid] = {**previous, "online": False, "error": error}
                    continue
                self.device_errors.pop(device["mac"], None)
                for key, st in (statuses or {}).items():
                    cid = f"{device['mac']}-{key}"
                    self.status[cid] = {**st, "online": True, "error": None, "updated_at": now}
            self.last_poll = now

    # -- dati per la webapp ----------------------------------------------
    def channels(self) -> list[dict[str, Any]]:
        with self.lock:
            out = []
            for mac, device in self.registry["devices"].items():
                for ch in device["channels"]:
                    cid = channel_id(mac, ch["kind"], ch["index"])
                    meta = self.registry["channels"].get(cid, {})
                    function = meta.get("function", "altro")
                    out.append({
                        "id": cid,
                        "kind": ch["kind"],
                        "index": ch["index"],
                        "name": meta.get("name") or device["model_name"],
                        "function": function,
                        "function_label": FUNCTIONS.get(function, function),
                        "critical": function in CRITICAL_FUNCTIONS,
                        "location": meta.get("location", ""),
                        "hidden": bool(meta.get("hidden")),
                        "ip": device["ip"],
                        "mac": mac,
                        "model": device["model_name"],
                        "gen": device["gen"],
                        "fw": device.get("fw", ""),
                        "status": self.status.get(cid),
                    })
            out.sort(key=lambda c: (c["hidden"], c["function_label"], c["location"], c["name"]))
            return json.loads(json.dumps(out))

    def snapshot(self) -> dict[str, Any]:
        return {
            "channels": self.channels(),
            "functions": [{"key": k, "label": v} for k, v in FUNCTIONS.items()],
            "last_poll": self.last_poll,
            "last_discovery": self.last_discovery,
        }

    def channel(self, cid: str) -> tuple[dict[str, Any], dict[str, Any]]:
        with self.lock:
            mac, _, key = cid.partition("-")
            device = self.registry["devices"].get(mac)
            if device:
                for ch in device["channels"]:
                    if f"{ch['kind']}{ch['index']}" == key:
                        return device, ch
        raise ValueError("Shelly non trovato")

    def kind_of(self, cid: str) -> str:
        return self.channel(cid)[1]["kind"]

    # -- modifiche --------------------------------------------------------
    def update_meta(self, cid: str, payload: dict[str, Any]) -> dict[str, Any]:
        self.channel(cid)  # valida
        with self.lock:
            meta = dict(self.registry["channels"].get(cid, {}))
            if "name" in payload:
                name = str(payload["name"]).strip()[:60]
                if not name:
                    raise ValueError("il nome non puo' essere vuoto")
                meta["name"] = name
            if "function" in payload:
                function = str(payload["function"])
                if function not in FUNCTIONS:
                    raise ValueError("funzione non valida")
                meta["function"] = function
            if "location" in payload:
                meta["location"] = str(payload["location"]).strip()[:60]
            if "hidden" in payload:
                meta["hidden"] = bool(payload["hidden"])
            self.registry["channels"][cid] = meta
            self._save()
        return next(c for c in self.channels() if c["id"] == cid)

    def forget_device(self, mac: str) -> dict[str, Any]:
        with self.lock:
            device = self.registry["devices"].pop(mac, None)
            if device is None:
                raise ValueError("dispositivo non trovato")
            for ch in device["channels"]:
                cid = channel_id(mac, ch["kind"], ch["index"])
                self.status.pop(cid, None)
            self._save()
        return {"ok": True, "mac": mac}

    def command(self, cid: str, action: str, value: Any = None) -> dict[str, Any]:
        device, ch = self.channel(cid)
        # Prima di agire, verifica che all'IP salvato ci sia ancora QUESTO Shelly
        # (MAC). Se l'IP e' cambiato, rifa' la scansione e usa l'indirizzo nuovo;
        # se non lo ritrova, errore: mai comandare un dispositivo diverso.
        try:
            verify_identity(device)
        except ShellyError as exc:
            self.discover()
            device, ch = self.channel(cid)
            try:
                verify_identity(device)
            except ShellyError:
                raise ShellyError(f"{exc}; dispositivo non ritrovato in rete") from exc
        response = send_command(device, ch["kind"], ch["index"], str(action), value, self.auth)
        # Le tapparelle impiegano secondi: la rilettura immediata mostra "in movimento".
        self.poll([cid])
        return {"ok": True, "id": cid, "action": action, "response": response,
                "status": self.status.get(cid)}


def main() -> int:
    parser = argparse.ArgumentParser(description="Shelly in LAN")
    sub = parser.add_subparsers(dest="action", required=True)
    sub.add_parser("discover")
    sub.add_parser("list")
    cmd = sub.add_parser("cmd")
    cmd.add_argument("id")
    cmd.add_argument("action")
    cmd.add_argument("value", nargs="?")
    args = parser.parse_args()

    from app_config import load_config
    hub = ShellyHub(load_config().get("shelly"))
    if args.action == "discover":
        print(json.dumps(hub.discover(), indent=2))
    elif args.action == "list":
        hub.poll()
        print(json.dumps(hub.channels(), indent=2))
    else:
        print(json.dumps(hub.command(args.id, args.action, args.value), indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

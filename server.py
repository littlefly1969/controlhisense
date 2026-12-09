#!/usr/bin/env python3
import argparse
import hashlib
import hmac
import json
import mimetypes
import os
import secrets
import threading
import time
from dataclasses import asdict
from http import cookies
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse

from ac_discovery import DEFAULT_PORTS, discover, wifi_scan
from aeh_ap_control import DEFAULT_AP_PASSWORD, DEFAULT_IFACE, execute
from aeh_lan_control import (
    DEVICES,
    DEVICE_PAUSE,
    EXPECTED_MODE_BY_COMMAND,
    EXPECTED_WIND_BY_COMMAND,
    MODE_LABELS,
    WIND_LABELS,
    available_command_groups,
    execute_lan,
    status_all,
)
from app_config import load_config
import shelly_control
import fridge_control


ROOT = Path(__file__).resolve().parent
WEBAPP_DIR = ROOT / "webapp"
TIMERS_FILE = ROOT / "timers.json"
APP_CONFIG = load_config()

POLL_INTERVAL_SECONDS = 5 * 60
FRIDGE_POLL_INTERVAL_SECONDS = 30
TIME_SYNC_INTERVAL_SECONDS = 60 * 60
SCHEDULER_TICK_SECONDS = 20
SESSION_TTL_SECONDS = 30 * 24 * 60 * 60
TIMER_GRACE_MINUTES = 10
TIMER_RETRY_SECONDS = 60
MAX_BODY_BYTES = 64 * 1024
LOGIN_FAIL_DELAY_SECONDS = 1.0

AC_LOCK = threading.Lock()
STATE_LOCK = threading.Lock()
TIMER_LOCK = threading.Lock()
FRIDGE_LOCK = threading.Lock()

FRIDGES = APP_CONFIG["fridges"]
FRIDGE_PUBLIC_KEYS = ("id", "name", "location", "transport")
FRIDGE_HUB: fridge_control.FridgeHub | None = None   # creato in main()

SHELLY_OPTIONS = APP_CONFIG.get("shelly") or {}
SHELLY_HUB: shelly_control.ShellyHub | None = None   # creato in main()

APP_STATE = {
    "devices": [{**device, "status": None} for device in DEVICES],
    "commands": available_command_groups(),
    "fridges": [
        {**{k: f[k] for k in FRIDGE_PUBLIC_KEYS}, "status": None} for f in FRIDGES
    ],
    "last_fridge_poll": None,
    "last_poll": None,
    "last_time_sync": None,
    "last_timer_run": None,
    "last_action": None,
    "poll_interval_seconds": POLL_INTERVAL_SECONDS,
    "time_sync_interval_seconds": TIME_SYNC_INTERVAL_SECONDS,
    "busy": False,
}

CONFIG = {
    "password_hash": "",
    "session_secret": secrets.token_hex(32),
    "dev_no_auth": False,
    "secure_cookies": False,
}

PUBLIC_ASSETS = {
    "/styles.css",
    "/manifest.webmanifest",
    "/sw.js",
    "/icon.svg",
}


def now_iso() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%S%z")


def today_key() -> str:
    return time.strftime("%Y-%m-%d")


def current_weekday() -> int:
    return int(time.strftime("%w"))


def current_hhmm() -> str:
    return time.strftime("%H:%M")


def minute_of_day(hhmm: str) -> int:
    hour, minute = hhmm.split(":")
    return int(hour) * 60 + int(minute)


def timer_succeeded_today(timer: dict, today: str) -> bool:
    if timer.get("last_run_date") != today:
        return False
    last_result = timer.get("last_result")
    return not isinstance(last_result, dict) or last_result.get("ok") is not False


def timer_retry_wait_elapsed(timer: dict) -> bool:
    try:
        last_attempt_epoch = float(timer.get("last_attempt_epoch", 0))
    except (TypeError, ValueError):
        return True
    return time.time() - last_attempt_epoch >= TIMER_RETRY_SECONDS


def timer_runtime_status(timer: dict) -> dict:
    now_day = current_weekday()
    now_minute = minute_of_day(current_hhmm())
    try:
        timer_minute = minute_of_day(str(timer.get("at", "00:00")))
    except ValueError:
        return {"state": "invalid-time", "server_hhmm": current_hhmm(), "server_weekday": now_day}
    due_delta = now_minute - timer_minute
    today = today_key()
    enabled = bool(timer.get("enabled"))
    day_matches = now_day in timer.get("days", [])
    in_window = 0 <= due_delta <= TIMER_GRACE_MINUTES
    succeeded = timer_succeeded_today(timer, today)
    retry_wait_elapsed = timer_retry_wait_elapsed(timer)
    state = "waiting"
    if not enabled:
        state = "disabled"
    elif not day_matches:
        state = "wrong-day"
    elif succeeded:
        state = "done-today"
    elif due_delta < 0:
        state = "not-yet"
    elif due_delta > TIMER_GRACE_MINUTES:
        state = "missed-window"
    elif not retry_wait_elapsed:
        state = "retry-wait"
    elif in_window:
        state = "due"
    return {
        "state": state,
        "server_hhmm": current_hhmm(),
        "server_weekday": now_day,
        "due_delta_minutes": due_delta,
        "grace_minutes": TIMER_GRACE_MINUTES,
        "retry_wait_elapsed": retry_wait_elapsed,
    }


def state_snapshot() -> dict:
    with STATE_LOCK:
        snapshot = json.loads(json.dumps(APP_STATE))
    snapshot["server_time"] = now_iso()
    snapshot["server_hhmm"] = current_hhmm()
    snapshot["server_weekday"] = current_weekday()
    snapshot["scheduler_tick_seconds"] = SCHEDULER_TICK_SECONDS
    snapshot["timer_grace_minutes"] = TIMER_GRACE_MINUTES
    snapshot["timers"] = [
        {**timer, "runtime": timer_runtime_status(timer)}
        for timer in load_timers()
    ]
    snapshot["shelly"] = SHELLY_HUB.snapshot() if SHELLY_HUB else None
    return snapshot


def set_busy(value: bool, action: str | None = None) -> None:
    with STATE_LOCK:
        APP_STATE["busy"] = value
        if action:
            APP_STATE["last_action"] = action


def update_cached_status(host: str, status: dict) -> None:
    with STATE_LOCK:
        for index, device in enumerate(APP_STATE["devices"]):
            if device["ip"] == host:
                status = preserve_missing_status_fields(device.get("status"), status)
                APP_STATE["devices"][index] = {**device, "status": status}
                break


def preserve_missing_status_fields(previous_status: dict | None, status: dict) -> dict:
    if not isinstance(status, dict):
        return status
    fields = status.get("fields")
    previous_fields = (previous_status or {}).get("fields")
    if not isinstance(fields, dict) or not isinstance(previous_fields, dict):
        return status
    merged = dict(fields)
    for key in ("mode_status", "mode_label", "wind_status", "wind_label"):
        if key not in merged and key in previous_fields:
            merged[key] = previous_fields[key]
    return {**status, "fields": merged}


def expected_fields_for_command(command: str) -> dict:
    fields = {}
    mode = EXPECTED_MODE_BY_COMMAND.get(command)
    if mode is not None:
        fields["mode_status"] = mode
        fields["mode_label"] = MODE_LABELS.get(mode, f"Valore {mode}")
    wind = EXPECTED_WIND_BY_COMMAND.get(command)
    if wind is not None:
        fields["wind_status"] = wind
        fields["wind_label"] = WIND_LABELS.get(wind, f"Valore {wind}")
    return fields


def update_cached_fields(host: str, fields: dict) -> None:
    if not fields:
        return
    with STATE_LOCK:
        for index, device in enumerate(APP_STATE["devices"]):
            if device["ip"] != host:
                continue
            status = device.get("status") or {"host": host, "command": "cached-state", "ok": True}
            current_fields = status.get("fields") if isinstance(status.get("fields"), dict) else {}
            APP_STATE["devices"][index] = {
                **device,
                "status": {
                    **status,
                    "fields": {**current_fields, **fields},
                },
            }
            break


def store_fridge_status(results: dict[str, dict]) -> None:
    with STATE_LOCK:
        for index, fridge in enumerate(APP_STATE["fridges"]):
            if fridge["id"] in results:
                APP_STATE["fridges"][index] = {**fridge, "status": results[fridge["id"]]}
        APP_STATE["last_fridge_poll"] = now_iso()


def poll_fridges(ids: list[str] | None = None) -> None:
    if FRIDGE_HUB is None:
        return
    with FRIDGE_LOCK:
        store_fridge_status(FRIDGE_HUB.status_all(ids))


def fridge_command(payload: dict) -> dict:
    if FRIDGE_HUB is None:
        raise RuntimeError("nessun frigo configurato")
    fridge_id = str(payload.get("id", ""))
    with FRIDGE_LOCK:
        result = FRIDGE_HUB.command(fridge_id, payload.get("command"))
    if "status" in result:
        store_fridge_status({fridge_id: result["status"]})
    with STATE_LOCK:
        APP_STATE["last_action"] = f"frigo {fridge_id}: {json.dumps(payload.get('command'))}"
    return result


def poll_all_devices(reason: str = "poll") -> list[dict]:
    set_busy(True, reason)
    try:
        with AC_LOCK:
            devices = status_all()
        with STATE_LOCK:
            previous_by_ip = {device["ip"]: device.get("status") for device in APP_STATE["devices"]}
            APP_STATE["devices"] = [
                {
                    **device,
                    "status": preserve_missing_status_fields(previous_by_ip.get(device["ip"]), device.get("status")),
                }
                for device in devices
            ]
            APP_STATE["last_poll"] = now_iso()
            APP_STATE["last_action"] = reason
        return devices
    finally:
        set_busy(False)


def poll_for_refresh(host: str) -> None:
    """Forzatura del polling: se l'host e' un condizionatore configurato si
    aggiorna SOLO quello, altrimenti si ricade sul polling di tutti."""
    if host and host in {device["ip"] for device in DEVICES}:
        poll_one_device(host, "manual-single-poll")
    else:
        poll_all_devices("manual-poll")


def poll_one_device(host: str, reason: str = "single-poll") -> dict:
    set_busy(True, reason)
    try:
        with AC_LOCK:
            result = execute_lan(host=host, command="status_102_0")
        status = asdict(result)
        update_cached_status(host, status)
        return status
    finally:
        set_busy(False)


def sync_time_all(reason: str = "sync-time") -> list[dict]:
    set_busy(True, reason)
    results = []
    try:
        with AC_LOCK:
            for index, device in enumerate(DEVICES):
                result = execute_lan(
                    host=device["ip"],
                    command="sync_time",
                    timeout=2,
                    retries=1,
                    retry_pause=0,
                )
                results.append({**device, "time_sync": asdict(result)})
                if index < len(DEVICES) - 1:
                    time.sleep(DEVICE_PAUSE)
        with STATE_LOCK:
            APP_STATE["last_time_sync"] = now_iso()
            APP_STATE["last_action"] = reason
        return results
    finally:
        set_busy(False)


def load_timers() -> list[dict]:
    with TIMER_LOCK:
        try:
            with TIMERS_FILE.open("r", encoding="utf-8") as fh:
                data = json.load(fh)
        except FileNotFoundError:
            return []
        if not isinstance(data, list):
            return []
        return data


def save_timers(timers: list[dict]) -> None:
    with TIMER_LOCK:
        tmp = TIMERS_FILE.with_suffix(".json.tmp")
        with tmp.open("w", encoding="utf-8") as fh:
            json.dump(timers, fh, indent=2, sort_keys=True)
            fh.write("\n")
        os.replace(tmp, TIMERS_FILE)


SHELLY_TIMER_COMMANDS = {
    "relay": {"on", "off"},
    "light": {"on", "off"},
    "roller": {"open", "close"},
}


def validate_timer(payload: dict, existing_id: str | None = None) -> dict:
    """Un timer comanda un condizionatore (`host`) oppure un canale Shelly (`shelly`)."""
    shelly_id = str(payload.get("shelly") or "").strip()
    host = "" if shelly_id else str(payload.get("host", "")).strip()
    command = str(payload.get("command", "")).strip()
    if shelly_id:
        if SHELLY_HUB is None:
            raise ValueError("Shelly non attivi")
        kind = SHELLY_HUB.kind_of(shelly_id)
        if command not in SHELLY_TIMER_COMMANDS[kind]:
            raise ValueError(f"comando timer non valido per {kind}")
    else:
        if host not in {device["ip"] for device in DEVICES}:
            raise ValueError("host non configurato")
        if command not in {"on", "off"}:
            raise ValueError("il timer server supporta solo on/off")
    at = str(payload.get("at", "")).strip()
    if len(at) != 5 or at[2] != ":":
        raise ValueError("orario non valido, usa HH:MM")
    hour, minute = at.split(":")
    if not (hour.isdigit() and minute.isdigit() and 0 <= int(hour) <= 23 and 0 <= int(minute) <= 59):
        raise ValueError("orario non valido, usa HH:MM")
    days = payload.get("days", [0, 1, 2, 3, 4, 5, 6])
    if not isinstance(days, list) or any(day not in range(7) for day in days):
        raise ValueError("giorni non validi")
    return {
        "id": existing_id or secrets.token_hex(8),
        "host": host,
        "shelly": shelly_id,
        "command": command,
        "at": at,
        "days": sorted(set(days)),
        "enabled": bool(payload.get("enabled", True)),
        "label": str(payload.get("label", "")).strip()[:80],
        "last_run_date": str(payload.get("last_run_date", "")),
        "last_run_at": str(payload.get("last_run_at", "")),
        "last_attempt_at": str(payload.get("last_attempt_at", "")),
        "last_attempt_epoch": payload.get("last_attempt_epoch", 0),
        "last_result": payload.get("last_result"),
    }


def create_timer(payload: dict) -> dict:
    timer = validate_timer(payload)
    timers = load_timers()
    timers.append(timer)
    save_timers(timers)
    return timer


def update_timer(timer_id: str, payload: dict) -> dict:
    timers = load_timers()
    for index, timer in enumerate(timers):
        if timer["id"] == timer_id:
            merged = {**timer, **payload}
            timers[index] = validate_timer(merged, existing_id=timer_id)
            save_timers(timers)
            return timers[index]
    raise ValueError("timer non trovato")


def delete_timer(timer_id: str) -> dict:
    timers = load_timers()
    kept = [timer for timer in timers if timer.get("id") != timer_id]
    if len(kept) == len(timers):
        raise ValueError("timer non trovato")
    save_timers(kept)
    return {"ok": True, "id": timer_id}


def run_due_timers() -> None:
    timers = load_timers()
    if not timers:
        return
    now_day = current_weekday()
    now_minute = minute_of_day(current_hhmm())
    today = today_key()
    changed = False
    for timer in timers:
        if not timer.get("enabled"):
            continue
        due_delta = now_minute - minute_of_day(timer.get("at", "00:00"))
        if due_delta < 0 or due_delta > TIMER_GRACE_MINUTES:
            continue
        if now_day not in timer.get("days", []):
            continue
        if timer_succeeded_today(timer, today):
            continue
        if not timer_retry_wait_elapsed(timer):
            continue
        shelly_id = timer.get("shelly") or ""
        host = shelly_id or timer["host"]
        command = timer["command"]
        set_busy(True, f"timer:{host}:{command}")
        try:
            attempted_at = now_iso()
            timer["last_attempt_at"] = attempted_at
            timer["last_attempt_epoch"] = time.time()
            changed = True
            if shelly_id:
                if SHELLY_HUB is None:
                    raise RuntimeError("Shelly non attivi")
                SHELLY_HUB.command(shelly_id, command)
                timer["last_result"] = {"ok": True, "shelly": shelly_id, "command": command}
            else:
                with AC_LOCK:
                    result = execute_lan(host=host, command=command)
                timer["last_result"] = asdict(result)
                if not result.ok:
                    print(f"Timer fallito: {host} {command}: {result.error}", flush=True)
                    continue
            timer["last_run_date"] = today
            timer["last_run_at"] = attempted_at
            with STATE_LOCK:
                APP_STATE["last_timer_run"] = timer["last_run_at"]
                APP_STATE["last_action"] = f"timer:{host}:{command}"
            if not shelly_id:
                poll_one_device(host, "post-timer-single-poll")
        except Exception as exc:
            timer["last_result"] = {"ok": False, "error": str(exc)}
            timer["last_attempt_at"] = now_iso()
            timer["last_attempt_epoch"] = time.time()
            changed = True
            print(f"Timer fallito: {host} {command}: {exc}", flush=True)
        finally:
            set_busy(False)
    if changed:
        save_timers(timers)


def scheduler_loop() -> None:
    try:
        sync_time_all("startup-time-sync")
    except Exception as exc:
        print(f"Scheduler startup-time-sync fallito: {exc}", flush=True)
    try:
        poll_all_devices("startup-poll")
    except Exception as exc:
        print(f"Scheduler startup-poll fallito: {exc}", flush=True)
    next_poll = time.monotonic() + POLL_INTERVAL_SECONDS
    next_time_sync = time.monotonic() + TIME_SYNC_INTERVAL_SECONDS
    while True:
        try:
            run_due_timers()
            now = time.monotonic()
            if now >= next_time_sync:
                sync_time_all("scheduled-time-sync")
                next_time_sync = now + TIME_SYNC_INTERVAL_SECONDS
                next_poll = now + POLL_INTERVAL_SECONDS
            elif now >= next_poll:
                poll_all_devices("scheduled-poll")
                next_poll = now + POLL_INTERVAL_SECONDS
        except Exception as exc:
            print(f"Scheduler errore: {exc}", flush=True)
            with STATE_LOCK:
                APP_STATE["last_action"] = f"scheduler-error:{exc}"
        time.sleep(SCHEDULER_TICK_SECONDS)


def shelly_loop(poll_seconds: float) -> None:
    """Polling Shelly separato dai condizionatori (gli Shelly reggono letture frequenti)."""
    if SHELLY_HUB is None:
        return
    if SHELLY_HUB.empty:
        try:
            print(f"Shelly: prima scansione {SHELLY_HUB.network}...", flush=True)
            print(f"Shelly: {SHELLY_HUB.discover()}", flush=True)
        except Exception as exc:
            print(f"Shelly: scansione fallita: {exc}", flush=True)
    while True:
        try:
            SHELLY_HUB.poll()
        except Exception as exc:
            print(f"Polling Shelly fallito: {exc}", flush=True)
        time.sleep(poll_seconds)


def require_shelly() -> shelly_control.ShellyHub:
    if SHELLY_HUB is None:
        raise ValueError("Shelly disattivati in config.json")
    return SHELLY_HUB


def fridge_loop() -> None:
    """Polling frigo separato dai condizionatori: non lo rallentano."""
    while True:
        try:
            poll_fridges()
        except Exception as exc:
            print(f"Polling frigo fallito: {exc}", flush=True)
        time.sleep(FRIDGE_POLL_INTERVAL_SECONDS)


def password_hash(password: str) -> str:
    return hashlib.sha256(password.encode()).hexdigest()


def verify_password(password: str) -> bool:
    if CONFIG["dev_no_auth"]:
        return True
    return hmac.compare_digest(password_hash(password), CONFIG["password_hash"])


def sign_session(expires: int) -> str:
    body = f"{expires}"
    signature = hmac.new(CONFIG["session_secret"].encode(), body.encode(), hashlib.sha256).hexdigest()
    return f"{body}.{signature}"


def valid_session(value: str) -> bool:
    try:
        body, signature = value.rsplit(".", 1)
        expires = int(body)
    except (ValueError, AttributeError):
        return False
    expected = hmac.new(CONFIG["session_secret"].encode(), body.encode(), hashlib.sha256).hexdigest()
    return expires > int(time.time()) and hmac.compare_digest(signature, expected)


class Handler(BaseHTTPRequestHandler):
    def do_HEAD(self):
        path = urlparse(self.path).path
        if path == "/login":
            self.serve_static("login.html", send_body=False)
            return
        if path in PUBLIC_ASSETS:
            self.serve_static(path.lstrip("/"), send_body=False)
            return
        if path.startswith("/api/"):
            if not self.require_auth(send_body=False):
                return
            if path in {"/api/session", "/api/devices", "/api/status", "/api/timers", "/api/shelly", "/api/fridges"}:
                self.reply_json({}, send_body=False)
                return
            self.send_error(404)
            return
        if not self.require_auth(send_body=False):
            return
        self.serve_static("index.html" if path == "/" else path.lstrip("/"), send_body=False)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/login":
            self.serve_static("login.html")
            return
        if path in PUBLIC_ASSETS:
            self.serve_static(path.lstrip("/"))
            return
        if path == "/api/session":
            if self.require_auth():
                self.reply_json({"ok": True})
            return
        if path.startswith("/api/"):
            if not self.require_auth():
                return
            self.handle_api_get(path)
            return
        if not self.require_auth():
            return
        self.serve_static("index.html" if path == "/" else path.lstrip("/"))

    def do_POST(self):
        path = urlparse(self.path).path
        if not self.json_request_ok():
            return
        if path == "/api/login":
            self.handle_login()
            return
        if not self.require_auth():
            return
        if path == "/api/logout":
            self.reply_json({"ok": True}, clear_cookie=True)
            return
        self.handle_api_post(path)

    def do_PUT(self):
        if not self.json_request_ok():
            return
        if not self.require_auth():
            return
        self.handle_api_put(urlparse(self.path).path)

    def do_DELETE(self):
        if not self.require_auth():
            return
        self.handle_api_delete(urlparse(self.path).path)

    def handle_api_get(self, path: str) -> None:
        try:
            self._handle_api_get(path)
        except ValueError as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=400)
        except Exception as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=500)

    def _handle_api_get(self, path: str) -> None:
        if path == "/api/devices":
            self.reply_json(state_snapshot()["devices"])
            return
        if path == "/api/status":
            query = parse_qs(urlparse(self.path).query)
            if query.get("refresh", ["0"])[0] in ("1", "true", "yes"):
                poll_for_refresh(query.get("host", [""])[0])
            self.reply_json(state_snapshot())
            return
        if path == "/api/timers":
            self.reply_json(load_timers())
            return
        if path == "/api/shelly":
            hub = require_shelly()
            query = parse_qs(urlparse(self.path).query)
            if query.get("refresh", ["0"])[0] in ("1", "true", "yes"):
                channel = query.get("id", [""])[0]
                hub.poll([channel] if channel else None)
            self.reply_json(hub.snapshot())
            return
        if path == "/api/fridges":
            query = parse_qs(urlparse(self.path).query)
            if query.get("refresh", ["0"])[0] in ("1", "true", "yes"):
                fridge_id = query.get("id", [""])[0]
                poll_fridges([fridge_id] if fridge_id else None)
            self.reply_json(state_snapshot()["fridges"])
            return
        if path == "/api/scan":
            vendor_lookup = bool((APP_CONFIG.get("scan") or {}).get("vendor_lookup"))
            report = discover("192.168.1.0/24", DEFAULT_PORTS, include_vendors=vendor_lookup)
            report["wifi"] = wifi_scan()
            self.reply_json(report)
            return
        self.send_error(404)

    def handle_api_post(self, path: str) -> None:
        try:
            payload = self.read_json()
            if path == "/api/lan-command":
                host = str(payload.get("host", ""))
                command = str(payload.get("command", ""))
                if host not in {device["ip"] for device in DEVICES}:
                    self.reply_json({"ok": False, "error": "host non configurato"}, status=400)
                    return
                set_busy(True, f"{host}:{command}")
                try:
                    with AC_LOCK:
                        result = execute_lan(host=host, command=command)
                    body = asdict(result)
                    if result.ok:
                        update_cached_fields(host, expected_fields_for_command(command))
                    if command == "status_102_0":
                        update_cached_status(host, body)
                    set_busy(False)
                    if command != "status_102_0":
                        body["refreshed_status"] = poll_one_device(host, "post-command-single-poll")
                    self.reply_json(body)
                finally:
                    set_busy(False)
                return
            if path == "/api/shelly/command":
                hub = require_shelly()
                result = hub.command(str(payload.get("id", "")), str(payload.get("action", "")), payload.get("value"))
                with STATE_LOCK:
                    APP_STATE["last_action"] = f"shelly {payload.get('id')}: {payload.get('action')}"
                self.reply_json(result)
                return
            if path == "/api/shelly/discover":
                self.reply_json(require_shelly().discover())
                return
            if path == "/api/fridge-command":
                self.reply_json(fridge_command(payload))
                return
            if path == "/api/sync-time":
                self.reply_json(sync_time_all("manual-time-sync"))
                return
            if path == "/api/timers":
                self.reply_json(create_timer(payload), status=201)
                return
            if path == "/api/softap-command":
                result = execute(
                    command=payload["command"],
                    ssid=payload["ssid"],
                    iface=payload.get("iface", DEFAULT_IFACE),
                    password=payload.get("password", DEFAULT_AP_PASSWORD),
                    host=payload.get("host", "192.168.1.10"),
                    source_ip=payload.get("source_ip") or None,
                )
                self.reply_json(result.__dict__)
                return
            self.send_error(404)
        except ValueError as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=400)
        except Exception as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=500)

    def handle_api_put(self, path: str) -> None:
        try:
            payload = self.read_json()
            if path == "/api/timers":
                self.reply_json(update_timer(str(payload.get("id", "")), payload))
                return
            if path == "/api/shelly":
                self.reply_json(require_shelly().update_meta(str(payload.get("id", "")), payload))
                return
            self.send_error(404)
        except ValueError as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=400)
        except Exception as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=500)

    def handle_api_delete(self, path: str) -> None:
        try:
            query = parse_qs(urlparse(self.path).query)
            if path == "/api/timers":
                self.reply_json(delete_timer(query.get("id", [""])[0]))
                return
            if path == "/api/shelly":
                self.reply_json(require_shelly().forget_device(query.get("mac", [""])[0]))
                return
            self.send_error(404)
        except ValueError as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=400)
        except Exception as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=500)

    def handle_login(self) -> None:
        try:
            payload = self.read_json()
            if not verify_password(str(payload.get("password", ""))):
                time.sleep(LOGIN_FAIL_DELAY_SECONDS)  # rallenta i tentativi a raffica
                self.reply_json({"ok": False, "error": "password errata"}, status=401)
                return
            expires = int(time.time()) + SESSION_TTL_SECONDS
            session = sign_session(expires)
            attrs = ["ac_session=" + session, "Path=/", "HttpOnly", "SameSite=Lax", f"Max-Age={SESSION_TTL_SECONDS}"]
            if CONFIG["secure_cookies"]:
                attrs.append("Secure")
            self.send_response(200)
            self.send_header("Set-Cookie", "; ".join(attrs))
            self.send_header("Content-Type", "application/json")
            body = b'{"ok": true}'
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except Exception as exc:
            self.reply_json({"ok": False, "error": str(exc)}, status=500)

    def require_auth(self, send_body: bool = True) -> bool:
        if CONFIG["dev_no_auth"]:
            return True
        cookie_header = self.headers.get("Cookie", "")
        jar = cookies.SimpleCookie(cookie_header)
        morsel = jar.get("ac_session")
        if morsel and valid_session(morsel.value):
            return True
        if self.path.startswith("/api/"):
            self.reply_json({"ok": False, "error": "non autenticato"}, status=401, send_body=send_body)
        else:
            self.send_response(302)
            self.send_header("Location", "/login")
            self.end_headers()
        return False

    def serve_static(self, relative_path: str, send_body: bool = True) -> None:
        path = (WEBAPP_DIR / relative_path).resolve()
        if not str(path).startswith(str(WEBAPP_DIR.resolve())) or not path.is_file():
            self.send_error(404)
            return
        body = path.read_bytes()
        content_type = mimetypes.guess_type(path.name)[0] or "application/octet-stream"
        if path.suffix == ".webmanifest":
            content_type = "application/manifest+json"
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if send_body:
            self.wfile.write(body)

    def json_request_ok(self) -> bool:
        """POST/PUT solo con corpo JSON: blocca i form cross-site (difesa CSRF)."""
        length = int(self.headers.get("Content-Length", "0") or 0)
        content_type = self.headers.get("Content-Type", "").split(";")[0].strip().lower()
        if length and content_type != "application/json":
            self.reply_json({"ok": False, "error": "Content-Type deve essere application/json"}, status=415)
            return False
        if length > MAX_BODY_BYTES:
            self.reply_json({"ok": False, "error": "richiesta troppo grande"}, status=413)
            return False
        return True

    def read_json(self) -> dict:
        length = min(int(self.headers.get("Content-Length", "0") or 0), MAX_BODY_BYTES)
        data = json.loads(self.rfile.read(length) or b"{}")
        if not isinstance(data, dict):
            raise ValueError("il corpo deve essere un oggetto JSON")
        return data

    def reply_json(self, body, status: int = 200, clear_cookie: bool = False, send_body: bool = True) -> None:
        data = json.dumps(body).encode()
        self.send_response(status)
        if clear_cookie:
            self.send_header("Set-Cookie", "ac_session=; Path=/; Max-Age=0; HttpOnly; SameSite=Lax")
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        if send_body:
            self.wfile.write(data)


def main() -> int:
    global SHELLY_HUB, FRIDGE_HUB
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8787)
    parser.add_argument("--dev-no-auth", action="store_true")
    parser.add_argument("--secure-cookies", action="store_true")
    args = parser.parse_args()

    auth_config = APP_CONFIG.get("auth", {})
    password = os.environ.get("AC_WEB_PASSWORD") or auth_config.get("password", "")
    if not password and not args.dev_no_auth:
        raise SystemExit("Imposta AC_WEB_PASSWORD oppure usa --dev-no-auth solo in locale.")

    CONFIG["password_hash"] = password_hash(password) if password else ""
    CONFIG["session_secret"] = (
        os.environ.get("AC_SESSION_SECRET")
        or auth_config.get("session_secret")
        or secrets.token_hex(32)
    )
    CONFIG["dev_no_auth"] = args.dev_no_auth
    CONFIG["secure_cookies"] = args.secure_cookies

    httpd = ThreadingHTTPServer((args.host, args.port), Handler)
    scheduler = threading.Thread(target=scheduler_loop, daemon=True)
    scheduler.start()
    if SHELLY_OPTIONS.get("enabled", True):
        SHELLY_HUB = shelly_control.ShellyHub(SHELLY_OPTIONS)
        poll_seconds = max(5.0, float(SHELLY_OPTIONS.get("poll_seconds", 30) or 30))
        threading.Thread(target=shelly_loop, args=(poll_seconds,), daemon=True).start()
    if FRIDGES:
        FRIDGE_HUB = fridge_control.FridgeHub(FRIDGES, APP_CONFIG.get("mqtt"))
        threading.Thread(target=fridge_loop, daemon=True).start()
    print(f"http://{args.host}:{args.port}")
    httpd.serve_forever()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

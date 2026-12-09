'use strict';

/* ---------------------------------------------------------------------------
   Stato applicazione
   --------------------------------------------------------------------------- */
let devices = [];
let commandGroups = [];
let timers = [];
let shelly = null;            // {channels, functions, last_poll, last_discovery}
let shellyFilter = localStorage.getItem('shellyFilter') || 'all';
let shellyEditing = '';       // id del canale con il pannello impostazioni aperto
let fridges = [];
let selectedHost = localStorage.getItem('selectedHost') || '';
let uiMode = localStorage.getItem('uiMode') || 'user';

const $ = id => document.getElementById(id);
const RING_CIRC = 2 * Math.PI * 52; // raggio 52 nel viewBox 120x120

/* ---------------------------------------------------------------------------
   Icone (SVG inline, stroke = currentColor)
   --------------------------------------------------------------------------- */
const ICONS = {
  power: '<path d="M12 3v9"/><path d="M6.6 6.6a8 8 0 1 0 10.8 0"/>',
  refresh: '<path d="M21 12a9 9 0 1 1-2.64-6.36"/><path d="M21 4v5h-5"/>',
  minus: '<path d="M5 12h14"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  snow: '<path d="M12 2v20M3.5 7 20.5 17M20.5 7 3.5 17"/><path d="M9 4l3 2 3-2M9 20l3-2 3 2"/>',
  flame: '<path d="M12 22a6 6 0 0 0 6-6c0-4.5-4-6-3.2-10C12 7 8 9.5 8 14.5A4 4 0 0 0 12 22z"/>',
  drop: '<path d="M12 3s6 6.4 6 11a6 6 0 0 1-12 0c0-4.6 6-11 6-11z"/>',
  wind: '<path d="M3 8h11a3 3 0 1 0-3-3"/><path d="M3 13h16a3 3 0 1 1-3 3"/><path d="M3 18h8"/>',
  bolt: '<path d="M13 2 4 14h7l-1 8 9-12h-7l1-8z"/>',
  leaf: '<path d="M5 19c0-8 6-14 14-14 0 8-6 14-14 14z"/><path d="M5 19c4-4 7-6 10-7"/>',
  moon: '<path d="M21 12.8A8 8 0 1 1 11.2 3 6.4 6.4 0 0 0 21 12.8z"/>',
  swapV: '<path d="M7 4v16M7 4 4 7M7 4l3 3M17 20V4M17 20l-3-3M17 20l3-3"/>',
  swapH: '<path d="M4 7h16M20 7l-3-3M20 7l-3 3M4 17h16M4 17l3-3M4 17l3 3"/>',
  sun: '<circle cx="12" cy="12" r="4"/><path d="M12 2v2M12 20v2M2 12h2M20 12h2M5 5l1.4 1.4M17.6 17.6 19 19M19 5l-1.4 1.4M6.4 17.6 5 19"/>',
  clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/>',
  bulb: '<path d="M9 18h6M10 21h4"/><path d="M12 3a6 6 0 0 0-3.5 10.9c.6.5 1 1.2 1 2V16h5v-.1c0-.8.4-1.5 1-2A6 6 0 0 0 12 3z"/>',
  plug: '<path d="M9 2v5M15 2v5M6 7h12v4a6 6 0 0 1-12 0V7zM12 17v5"/>',
  blinds: '<path d="M4 3h16M5 3v16M19 3v16M5 7h14M5 11h14M5 15h14M12 19v2"/>',
  boiler: '<rect x="6" y="2" width="12" height="16" rx="2"/><path d="M9 22v-4M15 22v-4M12 6c1.5 1.6 2 2.6 2 3.6a2 2 0 0 1-4 0c0-1 .5-2 2-3.6z"/>',
  pump: '<circle cx="12" cy="12" r="7"/><path d="M12 5v14M5 12h14M2 12h3M19 12h3"/>',
  gate: '<path d="M3 21V5M21 21V5M3 9h18M3 15h18M8 9v6M13 9v6M18 9v6"/>',
  gear: '<circle cx="12" cy="12" r="3"/><path d="M19.4 15a1.7 1.7 0 0 0 .3 1.8l.1.1a2 2 0 1 1-2.8 2.8l-.1-.1a1.7 1.7 0 0 0-1.8-.3 1.7 1.7 0 0 0-1 1.5V21a2 2 0 1 1-4 0v-.1a1.7 1.7 0 0 0-1.1-1.5 1.7 1.7 0 0 0-1.8.3l-.1.1a2 2 0 1 1-2.8-2.8l.1-.1a1.7 1.7 0 0 0 .3-1.8 1.7 1.7 0 0 0-1.5-1H3a2 2 0 1 1 0-4h.1a1.7 1.7 0 0 0 1.5-1.1 1.7 1.7 0 0 0-.3-1.8l-.1-.1a2 2 0 1 1 2.8-2.8l.1.1a1.7 1.7 0 0 0 1.8.3H9a1.7 1.7 0 0 0 1-1.5V3a2 2 0 1 1 4 0v.1a1.7 1.7 0 0 0 1 1.5 1.7 1.7 0 0 0 1.8-.3l.1-.1a2 2 0 1 1 2.8 2.8l-.1.1a1.7 1.7 0 0 0-.3 1.8V9a1.7 1.7 0 0 0 1.5 1H21a2 2 0 1 1 0 4h-.1a1.7 1.7 0 0 0-1.5 1z"/>',
  up: '<path d="M6 15l6-6 6 6"/>',
  down: '<path d="M6 9l6 6 6-6"/>',
  stop: '<rect x="7" y="7" width="10" height="10" rx="1.5"/>',
  fridge: '<rect x="5" y="2" width="14" height="20" rx="2"/><path d="M5 10h14M9 5v2M9 13v3"/>',
  alert: '<path d="M12 3 2 20h20L12 3z"/><path d="M12 10v4M12 17h.01"/>',
};

function icon(name, cls = '') {
  return `<svg class="ico ${cls}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">${ICONS[name] || ''}</svg>`;
}

/* ---------------------------------------------------------------------------
   Definizioni controlli
   --------------------------------------------------------------------------- */
const MODE_BUTTONS = [
  {command: 'mode_cool', label: 'Freddo', icon: 'snow', values: [2]},
  {command: 'mode_heat', label: 'Caldo', icon: 'flame', values: [4]},
  {command: 'mode_dry', label: 'Dry', icon: 'drop', values: [6]},
  {command: 'mode_fan', label: 'Ventola', icon: 'wind', values: [0]},
];

// Rispecchia la tabella FAN_SPEEDS del backend (aeh_lan_control.py):
// `values` sono i wind_status attesi in lettura. Tenere allineato.
const FAN_BUTTONS = [
  {command: 'speed_auto', label: 'Auto', values: [0]},
  {command: 'speed_1', label: '1', values: [4]},
  {command: 'speed_2', label: '2', values: [5]},
  {command: 'speed_3', label: '3', values: [6]},
  {command: 'speed_4', label: '4', values: [7]},
  {command: 'speed_5', label: '5', values: [8]},
  {command: 'speed_mute', label: 'Mute', values: [2]},
];

const QUICK_ACTIONS = [
  {command: 'turbo_on', label: 'Turbo', icon: 'bolt'},
  {command: 'energysave_on', label: 'Eco', icon: 'leaf'},
  {command: 'sleep_off', label: 'Sleep off', icon: 'moon'},
  {command: 'vert_swing', label: 'Swing ↕', icon: 'swapV'},
  {command: 'hor_swing', label: 'Swing ↔', icon: 'swapH'},
  {command: 'display_off', label: 'Display', icon: 'sun'},
];

const MODE_KEYS = {0: 'fan', 2: 'cool', 4: 'heat', 6: 'dry'};

/* ---------------------------------------------------------------------------
   Helper
   --------------------------------------------------------------------------- */
async function request(path, options = {}) {
  const res = await fetch(path, options);
  if (res.status === 401) {
    location.href = '/login';
    throw new Error('non autenticato');
  }
  return res;
}

function setBusy(value) {
  document.querySelectorAll('button, select, input').forEach(el => { el.disabled = value; });
}

function esc(value) {
  return String(value ?? '')
    .replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;')
    .replaceAll('"', '&quot;').replaceAll("'", '&#039;');
}

function fmtDate(value) {
  if (!value) return '-';
  const parsed = new Date(value);
  return Number.isNaN(parsed.getTime()) ? value : parsed.toLocaleString();
}

function clampTemp(value) {
  const temp = Number.parseInt(value, 10);
  if (Number.isNaN(temp)) return 24;
  return Math.min(32, Math.max(16, temp));
}

function selectedDevice() {
  return devices.find(d => d.ip === selectedHost) || devices[0] || null;
}

function stateClass(device) {
  const power = device?.status?.fields?.power;
  if (power === 'ON') return 'on';
  if (power === 'OFF') return 'off';
  return device?.status?.ok ? 'online' : 'err';
}

function stateLabel(device) {
  const power = device?.status?.fields?.power;
  if (power) return power;
  return device?.status?.ok ? 'ONLINE' : 'OFFLINE';
}

function modeLabel(value) {
  return {0: 'Ventola', 2: 'Freddo', 4: 'Caldo', 6: 'Dry'}[value] || rawStatusLabel(value);
}

function fanLabel(value) {
  const match = FAN_BUTTONS.find(b => (b.values || []).includes(value));
  return match ? match.label : rawStatusLabel(value);
}

function rawStatusLabel(value) {
  return value === undefined || value === null ? '-' : `Valore ${value}`;
}

/* ---------------------------------------------------------------------------
   Caricamento stato
   --------------------------------------------------------------------------- */
async function loadState() {
  try {
    const res = await request('/api/status');
    applyState(await res.json());
  } catch (err) {
    if (!$('status').textContent.includes('...')) $('status').textContent = 'Server non raggiungibile';
  }
}

// Forza la lettura SOLO del condizionatore selezionato.
async function refreshSelected() {
  const device = selectedDevice();
  if (!device) return;
  setBusy(true);
  $('status').textContent = `Lettura ${device.location || device.ip}...`;
  try {
    const res = await request(`/api/status?refresh=1&host=${encodeURIComponent(device.ip)}`);
    applyState(await res.json());
    $('status').textContent = `${device.location || device.ip}: stato aggiornato`;
  } catch (err) {
    $('status').textContent = 'Aggiornamento non riuscito';
  } finally {
    setBusy(false);
  }
}

function applyState(state) {
  devices = state.devices || [];
  commandGroups = state.commands || [];
  timers = state.timers || [];
  if (!devices.some(d => d.ip === selectedHost)) {
    selectedHost = devices[0]?.ip || '';
  }
  if (selectedHost) localStorage.setItem('selectedHost', selectedHost);

  renderDeviceRail();
  renderDeviceDetail();
  renderTimers();
  shelly = state.shelly || null;
  renderShelly();
  fridges = state.fridges || [];
  renderFridges();

  const online = devices.filter(d => d.status && d.status.ok).length;
  if (!$('status').textContent.includes('...')) {
    $('status').textContent = `${online}/${devices.length} online`;
  }
  $('lastPoll').textContent = fmtDate(state.last_poll);
  $('lastTimeSync').textContent = fmtDate(state.last_time_sync);
  $('lastTimer').textContent = fmtDate(state.last_timer_run);
  $('serverTime').textContent = fmtDate(state.server_time);
  $('backendState').textContent = state.busy ? `in corso: ${state.last_action || ''}` : (state.last_action || 'idle');
  $('footNote').textContent = `Ora server ${state.server_hhmm || ''}`;
}

/* ---------------------------------------------------------------------------
   Rendering
   --------------------------------------------------------------------------- */
function renderDeviceRail() {
  const rail = $('deviceList');
  if (!devices.length) {
    rail.innerHTML = '<div class="empty">Nessun condizionatore configurato.</div>';
    return;
  }
  rail.innerHTML = devices.map(d => {
    const f = d.status?.fields || {};
    const active = d.ip === selectedHost ? ' active' : '';
    const ambient = f.indoor_temperature_status ?? '–';
    return `
      <button class="chip${active}" type="button" onclick="selectDevice('${esc(d.ip)}')">
        <span class="chip-dot ${stateClass(d)}"></span>
        <span class="chip-body">
          <strong>${esc(d.location || d.name)}</strong>
          <small>${ambient}° · ${esc(stateLabel(d))}</small>
        </span>
      </button>`;
  }).join('');
}

function selectDevice(host) {
  selectedHost = host;
  localStorage.setItem('selectedHost', host);
  renderDeviceRail();
  renderDeviceDetail();
  renderTimers();
}

function renderDeviceDetail() {
  const c = $('deviceDetail');
  const device = selectedDevice();
  if (!device) {
    c.innerHTML = '<div class="empty">Nessun condizionatore configurato.</div>';
    return;
  }

  const f = device.status?.fields || {};
  const isOn = f.power === 'ON';
  const setTemp = clampTemp(f.indoor_temperature_setting ?? 24);
  const ambient = f.indoor_temperature_status ?? '–';
  const modeKey = MODE_KEYS[f.mode_status] || 'cool';
  const host = device.ip;
  const offset = RING_CIRC * (1 - (setTemp - 16) / 16);
  const sc = stateClass(device);

  c.innerHTML = `
    <article class="climate" data-climate="${modeKey}" data-power="${isOn ? 'on' : 'off'}">
      <div class="climate-top">
        <div>
          <span class="eyebrow">${esc(device.location || 'Ambiente')}</span>
          <h2>${esc(device.name)}</h2>
          <div class="sub monospace">${esc(device.ip)}</div>
        </div>
        <button class="icon-btn" type="button" title="Aggiorna questo condizionatore" onclick="refreshSelected()">${icon('refresh')}</button>
      </div>

      <div class="dial-wrap">
        <svg class="ring" viewBox="0 0 120 120">
          <defs>
            <linearGradient id="ringGrad" x1="0" y1="0" x2="1" y2="1">
              <stop offset="0" stop-color="var(--ring-a)"/>
              <stop offset="1" stop-color="var(--ring-b)"/>
            </linearGradient>
          </defs>
          <circle class="ring-track" cx="60" cy="60" r="52"/>
          <circle class="ring-fill" id="ringFill" cx="60" cy="60" r="52"
            stroke="url(#ringGrad)" stroke-dasharray="${RING_CIRC.toFixed(1)}" stroke-dashoffset="${offset.toFixed(1)}"/>
        </svg>
        <div class="dial-center">
          <span class="dial-chip ${sc}">${esc(stateLabel(device))}</span>
          <strong class="dial-temp"><span id="tempValue">${setTemp}</span><sup>°C</sup></strong>
          <span class="dial-sub">Ambiente ${ambient}°</span>
        </div>
      </div>

      <div class="stepper">
        <button class="round-btn" type="button" aria-label="Riduci" onclick="adjustTemp('${host}', -1)">${icon('minus')}</button>
        <input id="tempRange" type="range" min="16" max="32" step="1" value="${setTemp}"
          aria-label="Temperatura"
          oninput="previewTemperature(this.value)" onchange="setTemperature('${host}', this.value)">
        <button class="round-btn" type="button" aria-label="Aumenta" onclick="adjustTemp('${host}', 1)">${icon('plus')}</button>
      </div>

      <button class="power-toggle ${isOn ? 'is-on' : ''}" type="button" onclick="lanCmd('${host}', '${isOn ? 'off' : 'on'}')">
        ${icon('power')}<span>${isOn ? 'Spegni' : 'Accendi'}</span>
      </button>
    </article>

    <article class="block">
      <div class="block-head"><h3>Modalità</h3><span>${esc(f.mode_label || modeLabel(f.mode_status))}</span></div>
      <div class="seg seg-mode">
        ${MODE_BUTTONS.map(b => `
          <button type="button" class="${b.values.includes(f.mode_status) ? 'active' : ''}" onclick="lanCmd('${host}', '${b.command}')">
            ${icon(b.icon)}<span>${b.label}</span>
          </button>`).join('')}
      </div>
    </article>

    <article class="block">
      <div class="block-head"><h3>Ventola</h3><span>${esc(f.wind_label || fanLabel(f.wind_status))}</span></div>
      <div class="seg seg-fan">
        ${FAN_BUTTONS.map(b => `
          <button type="button" class="${b.values.includes(f.wind_status) ? 'active' : ''}" onclick="lanCmd('${host}', '${b.command}')">
            <span>${b.label}</span>
          </button>`).join('')}
      </div>
    </article>

    <article class="block">
      <div class="block-head"><h3>Funzioni rapide</h3></div>
      <div class="quick">
        ${QUICK_ACTIONS.map(b => `
          <button type="button" onclick="lanCmd('${host}', '${b.command}')">
            ${icon(b.icon)}<span>${b.label}</span>
          </button>`).join('')}
      </div>
    </article>

    <article class="block advanced-only">
      <details class="adv">
        <summary>Comandi avanzati</summary>
        <div class="adv-grid">${renderCommandGroups(host)}</div>
      </details>
    </article>
  `;
}

function updateDial(temp) {
  const value = clampTemp(temp);
  const label = $('tempValue');
  if (label) label.textContent = value;
  const fill = $('ringFill');
  if (fill) fill.style.strokeDashoffset = (RING_CIRC * (1 - (value - 16) / 16)).toFixed(1);
}

function previewTemperature(value) {
  updateDial(value);
}

function setTemperature(host, value) {
  return lanCmd(host, `temp_${clampTemp(value)}_C`);
}

function adjustTemp(host, delta) {
  const range = $('tempRange');
  const current = clampTemp(range ? range.value : 24);
  const next = clampTemp(current + delta);
  if (next === current) return;
  if (range) range.value = next;
  updateDial(next);
  setTemperature(host, next);
}

function renderCommandGroups(host) {
  return commandGroups.map(group => `
    <label>${esc(group.name)}
      <select onchange="if (this.value) lanCmd('${esc(host)}', this.value); this.value=''">
        <option value="">Scegli comando</option>
        ${group.commands.map(item => `<option value="${esc(item.command)}">${esc(item.label)}</option>`).join('')}
      </select>
    </label>`).join('');
}

function renderTimers() {
  const device = selectedDevice();
  const acTimers = timers.filter(t => !t.shelly);
  const visible = device ? acTimers.filter(t => t.host === device.ip) : acTimers;
  const box = $('timers');
  if (!visible.length) {
    box.innerHTML = '<div class="empty">Nessun timer per questo condizionatore.</div>';
    return;
  }
  box.innerHTML = visible.map(t => `
    <div class="timer-card">
      <div class="row">
        <span class="when">${t.command === 'on' ? 'Accendi' : 'Spegni'} · ${esc(t.at)}</span>
        <span class="pill ${t.enabled ? 'on' : 'off'}">${t.enabled ? 'Attivo' : 'In pausa'}</span>
      </div>
      ${t.label ? `<div class="meta">${esc(t.label)}</div>` : ''}
      <div class="meta">Stato: ${timerRuntimeLabel(t.runtime)}</div>
      ${t.last_run_at || t.last_run_date ? `<div class="meta">Ultima esecuzione: ${fmtDate(t.last_run_at || t.last_run_date)}</div>` : ''}
      ${t.last_result && t.last_result.ok === false ? `<div class="timer-error">${esc(t.last_result.error || 'comando non riuscito')}</div>` : ''}
      <div class="actions">
        <button class="btn" type="button" onclick="toggleTimer('${esc(t.id)}', ${t.enabled ? 'false' : 'true'})">${t.enabled ? 'Disattiva' : 'Attiva'}</button>
        <button class="danger" type="button" onclick="deleteTimer('${esc(t.id)}')">Elimina</button>
      </div>
    </div>`).join('');
}

function timerRuntimeLabel(runtime) {
  const labels = {
    'disabled': 'disattivato', 'wrong-day': 'non previsto oggi', 'done-today': 'eseguito oggi',
    'not-yet': 'non ancora scaduto', 'missed-window': 'finestra superata',
    'retry-wait': 'in attesa di ritentare', 'due': 'in scadenza ora',
    'invalid-time': 'orario non valido', 'waiting': 'in attesa',
  };
  if (!runtime) return '-';
  const label = labels[runtime.state] || runtime.state || '-';
  return runtime.due_delta_minutes === undefined ? label : `${label} (${runtime.due_delta_minutes} min)`;
}

/* ---------------------------------------------------------------------------
   Azioni
   --------------------------------------------------------------------------- */
async function lanCmd(host, command) {
  setBusy(true);
  $('status').textContent = `Invio ${command}...`;
  try {
    const res = await request('/api/lan-command', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({host, command}),
    });
    const data = await res.json();
    $('status').textContent = data.ok ? `${command}: ok` : `${command}: errore`;
    $('result').textContent = JSON.stringify(data, null, 2);
    await loadState();
  } catch (err) {
    $('status').textContent = `${command}: errore`;
  } finally {
    setBusy(false);
  }
}

async function createTimer(event) {
  event.preventDefault();
  const device = selectedDevice();
  if (!device) return;
  const form = event.currentTarget;
  const payload = {
    host: device.ip,
    command: form.command.value,
    at: form.at.value,
    label: form.label.value,
    enabled: true,
    days: [0, 1, 2, 3, 4, 5, 6],
  };
  try {
    const res = await request('/api/timers', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify(payload),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    if (!res.ok) {
      $('status').textContent = `Timer: ${body.error || 'errore'}`;
      return;
    }
    form.reset();
    await loadState();
  } catch (err) { /* gestito da request */ }
}

async function toggleTimer(id, enabled) {
  const timer = timers.find(t => t.id === id);
  if (!timer) return;
  try {
    const res = await request('/api/timers', {
      method: 'PUT',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({...timer, enabled}),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    if (!res.ok) $('status').textContent = `Timer: ${body.error || 'errore'}`;
  } catch (err) { /* gestito da request */ }
  await loadState();
  if (timer.shelly) rerenderShellyKeepingEdits();
}

async function deleteTimer(id) {
  if (!confirm('Eliminare questo timer?')) return;
  const isShelly = !!timers.find(t => t.id === id)?.shelly;
  try {
    const res = await request(`/api/timers?id=${encodeURIComponent(id)}`, {method: 'DELETE'});
    $('result').textContent = JSON.stringify(await res.json(), null, 2);
  } catch (err) { /* gestito da request */ }
  await loadState();
  if (isShelly) rerenderShellyKeepingEdits();
}

async function scan() {
  setBusy(true);
  $('status').textContent = 'Scansione rete in corso...';
  try {
    const res = await request('/api/scan');
    const data = await res.json();
    $('status').textContent = `Trovati ${data.hosts.length} host`;
    $('hosts').innerHTML = data.hosts.map(h => `
      <div class="card">
        <strong><code>${esc(h.ip)}</code></strong>
        <div class="muted">${esc(h.mac || '')} ${esc(h.vendor || '')}</div>
        <div>Porte: <code>${esc((h.open_ports || []).join(', '))}</code></div>
        ${h.http_title ? `<div>${esc(h.http_title)}</div>` : ''}
        <div>${(h.classification || []).map(x => `<span class="tag">${esc(x)}</span>`).join('')}</div>
      </div>`).join('');
    $('wifi').innerHTML = (data.wifi || []).map(n => `
      <div class="card">
        <strong>${esc(n.ssid || '(nascosta)')}</strong>
        <div class="muted"><code>${esc(n.bssid)}</code></div>
        <div>Canale ${esc(n.channel)} · ${esc(n.security || 'aperta')}</div>
      </div>`).join('');
    $('result').textContent = JSON.stringify(data, null, 2);
  } finally {
    setBusy(false);
  }
}

async function syncTime() {
  setBusy(true);
  $('status').textContent = 'Invio ora ai moduli...';
  try {
    const res = await request('/api/sync-time', {method: 'POST', headers: {'Content-Type': 'application/json'}, body: '{}'});
    $('result').textContent = JSON.stringify(await res.json(), null, 2);
    await loadState();
    $('status').textContent = 'Ora inviata';
  } finally {
    setBusy(false);
  }
}

async function logout() {
  await request('/api/logout', {method: 'POST', headers: {'Content-Type': 'application/json'}, body: '{}'});
  location.href = '/login';
}

/* ---------------------------------------------------------------------------
   Shelly (luci, prese, tapparelle, caldaia...) — controllo locale in LAN
   --------------------------------------------------------------------------- */
const FUNCTION_ICONS = {
  luce: 'bulb', presa: 'plug', tapparella: 'blinds', caldaia: 'boiler', riscaldamento: 'flame',
  acqua_calda: 'drop', pompa: 'pump', irrigazione: 'drop', ventilazione: 'wind', cancello: 'gate', altro: 'power',
};
const SHELLY_TIMER_COMMANDS = {
  relay: [['on', 'Accendi'], ['off', 'Spegni']],
  light: [['on', 'Accendi'], ['off', 'Spegni']],
  roller: [['open', 'Apri'], ['close', 'Chiudi']],
};
const SHELLY_ACTION_LABELS = {on: 'Accendi', off: 'Spegni', open: 'Apri', close: 'Chiudi', stop: 'Stop', toggle: 'Inverti'};

function shellyChannels() {
  return shelly?.channels || [];
}

function shellyById(id) {
  return shellyChannels().find(c => c.id === id);
}

function shellyIsOn(ch) {
  const st = ch.status || {};
  if (ch.kind === 'roller') return st.state === 'open' || st.state === 'close' || (st.position ?? 0) > 0;
  return !!st.on;
}

function rollerLabel(st) {
  if (!st) return '–';
  if (st.state === 'open') return 'In apertura';
  if (st.state === 'close') return 'In chiusura';
  if (typeof st.position === 'number' && st.positioning !== false) {
    if (st.position >= 100) return 'Aperta';
    if (st.position <= 0) return 'Chiusa';
    return `Aperta al ${st.position}%`;
  }
  return 'Ferma';
}

function renderShellyFilters(visible) {
  const used = [...new Set(visible.map(c => c.function))];
  if (shellyFilter !== 'all' && !used.includes(shellyFilter)) shellyFilter = 'all';
  const fnLabel = key => (shelly.functions || []).find(f => f.key === key)?.label || key;
  const chips = [['all', 'Tutti'], ...used.map(k => [k, fnLabel(k)])];
  $('shellyFilters').hidden = used.length < 2;
  $('shellyFilters').innerHTML = chips.map(([key, label]) => `
    <button type="button" class="${shellyFilter === key ? 'active' : ''}" onclick="setShellyFilter('${esc(key)}')">${esc(label)}</button>`).join('');
}

function setShellyFilter(key) {
  shellyFilter = key;
  localStorage.setItem('shellyFilter', key);
  renderShelly(true);
}

function renderShelly(force = false) {
  $('shellyBlock').hidden = !shelly;
  if (!shelly) return;
  // Non ridisegnare mentre si modifica un canale: si perderebbe quanto digitato.
  if (shellyEditing && !force) return;
  const showHidden = $('shellyShowHidden').checked;
  const all = shellyChannels();
  const visible = all.filter(c => showHidden || !c.hidden);
  const online = all.filter(c => c.status?.online).length;
  $('shellyCount').textContent = all.length ? `${online}/${all.length} online` : '';
  renderShellyFilters(visible);
  const list = visible.filter(c => shellyFilter === 'all' || c.function === shellyFilter);
  if (!all.length) {
    $('shellyList').innerHTML = `
      <div class="empty">Nessuno Shelly registrato.
        <button class="btn" type="button" onclick="discoverShelly()">Cerca Shelly in rete</button>
      </div>`;
    return;
  }
  $('shellyList').innerHTML = list.map(renderShellyCard).join('') || '<div class="empty">Nessun dispositivo con questo filtro.</div>';
}

function renderShellyCard(ch) {
  const st = ch.status || {};
  const id = esc(ch.id);
  const online = !!st.online;
  const on = shellyIsOn(ch);
  const power = typeof st.power_w === 'number' ? `${st.power_w.toFixed(st.power_w < 10 ? 1 : 0)} W` : '';
  let stateText = !ch.status ? 'In attesa' : !online ? (st.error || 'Offline') : ch.kind === 'roller' ? rollerLabel(st) : (on ? 'Acceso' : 'Spento');
  if (online && ch.kind === 'light' && on && typeof st.brightness === 'number') stateText += ` · ${st.brightness}%`;
  let controls = '';
  if (ch.kind === 'roller') {
    const pos = typeof st.position === 'number' ? st.position : 0;
    controls = `
      <div class="seg shelly-roller">
        <button type="button" ${online ? '' : 'disabled'} onclick="shellyCmd('${id}', 'open')">${icon('up')}<span>Apri</span></button>
        <button type="button" ${online ? '' : 'disabled'} onclick="shellyCmd('${id}', 'stop')">${icon('stop')}<span>Stop</span></button>
        <button type="button" ${online ? '' : 'disabled'} onclick="shellyCmd('${id}', 'close')">${icon('down')}<span>Chiudi</span></button>
      </div>
      ${st.positioning ? `
      <label class="shelly-range">Posizione <b id="pos-${id}">${pos}%</b>
        <input type="range" min="0" max="100" step="5" value="${pos}" ${online ? '' : 'disabled'}
          oninput="$('pos-${id}').textContent = this.value + '%'" onchange="shellyCmd('${id}', 'position', this.value)">
      </label>` : ''}`;
  } else {
    controls = `
      <button class="power-toggle ${on ? 'is-on' : ''}" type="button" ${online ? '' : 'disabled'}
        onclick="shellyCmd('${id}', '${on ? 'off' : 'on'}')">${icon('power')}<span>${on ? 'Spegni' : 'Accendi'}</span></button>
      ${ch.kind === 'light' ? `
      <label class="shelly-range">Luminosità <b id="bri-${id}">${st.brightness ?? '–'}%</b>
        <input type="range" min="1" max="100" step="1" value="${st.brightness ?? 50}" ${online ? '' : 'disabled'}
          oninput="$('bri-${id}').textContent = this.value + '%'" onchange="shellyCmd('${id}', 'brightness', this.value)">
      </label>` : ''}`;
  }
  return `
    <article class="shelly-card${online ? '' : ' is-offline'}${on ? ' is-on' : ''}${ch.hidden ? ' is-hidden' : ''}" data-function="${esc(ch.function)}">
      <div class="shelly-head">
        <span class="shelly-icon">${icon(FUNCTION_ICONS[ch.function] || 'power')}</span>
        <div class="shelly-title">
          <strong>${esc(ch.name)}</strong>
          <small>${esc([ch.location, ch.function_label].filter(Boolean).join(' · '))}</small>
        </div>
        <button class="icon-btn" type="button" title="Impostazioni" onclick="toggleShellyEditor('${id}')">${icon('gear')}</button>
      </div>
      <div class="shelly-state"><span class="chip-dot ${!online ? 'err' : on ? 'on' : 'off'}"></span>${esc(stateText)}${power ? `<span class="muted"> · ${power}</span>` : ''}${st.overpower ? '<span class="pill err">Sovraccarico</span>' : ''}</div>
      ${controls}
      ${shellyEditing === ch.id ? renderShellyEditor(ch) : ''}
    </article>`;
}

function renderShellyEditor(ch) {
  const id = esc(ch.id);
  const st = ch.status || {};
  const fnOptions = (shelly.functions || []).map(f =>
    `<option value="${esc(f.key)}" ${f.key === ch.function ? 'selected' : ''}>${esc(f.label)}</option>`).join('');
  const chTimers = timers.filter(t => t.shelly === ch.id);
  const cmds = SHELLY_TIMER_COMMANDS[ch.kind] || [];
  return `
    <form class="shelly-editor" onsubmit="saveShelly(event, '${id}')">
      <label>Nome<input name="name" type="text" maxlength="60" required value="${esc(ch.name)}"></label>
      <label>Stanza<input name="location" type="text" maxlength="60" value="${esc(ch.location)}" placeholder="es. Cucina"></label>
      <label>Funzione<select name="function">${fnOptions}</select></label>
      <label class="check"><input name="hidden" type="checkbox" ${ch.hidden ? 'checked' : ''}> Nascondi dalla schermata</label>
      <div class="shelly-editor-actions">
        <button class="btn primary" type="submit">Salva</button>
        <button class="btn" type="button" onclick="toggleShellyEditor('${id}')">Chiudi</button>
      </div>
    </form>
    <div class="shelly-timers">
      <div class="block-head"><h3>Timer</h3></div>
      ${chTimers.map(t => `
        <div class="timer-card">
          <div class="row">
            <span class="when">${esc(SHELLY_ACTION_LABELS[t.command] || t.command)} · ${esc(t.at)}</span>
            <span class="pill ${t.enabled ? 'on' : 'off'}">${t.enabled ? 'Attivo' : 'In pausa'}</span>
          </div>
          <div class="meta">Stato: ${timerRuntimeLabel(t.runtime)}</div>
          ${t.last_result && t.last_result.ok === false ? `<div class="timer-error">${esc(t.last_result.error || 'comando non riuscito')}</div>` : ''}
          <div class="actions">
            <button class="btn" type="button" onclick="toggleTimer('${esc(t.id)}', ${t.enabled ? 'false' : 'true'})">${t.enabled ? 'Disattiva' : 'Attiva'}</button>
            <button class="danger" type="button" onclick="deleteTimer('${esc(t.id)}')">Elimina</button>
          </div>
        </div>`).join('') || '<div class="muted">Nessun timer.</div>'}
      <form class="timer-form" onsubmit="createShellyTimer(event, '${id}')">
        <select name="command" aria-label="Azione">${cmds.map(([c, l]) => `<option value="${c}">${l}</option>`).join('')}</select>
        <input name="at" type="time" required aria-label="Ora">
        <button class="full" type="submit">Aggiungi timer</button>
      </form>
    </div>
    <div class="advanced-only muted shelly-meta">
      ${esc(ch.model)} · Gen${esc(ch.gen)} · <code>${esc(ch.ip)}</code> · <code>${esc(ch.mac)}</code>${ch.fw ? ` · fw ${esc(ch.fw)}` : ''}
      ${typeof st.rssi === 'number' ? ` · Wi-Fi ${st.rssi} dBm` : ''}${typeof st.temperature === 'number' ? ` · ${st.temperature.toFixed(0)} °C` : ''}
      · <a href="http://${esc(ch.ip)}/" target="_blank" rel="noopener">pagina del dispositivo</a>
      · <button class="linklike" type="button" onclick="forgetShelly('${esc(ch.mac)}', '${esc(ch.model)}')">dimentica</button>
    </div>`;
}

// Ridisegna la scheda Shelly aperta (es. dopo una modifica ai suoi timer)
// mantenendo quanto gia' digitato nel modulo impostazioni e nel modulo timer.
function rerenderShellyKeepingEdits() {
  const saved = [...document.querySelectorAll('#shellyList form')].map(form =>
    [...form.elements].filter(el => el.name).map(el => [el.name, el.type === 'checkbox' ? el.checked : el.value]));
  renderShelly(true);
  document.querySelectorAll('#shellyList form').forEach((form, i) => {
    (saved[i] || []).forEach(([name, value]) => {
      const el = form.elements[name];
      if (!el) return;
      if (el.type === 'checkbox') el.checked = value; else el.value = value;
    });
  });
}

function toggleShellyEditor(id) {
  shellyEditing = shellyEditing === id ? '' : id;
  renderShelly(true);
}

async function shellyCmd(id, action, value) {
  const ch = shellyById(id);
  const label = ch?.name || id;
  if (ch?.critical && ['off', 'close'].includes(action)
      && !confirm(`${label} è impostato come "${ch.function_label}". Vuoi davvero: ${SHELLY_ACTION_LABELS[action] || action}?`)) {
    return;
  }
  setBusy(true);
  $('status').textContent = `${label}: invio...`;
  try {
    const res = await request('/api/shelly/command', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({id, action, value}),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    $('status').textContent = res.ok && body.ok ? `${label}: fatto` : `${label}: ${body.error || 'errore'}`;
  } catch (err) {
    $('status').textContent = `${label}: errore`;
  } finally {
    setBusy(false);
    await loadState();
    // Le tapparelle si muovono per qualche secondo: rileggi dopo.
    if (ch?.kind === 'roller') window.setTimeout(() => refreshShelly(id), 4000);
  }
}

async function refreshShelly(id) {
  try {
    await request(`/api/shelly?refresh=1&id=${encodeURIComponent(id)}`);
  } catch (err) { /* ignora */ }
  await loadState();
}

async function saveShelly(event, id) {
  event.preventDefault();
  const form = event.currentTarget;
  const payload = {
    id,
    name: form.name.value,
    location: form.location.value,
    function: form.function.value,
    hidden: form.hidden.checked,
  };
  try {
    const res = await request('/api/shelly', {
      method: 'PUT',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify(payload),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    if (!res.ok) {
      $('status').textContent = `Salvataggio: ${body.error || 'errore'}`;
      return;
    }
    $('status').textContent = `${body.name}: salvato`;
    shellyEditing = '';
  } catch (err) { /* gestito da request */ }
  await loadState();
  renderShelly(true);
}

async function createShellyTimer(event, id) {
  event.preventDefault();
  const form = event.currentTarget;
  try {
    const res = await request('/api/timers', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({shelly: id, command: form.command.value, at: form.at.value, enabled: true, days: [0, 1, 2, 3, 4, 5, 6]}),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    if (!res.ok) $('status').textContent = `Timer: ${body.error || 'errore'}`;
    else form.reset();
  } catch (err) { /* gestito da request */ }
  await loadState();
  rerenderShellyKeepingEdits();
}

async function discoverShelly() {
  setBusy(true);
  $('status').textContent = 'Ricerca Shelly in rete...';
  try {
    const res = await request('/api/shelly/discover', {method: 'POST', headers: {'Content-Type': 'application/json'}, body: '{}'});
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    $('status').textContent = res.ok ? `Shelly trovati: ${body.found} (nuovi ${body.new})` : `Ricerca: ${body.error || 'errore'}`;
  } catch (err) {
    $('status').textContent = 'Ricerca Shelly non riuscita';
  } finally {
    setBusy(false);
    await loadState();
  }
}

async function forgetShelly(mac, model) {
  if (!confirm(`Togliere ${model} (${mac}) dall'elenco? Ricomparirà alla prossima ricerca se è ancora in rete.`)) return;
  try {
    const res = await request(`/api/shelly?mac=${encodeURIComponent(mac)}`, {method: 'DELETE'});
    $('result').textContent = JSON.stringify(await res.json(), null, 2);
  } catch (err) { /* gestito da request */ }
  shellyEditing = '';
  await loadState();
  renderShelly(true);
}

/* ---------------------------------------------------------------------------
   Frigo (firmware proprio: termostato e protezioni girano sul dispositivo)
   --------------------------------------------------------------------------- */
const FRIDGE_REASONS = {
  idle: 'Temperatura ok', cooling: 'Raffredda', disabled: 'Termostato spento',
  sensor_fault: 'Sensore guasto: compressore fermo', wait_min_off: 'Attende fermo minimo',
  wait_min_on: 'Attende marcia minima', max_on: 'Pausa dopo marcia lunga',
};

function fmtNum(value, digits = 1) {
  return typeof value === 'number' ? value.toFixed(digits) : '–';
}

function fridgeById(id) {
  return fridges.find(f => f.id === id);
}

function renderFridges() {
  $('fridgeBlock').hidden = !fridges.length;
  if (!fridges.length) return;
  $('fridges').innerHTML = fridges.map(fr => {
    const st = fr.status;
    const s = st?.state || {};
    const online = !!st?.online;
    const id = esc(fr.id);
    const badges = [];
    if (!st) badges.push('<span class="pill off">In attesa</span>');
    else if (!online) badges.push(`<span class="pill err">${esc(st.error || 'Offline')}</span>`);
    if (st?.state) {
      const wait = s.wait_s ? ` (${Math.ceil(s.wait_s / 60)} min)` : '';
      badges.push(s.compressor ? '<span class="pill cool">Compressore ON</span>' : '<span class="pill off">Compressore OFF</span>');
      badges.push(`<span class="pill ${s.sensor_fault ? 'err' : 'off'}">${esc(FRIDGE_REASONS[s.reason] || s.reason)}${wait}</span>`);
      if (s.alarm) badges.push(`<span class="pill err">${icon('alert', 'ico-sm')} Temperatura alta</span>`);
    }
    const sp = typeof s.setpoint === 'number' ? s.setpoint : null;
    const can = online && sp !== null;
    return `
      <article class="fridge-card${online ? '' : ' is-offline'}">
        <div class="fridge-head">
          <div>
            <span class="eyebrow">${esc(fr.location)}</span>
            <h3>${esc(fr.name)}</h3>
          </div>
          <button class="icon-btn" type="button" title="Aggiorna" onclick="refreshFridge('${id}')">${icon('refresh')}</button>
        </div>
        <div class="fridge-readings">
          <div><span class="fridge-temp">${fmtNum(s.temperature)}<sup>°C</sup></span><small>interna</small></div>
          <div><span class="fridge-hum">${fmtNum(s.humidity, 0)}<sup>%</sup></span><small>umidità</small></div>
        </div>
        <div class="fridge-badges">${badges.join('')}</div>
        <div class="stepper fridge-stepper">
          <button class="round-btn" type="button" aria-label="Setpoint giù" ${can ? '' : 'disabled'} onclick="stepFridgeSetpoint('${id}', -0.5)">${icon('minus')}</button>
          <div class="fridge-sp"><b>${sp === null ? '–' : sp.toFixed(1)}°C</b><small>${sp === null ? 'setpoint' : `parte a ${fmtNum(sp + s.diff_on)}, si ferma a ${fmtNum(sp - s.diff_off)}`}</small></div>
          <button class="round-btn" type="button" aria-label="Setpoint su" ${can ? '' : 'disabled'} onclick="stepFridgeSetpoint('${id}', 0.5)">${icon('plus')}</button>
        </div>
        <div class="quick fridge-actions">
          <button type="button" ${can ? '' : 'disabled'} onclick="toggleFridgeEnabled('${id}')">${icon('power')}<span>${s.enabled ? 'Spegni frigo' : 'Accendi frigo'}</span></button>
          <button type="button" ${can ? '' : 'disabled'} onclick="fridgeCmd('${id}', {light: ${!s.light}})">${icon('bulb')}<span>${s.light ? 'Luce: accesa' : 'Luce: spenta'}</span></button>
        </div>
        <div class="advanced-only muted fridge-meta">
          ${esc(fr.transport.toUpperCase())} · letto ${fmtDate(st?.updated_at)}${s.fw ? ` · firmware ${esc(s.fw)}` : ''}${s.wifi ? ` · ${esc(s.wifi.ssid)} ${s.wifi.rssi} dBm` : ''}${s.sensor_errors ? ` · errori sensore ${s.sensor_errors}` : ''}
        </div>
      </article>`;
  }).join('');
}

async function fridgeCmd(id, command) {
  const fr = fridgeById(id);
  const label = fr?.name || id;
  setBusy(true);
  $('status').textContent = `${label}: invio...`;
  try {
    const res = await request('/api/fridge-command', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({id, command}),
    });
    const body = await res.json();
    $('result').textContent = JSON.stringify(body, null, 2);
    if (!res.ok || !body.ok) throw new Error(body.error || 'errore');
    $('status').textContent = body.queued ? `${label}: comando inviato via MQTT` : `${label}: fatto`;
  } catch (err) {
    $('status').textContent = `${label}: ${err.message}`;
  } finally {
    setBusy(false);
    // Via MQTT lo stato nuovo arriva entro pochi secondi.
    window.setTimeout(loadState, fr?.transport === 'mqtt' ? 2500 : 0);
  }
}

function stepFridgeSetpoint(id, delta) {
  const s = fridgeById(id)?.status?.state;
  if (!s) return;
  const value = Math.round(Math.min(s.setpoint_max, Math.max(s.setpoint_min, s.setpoint + delta)) * 2) / 2;
  fridgeCmd(id, {setpoint: value});
}

function toggleFridgeEnabled(id) {
  const fr = fridgeById(id);
  const s = fr?.status?.state;
  if (!s) return;
  if (s.enabled && !confirm(`Spegnere il termostato di ${fr.name}? Il compressore resterà fermo.`)) return;
  fridgeCmd(id, {enabled: !s.enabled});
}

async function refreshFridge(id) {
  setBusy(true);
  try {
    await request(`/api/fridges?refresh=1&id=${encodeURIComponent(id)}`);
  } finally {
    setBusy(false);
    loadState();
  }
}

/* ---------------------------------------------------------------------------
   Modalità interfaccia
   --------------------------------------------------------------------------- */
function setUiMode(mode) {
  uiMode = mode === 'advanced' ? 'advanced' : 'user';
  localStorage.setItem('uiMode', uiMode);
  document.body.dataset.mode = uiMode;
  $('modeUser').classList.toggle('active', uiMode === 'user');
  $('modeAdvanced').classList.toggle('active', uiMode === 'advanced');
}

/* ---------------------------------------------------------------------------
   Avvio
   --------------------------------------------------------------------------- */
setUiMode(uiMode);
$('modeUser').addEventListener('click', () => setUiMode('user'));
$('modeAdvanced').addEventListener('click', () => setUiMode('advanced'));
$('timerForm').addEventListener('submit', createTimer);
$('scanBtn').addEventListener('click', scan);
$('syncTimeBtn').addEventListener('click', syncTime);
$('logoutBtn').addEventListener('click', logout);
$('shellyDiscoverBtn').addEventListener('click', discoverShelly);
$('shellyShowHidden').addEventListener('change', () => renderShelly(true));

if ('serviceWorker' in navigator) {
  navigator.serviceWorker.register('/sw.js').catch(() => {});
}

loadState();
window.setInterval(loadState, 30000);

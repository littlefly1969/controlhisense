#include "thermostat.h"

#include <math.h>
#include <string.h>

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static uint32_t clampu(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

void thermo_init(thermo_state_t *st)
{
    memset(st, 0, sizeof(*st));
    st->temperature = NAN;
    st->sensor_fault = true;     // finche' non arriva una lettura valida
    st->reason = THERMO_REASON_SENSOR_FAULT;
    // compressor=false e last_change_s=0: all'avvio il compressore e' considerato
    // "appena fermato", quindi il fermo minimo vale anche dopo un blackout.
}

void thermo_sanitize(thermo_cfg_t *cfg, float sp_min, float sp_max)
{
    if (isnan(cfg->setpoint)) cfg->setpoint = (sp_min + sp_max) / 2;
    cfg->setpoint = clampf(cfg->setpoint, sp_min, sp_max);
    cfg->diff_on = clampf(isnan(cfg->diff_on) ? 1.0f : cfg->diff_on, THERMO_DIFF_MIN, THERMO_DIFF_MAX);
    cfg->diff_off = clampf(isnan(cfg->diff_off) ? 1.0f : cfg->diff_off, THERMO_DIFF_MIN, THERMO_DIFF_MAX);
    cfg->min_off_s = clampu(cfg->min_off_s, THERMO_MIN_OFF_FLOOR_S, 3600);
    cfg->min_on_s = clampu(cfg->min_on_s, THERMO_MIN_ON_FLOOR_S, 3600);
    if (cfg->max_on_s != 0) cfg->max_on_s = clampu(cfg->max_on_s, 1800, 24 * 3600);
    cfg->sensor_timeout_s = clampu(cfg->sensor_timeout_s, 15, 600);
    cfg->alarm_delta = clampf(isnan(cfg->alarm_delta) ? 4.0f : cfg->alarm_delta, 1.0f, 20.0f);
    cfg->alarm_delay_s = clampu(cfg->alarm_delay_s, 60, 6 * 3600);
}

bool thermo_step(thermo_state_t *st, const thermo_cfg_t *cfg, uint32_t now_s,
                 bool reading_ok, float t)
{
    // Un tentativo senza dato (reading_ok = false) e' tollerato fino al timeout.
    // Una lettura riuscita ma non plausibile e' invece un guasto immediato, che
    // dura finche' non arriva una lettura plausibile.
    if (reading_ok) {
        const bool plausible = !isnan(t) && t >= THERMO_TEMP_VALID_MIN && t <= THERMO_TEMP_VALID_MAX;
        st->implausible = !plausible;
        if (plausible) {
            st->ever_valid = true;
            st->last_valid_s = now_s;
            st->temperature = t;
        }
    }
    st->sensor_fault = !st->ever_valid || st->implausible ||
                       (now_s - st->last_valid_s) > cfg->sensor_timeout_s;

    // Allarme temperatura alta (informativo, non cambia il comando).
    if (!st->sensor_fault && st->temperature > cfg->setpoint + cfg->alarm_delta) {
        if (!st->above_alarm) { st->above_alarm = true; st->above_since_s = now_s; }
        st->alarm = (now_s - st->above_since_s) >= cfg->alarm_delay_s;
    } else if (!st->sensor_fault) {
        st->above_alarm = false;
        st->alarm = false;
    }

    const uint32_t in_state = now_s - st->last_change_s;
    bool want = st->compressor;
    st->wait_s = 0;

    if (st->sensor_fault) {
        // Sicurezza: fermo subito, senza aspettare la marcia minima.
        want = false;
        st->reason = THERMO_REASON_SENSOR_FAULT;
    } else if (!cfg->enabled) {
        want = false;
        st->reason = THERMO_REASON_DISABLED;
    } else if (st->compressor) {
        if (cfg->max_on_s && in_state >= cfg->max_on_s) {
            want = false;
            st->reason = THERMO_REASON_MAX_ON;
        } else if (st->temperature <= cfg->setpoint - cfg->diff_off) {
            if (in_state >= cfg->min_on_s) {
                want = false;
                st->reason = THERMO_REASON_IDLE;
            } else {
                st->reason = THERMO_REASON_WAIT_ON;
                st->wait_s = cfg->min_on_s - in_state;
            }
        } else {
            st->reason = THERMO_REASON_COOLING;
        }
    } else {
        if (st->temperature >= cfg->setpoint + cfg->diff_on) {
            if (in_state >= cfg->min_off_s) {
                want = true;
                st->reason = THERMO_REASON_COOLING;
            } else {
                st->reason = THERMO_REASON_WAIT_OFF;
                st->wait_s = cfg->min_off_s - in_state;
            }
        } else {
            st->reason = THERMO_REASON_IDLE;
        }
    }

    if (want != st->compressor) {
        st->compressor = want;
        st->last_change_s = now_s;
    }
    return st->compressor;
}

const char *thermo_reason_str(thermo_reason_t r)
{
    switch (r) {
    case THERMO_REASON_IDLE: return "idle";
    case THERMO_REASON_COOLING: return "cooling";
    case THERMO_REASON_DISABLED: return "disabled";
    case THERMO_REASON_SENSOR_FAULT: return "sensor_fault";
    case THERMO_REASON_WAIT_OFF: return "wait_min_off";
    case THERMO_REASON_WAIT_ON: return "wait_min_on";
    case THERMO_REASON_MAX_ON: return "max_on";
    }
    return "?";
}

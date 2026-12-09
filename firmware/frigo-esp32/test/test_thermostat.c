// Test della logica termostato sul PC: make -C test
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include "../main/thermostat.h"

static thermo_cfg_t cfg(void)
{
    thermo_cfg_t c = {
        .enabled = true, .setpoint = 8.0f, .diff_on = 1.5f, .diff_off = 1.0f,
        .min_off_s = 180, .min_on_s = 180, .max_on_s = 0, .sensor_timeout_s = 120,
        .alarm_delta = 4.0f, .alarm_delay_s = 1800,
    };
    thermo_sanitize(&c, 0.0f, 15.0f);
    return c;
}

#define CHECK(x) do { if (!(x)) { printf("FALLITO %s:%d %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static int test_boot_waits_min_off(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(!thermo_step(&s, &c, 0, true, 12.0f));          // caldo ma appena acceso
    CHECK(s.reason == THERMO_REASON_WAIT_OFF && s.wait_s == 180);
    CHECK(!thermo_step(&s, &c, 179, true, 12.0f));
    CHECK(thermo_step(&s, &c, 180, true, 12.0f));         // dopo 3 minuti parte
    return 0;
}

static int test_hysteresis(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(!thermo_step(&s, &c, 1000, true, 9.4f));        // sotto 9.5: fermo
    CHECK(thermo_step(&s, &c, 1001, true, 9.5f));         // 8 + 1.5: parte
    CHECK(thermo_step(&s, &c, 2000, true, 7.1f));         // sopra 7: continua
    CHECK(!thermo_step(&s, &c, 2001, true, 7.0f));        // 8 - 1: si ferma
    CHECK(!thermo_step(&s, &c, 2002, true, 9.0f));        // dentro la banda: fermo
    return 0;
}

static int test_min_on_and_min_off(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(thermo_step(&s, &c, 1000, true, 10.0f));
    CHECK(thermo_step(&s, &c, 1100, true, 6.0f));         // freddo ma marcia minima
    CHECK(s.reason == THERMO_REASON_WAIT_ON && s.wait_s == 80);
    CHECK(!thermo_step(&s, &c, 1180, true, 6.0f));
    CHECK(!thermo_step(&s, &c, 1200, true, 12.0f));       // caldo ma fermo minimo
    CHECK(s.reason == THERMO_REASON_WAIT_OFF);
    CHECK(thermo_step(&s, &c, 1360, true, 12.0f));
    return 0;
}

static int test_sensor_fault_stops_immediately(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(thermo_step(&s, &c, 1000, true, 12.0f));
    CHECK(thermo_step(&s, &c, 1120, false, NAN));         // 120 s senza letture: ancora ok
    CHECK(!thermo_step(&s, &c, 1121, false, NAN));        // oltre il timeout: fermo subito
    CHECK(s.sensor_fault && s.reason == THERMO_REASON_SENSOR_FAULT);
    CHECK(!thermo_step(&s, &c, 1200, true, 85.0f));       // lettura assurda = ancora guasto
    CHECK(s.sensor_fault);
    CHECK(!thermo_step(&s, &c, 1250, true, 12.0f));       // torna buono, ma fermo minimo
    CHECK(!s.sensor_fault && s.reason == THERMO_REASON_WAIT_OFF);
    CHECK(thermo_step(&s, &c, 1301, true, 12.0f));
    return 0;
}

static int test_implausible_reading_stops_running_compressor(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(thermo_step(&s, &c, 1000, true, 12.0f));        // in marcia
    CHECK(!thermo_step(&s, &c, 1005, true, 85.0f));       // lettura riuscita ma assurda: fermo subito
    CHECK(s.sensor_fault && s.reason == THERMO_REASON_SENSOR_FAULT);
    CHECK(!thermo_step(&s, &c, 1006, false, NAN));        // tentativo fallito: resta guasto
    CHECK(s.sensor_fault);
    CHECK(!thermo_step(&s, &c, 1010, true, -55.0f));      // anche sotto range
    CHECK(s.sensor_fault);
    CHECK(!thermo_step(&s, &c, 1015, true, 12.0f));       // torna plausibile: guasto finito,
    CHECK(!s.sensor_fault && s.reason == THERMO_REASON_WAIT_OFF);   // ma vale il fermo minimo
    CHECK(thermo_step(&s, &c, 1185, true, 12.0f));
    return 0;
}

static int test_no_reading_at_boot_is_fault(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(!thermo_step(&s, &c, 500, false, NAN));
    CHECK(s.sensor_fault);
    return 0;
}

static int test_disable_and_max_on(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    CHECK(thermo_step(&s, &c, 1000, true, 12.0f));
    c.enabled = false;
    CHECK(!thermo_step(&s, &c, 1001, true, 12.0f));
    CHECK(s.reason == THERMO_REASON_DISABLED);
    c.enabled = true; c.max_on_s = 3600;
    thermo_sanitize(&c, 0, 15);
    CHECK(thermo_step(&s, &c, 1181, true, 12.0f));
    CHECK(thermo_step(&s, &c, 4780, true, 12.0f));
    CHECK(!thermo_step(&s, &c, 4781, true, 12.0f));
    CHECK(s.reason == THERMO_REASON_MAX_ON);
    return 0;
}

static int test_alarm(void)
{
    thermo_cfg_t c = cfg(); thermo_state_t s; thermo_init(&s);
    thermo_step(&s, &c, 1000, true, 12.5f);
    CHECK(!s.alarm);
    thermo_step(&s, &c, 2799, true, 12.5f);
    CHECK(!s.alarm);
    thermo_step(&s, &c, 2800, true, 12.5f);
    CHECK(s.alarm);
    thermo_step(&s, &c, 2801, true, 11.0f);
    CHECK(!s.alarm);
    return 0;
}

static int test_sanitize_floors(void)
{
    thermo_cfg_t c = { .setpoint = -10, .diff_on = 0, .diff_off = 99, .min_off_s = 5, .min_on_s = 1 };
    thermo_sanitize(&c, 0, 15);
    CHECK(c.setpoint == 0 && c.diff_on == THERMO_DIFF_MIN && c.diff_off == THERMO_DIFF_MAX);
    CHECK(c.min_off_s == THERMO_MIN_OFF_FLOOR_S && c.min_on_s == THERMO_MIN_ON_FLOOR_S);
    return 0;
}

int main(void)
{
    int (*tests[])(void) = {
        test_boot_waits_min_off, test_hysteresis, test_min_on_and_min_off,
        test_sensor_fault_stops_immediately, test_implausible_reading_stops_running_compressor,
        test_no_reading_at_boot_is_fault,
        test_disable_and_max_on, test_alarm, test_sanitize_floors,
    };
    int failed = 0;
    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); i++) failed += tests[i]();
    printf(failed ? "%d test falliti\n" : "tutti i test passati\n", failed);
    return failed ? 1 : 0;
}

// Logica del termostato frigo: codice puro, senza dipendenze da ESP-IDF,
// cosi' si testa sul PC (vedi test/). Tutti i tempi sono in secondi dall'avvio.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// Limiti fissi: nessuna impostazione via rete puo' scendere sotto questi valori.
#define THERMO_MIN_OFF_FLOOR_S   120u   // fermo minimo compressore (anti-ciclo)
#define THERMO_MIN_ON_FLOOR_S     30u
#define THERMO_DIFF_MIN          0.2f
#define THERMO_DIFF_MAX          5.0f
#define THERMO_TEMP_VALID_MIN  -40.0f   // letture fuori range = sensore guasto
#define THERMO_TEMP_VALID_MAX   60.0f

typedef struct {
    bool     enabled;          // termostato acceso dall'utente
    float    setpoint;         // °C
    float    diff_on;          // il compressore parte a setpoint + diff_on
    float    diff_off;         // e si ferma a setpoint - diff_off
    uint32_t min_off_s;        // fermo minimo prima di ripartire (vale anche dopo l'avvio)
    uint32_t min_on_s;         // marcia minima prima di fermarsi per temperatura
    uint32_t max_on_s;         // 0 = disattivato; oltre: fermata forzata
    uint32_t sensor_timeout_s; // senza letture valide da tanto: guasto -> compressore fermo
    float    alarm_delta;      // allarme se T > setpoint + alarm_delta...
    uint32_t alarm_delay_s;    // ...per almeno questo tempo
} thermo_cfg_t;

typedef enum {
    THERMO_REASON_IDLE = 0,      // fermo, temperatura ok
    THERMO_REASON_COOLING,       // in marcia, sta raffreddando
    THERMO_REASON_DISABLED,      // termostato spento dall'utente
    THERMO_REASON_SENSOR_FAULT,  // sensore guasto: fermo per sicurezza
    THERMO_REASON_WAIT_OFF,      // vorrebbe partire ma aspetta il fermo minimo
    THERMO_REASON_WAIT_ON,       // vorrebbe fermarsi ma aspetta la marcia minima
    THERMO_REASON_MAX_ON,        // fermata forzata per marcia troppo lunga
} thermo_reason_t;

typedef struct {
    bool     compressor;       // uscita richiesta al rele'
    uint32_t last_change_s;    // ultimo cambio di stato del compressore (0 = avvio)
    bool     ever_valid;
    uint32_t last_valid_s;     // ultima lettura valida
    float    temperature;      // ultima lettura valida
    bool     implausible;      // ultima lettura riuscita fuori range
    bool     sensor_fault;
    bool     alarm;            // temperatura alta da troppo tempo
    bool     above_alarm;
    uint32_t above_since_s;
    thermo_reason_t reason;
    uint32_t wait_s;           // secondi mancanti alla prossima azione permessa
} thermo_state_t;

void thermo_init(thermo_state_t *st);

// Applica i limiti fissi a una configurazione (chiamata su ogni modifica).
void thermo_sanitize(thermo_cfg_t *cfg, float sp_min, float sp_max);

// Da chiamare circa ogni secondo. Ritorna lo stato richiesto del compressore.
bool thermo_step(thermo_state_t *st, const thermo_cfg_t *cfg, uint32_t now_s,
                 bool reading_ok, float temperature);

const char *thermo_reason_str(thermo_reason_t r);

# Firmware frigo (ESP32, ESP-IDF)

Firmware proprio per il frigo, al posto di ESPHome. Fa le stesse cose, più alcune protezioni:

- legge temperatura e umidità da un **DHT22**;
- comanda il **relè del compressore** con un termostato a isteresi e la protezione anti-ciclo;
- comanda il **relè della luce**;
- espone una **pagina web locale d'emergenza** e un'API JSON;
- si collega facoltativamente a un **broker MQTT**, per i frigo fuori casa;
- gestisce **più reti Wi-Fi** e, se nessuna è raggiungibile, accende un **access point di configurazione**.

Tutta la logica di sicurezza gira sul chip. Il server di casa e MQTT possono solo
cambiare parametri, e il firmware li riporta comunque nei suoi limiti fissi.

## Sicurezza del compressore

| Regola | Valore di fabbrica | Limite fisso nel firmware |
|---|---|---|
| Partenza a setpoint + `diff_on` | 1,5 °C | 0,2 – 5 °C |
| Fermata a setpoint − `diff_off` | 1,0 °C | 0,2 – 5 °C |
| Fermo minimo prima di ripartire (`min_off_s`) | 180 s | **almeno 120 s** |
| Marcia minima prima di fermarsi per temperatura (`min_on_s`) | 180 s | almeno 30 s |
| Setpoint | 8 °C | 0 – 15 °C (Kconfig) |
| Marcia massima continua (`max_on_s`) | disattivata | 30 min – 24 h se attivata |

- **All'avvio**, anche dopo un blackout, i relè sono spenti prima ancora che il pin
  diventi un'uscita. Il compressore riparte solo dopo il fermo minimo. Con ESPHome
  ripartiva subito (`restore_mode: ALWAYS_ON`).
- **Sensore guasto**: se per 2 minuti non arriva una lettura valida, o se la lettura è
  fuori da −40…60 °C, il compressore si ferma subito e la pagina segnala il guasto.
- **Watchdog**: se il task di controllo si blocca per 10 s il chip si riavvia, e al
  riavvio i relè tornano spenti.
- **Rete**: il controllo non dipende da Wi-Fi, web o MQTT. Il frigo funziona anche
  completamente offline.
- **Allarme temperatura**: se la temperatura resta oltre setpoint + 4 °C per 30 minuti,
  il firmware segnala un allarme. È solo un avviso: il comando del compressore non cambia.

La logica del termostato è in `main/thermostat.c`, senza dipendenze da ESP-IDF, con i
test in `test/`:

```bash
make -C test        # compila ed esegue i test sul PC
```

## Hardware (frigo Roma)

| Funzione | GPIO | Note |
|---|---|---|
| DHT22 | 16 | serve una resistenza di pull-up da 4,7–10 kΩ (i moduli DHT22 ce l'hanno già) |
| Relè compressore | 27 | attivo basso |
| Relè luce | 26 | attivo basso, non ancora collegato |

Pin e polarità si cambiano in `idf.py menuconfig` → *Frigo* → *Hardware*.

## Compilare e installare

Serve ESP-IDF **v5.4** (https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32/get-started/).

```bash
cd firmware/frigo-esp32
idf.py set-target esp32
idf.py menuconfig          # Frigo → Rete: SSID, password, IP; password web; MQTT
idf.py build
```

Il file `sdkconfig` contiene le password: è escluso da Git e resta solo sul tuo PC.

### Passaggio da ESPHome senza rischi

Il punto è avere sempre un modo rapido per tornare indietro.

1. **Meglio ancora: un secondo ESP32** (devkit da pochi euro). Lo programmi e lo provi al
   banco con un DHT22 e i relè, senza compressore. Poi spegni il frigo, sposti i tre fili
   (DHT22, relè compressore, relè luce) e l'alimentazione sulla scheda nuova, e tieni la
   vecchia scheda ESPHome intatta: se qualcosa non va, la rimetti in un minuto.
2. **Con la stessa scheda**: prima fai il **backup completo della flash ESPHome**, così puoi
   ripristinarla esattamente com'è:

   ```bash
   esptool.py -p /dev/ttyUSB0 read_flash 0 0x400000 backup-esphome-frigo.bin
   # ripristino, se serve:
   esptool.py -p /dev/ttyUSB0 write_flash 0 backup-esphome-frigo.bin
   ```

   Controlla che il file pesi 4 MB e conservalo. Il ripristino richiede circa un minuto.
3. Fai l'installazione col frigo **spento dalla presa** e riaccendilo solo quando la
   pagina del frigo mostra temperatura e soglie corrette.
4. Dopo la riaccensione il compressore parte solo dopo 3 minuti (fermo minimo): è normale.
5. Nelle prime ore controlla dalla webapp che il compressore si accenda e si spenga alle soglie.

**Prima installazione (via USB)**: cancella la flash, perché la tabella delle partizioni è diversa da quella di ESPHome.

```bash
idf.py -p /dev/ttyUSB0 erase-flash flash monitor
```

**Aggiornamenti successivi (via rete)**: dalla pagina del frigo, sezione *Firmware*, carica
`build/frigo.bin`, oppure:

```bash
curl -u admin:PASSWORD --data-binary @build/frigo.bin http://192.168.1.50/api/ota
```

Il nuovo firmware parte "in prova": se entro 10 minuti non si collega alla rete, il
chip torna da solo alla versione precedente.

Prima di metterlo in servizio, provalo al banco con relè e sensore collegati e il
compressore **staccato**. Verifica che all'accensione i relè restino spenti, che
scattino alle soglie giuste e che, staccando il DHT22, il compressore si fermi.

## Rete

- Fino a **4 reti Wi-Fi**, provate in ordine, ciascuna con DHCP o IP statico. Si
  configurano dalla pagina web (*Rete, MQTT e password*).
- Se nessuna rete risponde per un minuto, si accende l'access point
  **`<nome>-setup`**, con la password AP impostata in menuconfig. Collegati e apri
  **http://192.168.4.1**. Il frigo intanto continua a riprovare le reti salvate, e
  l'access point si spegne 2 minuti dopo che una rete si è collegata.
- Pagina web e API sono protette con HTTP Basic, utente `admin`.

## API locale

| Metodo | Percorso | Uso |
|---|---|---|
| GET | `/` | pagina di controllo e configurazione |
| GET | `/api/status` | stato completo (JSON) |
| POST | `/api/set` | comandi, es. `{"setpoint": 7.5, "enabled": true, "light": false}` |
| GET / POST | `/api/config` | reti Wi-Fi, MQTT, nome, password. Il POST salva e riavvia |
| GET | `/api/wifi/scan` | reti visibili |
| POST | `/api/ota` | nuovo firmware (corpo binario) |
| POST | `/api/reboot` | riavvio |

Chiavi accettate da `/api/set`: `setpoint`, `enabled`, `light`, `diff_on`, `diff_off`,
`min_off_s`, `min_on_s`, `max_on_s`, `alarm_delta`, `alarm_delay_s`. Una chiave
sconosciuta fa rifiutare tutto il comando. Non esiste un comando diretto per il relè
del compressore.

## MQTT

Con un URI broker impostato (es. `mqtts://broker:8883`, TLS verificato con i certificati pubblici):

| Topic | Direzione | Contenuto |
|---|---|---|
| `<topic>/state` | frigo → | stato JSON, uguale a `/api/status` (retained, ogni 30 s e a ogni cambio) |
| `<topic>/availability` | frigo → | `online` / `offline` (retained, last will) |
| `<topic>/set` | → frigo | comandi JSON, come `/api/set` |
| `<topic>/result` | frigo → | `{"ok": true}` oppure `{"ok": false, "error": "..."}` |

Sul broker conviene dare al frigo un utente che può scrivere solo sotto il suo `<topic>`.

## Server di casa (webapp)

In `config.json` del server, sezione `fridges` (vedi `config.example.json`):

- `"transport": "http"` per un frigo nella stessa rete: il server legge `/api/status`
  ogni 30 s e invia i comandi a `/api/set`;
- `"transport": "mqtt"` per un frigo altrove: il server si iscrive al broker (sezione
  `mqtt`), e sul server serve `pip install paho-mqtt`.

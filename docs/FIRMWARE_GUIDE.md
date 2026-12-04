# Basilience ESP8266 Harvest Scale: Documentation

Sketch `BasilienceHarvestScale.ino` (display name "Basilience Harvest Scale v3"). Board: ESP8266.

## 1. What the scale does

The Harvest Scale is a small standalone digital scale. A farmer puts the harvested basil on the platform, the scale waits until the weight is steady, saves the weight, and sends it to Firebase. In the Basilience app, **Add Harvest** can then read that weight instead of typing it.

It is a separate device from the ESP32 main controller. It has its own identity in Firebase. Its access list is borrowed from the grow chamber it is paired to.

Main jobs:

- Weigh up to 20 kg with a load cell and an HX711 amplifier.
- Show the state and the weight on a 16x2 LCD.
- Decide by itself when a weight is final, and capture it once.
- Keep a captured weight safely in flash until Firebase confirms it, even across a power cycle.
- Show a live weight in Firebase every 5 seconds while idle.
- Set up Wi-Fi from a phone without reflashing.

## 2. Hardware

| Part | Details |
|---|---|
| ESP8266 board | Any board with the D-pin labels used here (for example NodeMCU or Wemos D1 mini) |
| HX711 amplifier | DOUT on D5 (GPIO14), SCK on D6 (GPIO12) |
| Load cell | 20 kg rated (`MAX_WEIGHT_GRAMS` = 20000) |
| LCD 16x2 with I2C backpack | SDA on D2 (GPIO4), SCL on D1 (GPIO5), address 0x27 (the display driver also tries 0x3F) |

## 3. Software structure

| File | Responsibility |
|---|---|
| `BasilienceHarvestScale.ino` | Constants, `setup()` and `loop()`: warm-up, zeroing, stability detection, capture. |
| `LoadCellManager` | Wraps the HX711 library. Starts the chip without hanging if it is missing, reads raw and averaged values with a timeout, tares, converts to grams with the calibration factor. |
| `DisplayManager` | LCD screens: boot, warm-up countdown, taring, ready, weight, and two-line messages. |
| `NetworkManager` | Wi-Fi connect and the setup portal (access point, DNS redirect, web pages). Credentials are stored in flash. |
| `FirebaseManager` | Device identity, time sync, writing live weight, the pending measurement store and its sync. |
| `LogoAsset.h` | Small inline logo used only by the setup web page. |
| `Secrets.h.example` | Template for `Secrets.h`, which holds the Firebase key, database URL and this unit's secret. |

## 4. How weighing works

### 4.1 Boot sequence

1. Start the LCD and show the boot screen.
2. Start the HX711 with a timeout. If it is not found, show "HX711 ERROR" but keep going so Wi-Fi setup still works.
3. Set the calibration factor.
4. Mount the flash file system (LittleFS) and recover any measurement that was saved but not yet synced.
5. Connect to Wi-Fi with the saved credentials. If that fails, open the setup portal. The scale keeps working locally while it waits.
6. If Wi-Fi is connected, start Firebase.
7. **Warm-up** with an empty platform (section 4.2).
8. **Tare** (section 4.3).
9. Show READY.

### 4.2 Warm-up

The load cell and the HX711 drift a little as they warm up. The scale watches the empty platform for at least 30 seconds (`WARMUP_MIN_TIME_MS`) and at most 60 seconds (`WARMUP_TIME_MS`). After the minimum, every 3 seconds it checks a window of 5 readings. The check passes when the spread and the drift between windows are both within 8 g (`ZERO_BASELINE_MAX_SPREAD_GRAMS`). Three passes in a row end the warm-up early. Otherwise it stops at 60 seconds. The LCD shows the remaining time.

### 4.3 Taring and software zero

At boot the scale averages 30 raw samples (`TARE_SAMPLES`) as the zero point.

After that, the scale keeps its zero accurate by itself. When an object that was captured is removed, the scale waits for the platform to settle empty (1.5 s, `EMPTY_SETTLE_MS`), collects 9 readings (`ZERO_BASELINE_SAMPLES`) and, if they are steady (spread within 8 g), updates a **software zero bias** to their median. A bias larger than 100 g (`MAX_SOFTWARE_ZERO_ABS_GRAMS`) is refused and the previous zero is kept. The display shows "ZEROING..." while this runs, and it is cancelled at once if a new load appears.

### 4.4 Reading the weight

- A new reading every 300 ms (`READING_INTERVAL_MS`), each averaged from 3 HX711 samples (`READING_SAMPLES`).
- The software zero bias is subtracted. Negative values are treated as 0.
- A 3-sample **median filter** removes single spikes.
- A **zero deadband** of 5 g forces tiny values near zero to exactly 0.
- Checks: an HX711 timeout, a NaN or infinite value, a value above 20 kg ("OVERLOAD") and a value below -1000 g each show an error and skip the reading.

### 4.5 Deciding a weight is final

The scale does not act on every reading. It captures a weight once, when it is sure.

1. **Minimum weight**: nothing is tracked below 50 g (`UPLOAD_MIN_GRAMS`). Below that the platform counts as empty.
2. **Stability**: it keeps the last 5 readings (`STABLE_READINGS`). They are stable when the highest minus the lowest is 10 g or less (`STABLE_THRESHOLD_GRAMS`).
3. **Hold**: once stable, the weight must stay stable for 1.5 seconds (`STABLE_HOLD_MS`).
4. **Capture**: the average of the buffer is the captured weight. It is written to flash first, and only then does the scale try to send it.

The LCD shows WEIGHING... "Hold still" while tracking, then SAVED or PENDING with the weight.

### 4.6 One measurement at a time

While a captured weight is still waiting to sync, a different object on the platform is not captured. The LCD shows "PENDING Check WiFi". Tracking restarts from a clean buffer when the pending weight clears.

### 4.7 Restack

If the weight on the platform changes by more than 25 g (`RESTACK_THRESHOLD_GRAMS`) away from the captured value without the platform being emptied, for example when more basil is added, the scale re-opens tracking and captures the new total. It keeps the same measurement id, so the record is updated and not duplicated.

### 4.8 Removing the object

When the platform goes back below 50 g the stability buffer and hold timer reset. If the load had been captured, the scale starts the zeroing step (section 4.3). An unsynced measurement is not affected: it stays in flash and survives power loss.

## 5. Wi-Fi setup

The scale has no Wi-Fi name or password in its code.

- On boot it loads saved credentials from flash (LittleFS). It tries up to 20 times, 500 ms apart.
- If there are none, or they fail, it starts its own network **Basilience-Scale-Setup**. A phone that joins it can open `http://192.168.4.1/` (a DNS server redirects every address there, so many phones open the page by themselves). The page has a form for the real network name and password. After submitting, the credentials are saved and the scale reconnects.
- Other pages: `/status` (progress), `/pending` (shows a measurement that has not synced yet) and `/pending/discard` (lets a person discard it).
- The scale keeps weighing while it waits for setup. Only Firebase sync is unavailable.
- If a working connection drops, it retries every 5 seconds and opens the setup portal after 30 seconds of being disconnected.

## 6. Cloud connection

### 6.1 Identity

Each scale has its own secret. It does not use the project-wide database secret.

1. On a fresh unit, the scale sends its MAC address and its secret over HTTPS to the `deviceAuthBootstrap` Cloud Function. If they match, the function returns a Firebase custom token for this device only.
2. The scale signs in and saves the **refresh token** and its device id in flash. Later boots restore the identity from the refresh token, without sending the secret again.
3. If the refresh token works but the saved device id is missing, the scale does a fresh bootstrap instead of risking writes to a wrong path.

Registering a new scale (done once, on the backend):

1. Generate a long random secret for the unit.
2. Choose a device id, for example `BSLN-SCALE-0001`.
3. In the Realtime Database, set `/provisioning/{MAC without colons}/deviceToken` to that device id.
4. Store the hash of the secret in Firestore `deviceCredentials/{deviceId}`.
5. Put the key, database URL and secret in `Secrets.h` (copy of `Secrets.h.example`).
6. Erase the flash before flashing a unit that previously held another secret, so no old refresh token remains.

### 6.2 Time

The ESP8266 has no clock, so each boot starts in 1970. Secure connections fail when the clock is wrong, so the scale syncs time from an NTP server before it connects. The same clock stamps a captured measurement. If the clock is not available at capture time the stamp is stored as 0, and the app treats 0 as "capture time unknown". If the clock syncs before the same measurement is uploaded in the same boot, the scale works backward from the uptime to fill in a real capture time.

### 6.3 Reconnecting

`loop()` retries Firebase every 30 seconds (`FIREBASE_RETRY_INTERVAL_MS`) when Wi-Fi is connected but Firebase is not ready. The retry runs only while the platform is empty, because it can block for several seconds and would otherwise disturb a weighing. A pending measurement is synced separately, every 3 seconds, with a quick single write, and that is allowed at any time.

### 6.4 What is written

| Path | Content |
|---|---|
| `devices/{deviceId}/harvestScale/liveWeight`, `lastSeen` | Current weight and the time it was written, updated every 5 seconds while idle. It is not written while a load is being tracked or captured. |
| `devices/{deviceId}/harvestScale/harvests/{measurementId}` | One record per confirmed measurement: `grams`, `kg`, `capturedAt` (epoch seconds, may be 0), `syncedAt`, `uptimeMs` and `measurementId`. |

The `measurementId` has the form `HS_<chipId>_<sequence>`. It is created once, offline, when the measurement is captured. A retry writes to the same path with `setJSON`, so a retry can never create a second entry, even if the first write succeeded but the confirmation was lost.

The pending measurement is stored as small files in LittleFS (grams, capture time, uptime and id). They are deleted only after Firebase confirms the write.

## 7. Pairing with a grow chamber

The scale has no owner of its own. In the app, an Admin pairs it from the device list (`Pair Harvest Scale`), which sets `harvestScaleId` on the controller's device record. A Cloud Function then copies the controller's access list to the scale (`parentDeviceId`), and removes the old access if the scale is paired somewhere else.

In the app, **Add Harvest** reads the newest record from `harvestScale/harvests` and lets the user accept it. The harvest is saved with source `SCALE`, together with the scale device id, the measurement id and the capture time.

## 8. LCD messages

| Message | Meaning |
|---|---|
| Basilience boot screen | Starting |
| Warm-up with seconds | Warming up, keep the platform empty |
| Taring | Setting zero |
| READY / Place harvest | Waiting for an object |
| WEIGHING... / Hold still | Object detected, waiting for a steady weight |
| Saving... | Sending to Firebase |
| SAVED and weight | Confirmed in Firebase |
| PENDING and weight | Saved in flash, waiting to sync |
| PENDING / Check WiFi | A measurement is waiting and the platform is empty or another object is on it |
| ZEROING... | Updating the zero after removal |
| Setup Mode / Join: Basilience-Scale-Setup | Wi-Fi setup portal is open |
| HX711 ERROR, Read timeout, Bad reading | Load cell wiring or chip problem |
| OVERLOAD / Max: 20 kg | Weight above the limit |
| Save failed! | The measurement could not be written to flash |

## 9. Settings you may need to change

All are constants at the top of `BasilienceHarvestScale.ino`.

| Constant | Value | Meaning |
|---|---|---|
| `CALIBRATION_FACTOR` | 112.21 | Raw counts per gram for this load cell and HX711. Find it again with a known weight whenever the load cell or the HX711 board is replaced. |
| `TARE_SAMPLES` | 30 | Samples averaged for the boot tare. |
| `READING_SAMPLES` | 3 | Samples averaged per reading. |
| `READING_INTERVAL_MS` | 300 | Time between readings. |
| `HX711_TIMEOUT_MS` | 1500 | How long to wait for the HX711 before an error. |
| `WARMUP_MIN_TIME_MS` / `WARMUP_TIME_MS` | 30000 / 60000 | Shortest and longest warm-up. |
| `WARMUP_STABILITY_WINDOW`, `WARMUP_REQUIRED_CONSECUTIVE_PASSES` | 5, 3 | Warm-up checks. |
| `ZERO_DEADBAND_GRAMS` | 5.0 | Values this close to zero show as 0. |
| `MAX_WEIGHT_GRAMS` | 20000 | Overload limit. |
| `UPLOAD_MIN_GRAMS` | 50.0 | Minimum weight to start tracking. |
| `STABLE_THRESHOLD_GRAMS` | 10.0 | Allowed spread for "stable". |
| `STABLE_READINGS` | 5 | Readings in the stability buffer. |
| `STABLE_HOLD_MS` | 1500 | How long the weight must stay stable. |
| `RESTACK_THRESHOLD_GRAMS` | 25.0 | Change that re-opens tracking. |
| `EMPTY_SETTLE_MS` | 1500 | Wait after removal before zeroing. |
| `ZERO_BASELINE_SAMPLES`, `ZERO_BASELINE_MAX_SPREAD_GRAMS`, `MAX_SOFTWARE_ZERO_ABS_GRAMS` | 9, 8.0, 100.0 | Zeroing checks. |
| `FIREBASE_RETRY_INTERVAL_MS` | 30000 | Cooldown between Firebase reconnect attempts. |
| `PENDING_SYNC_RETRY_INTERVAL_MS` | 3000 | Cooldown between pending sync attempts. |

Calibration steps: put a known weight on the platform after a normal start, compare the displayed grams with the true weight, and multiply `CALIBRATION_FACTOR` by (displayed / true). Repeat once to check.

## 10. Building and flashing

1. Install the Arduino IDE and the ESP8266 board package.
2. Install these libraries: HX711, LiquidCrystal I2C and the Firebase Arduino Client Library (`Firebase_ESP_Client`). LittleFS, the Wi-Fi, web server, DNS server and HTTP client parts come with the ESP8266 core.
3. Copy `Secrets.h.example` to `Secrets.h` and fill in your values. Do not share `Secrets.h`.
4. Select your ESP8266 board and open `BasilienceHarvestScale.ino`.
5. Upload. Open the Serial Monitor at 115200 baud to read the `[SCALE]`, `[WARMUP]`, `[ZERO]`, `[FB]` and `[PERF]` log lines.

## 11. Troubleshooting

| Symptom | Check |
|---|---|
| "HX711 ERROR" at boot | DOUT and SCK wiring (D5, D6), power to the HX711, and the load cell wires. |
| Weight is off by a constant amount | The tare. Restart with an empty platform. Check that nothing touches the platform. |
| Weight is off in proportion | `CALIBRATION_FACTOR`. Calibrate again. |
| Never captures | The weight stays below 50 g, or the readings keep changing more than 10 g. Check for vibration. |
| Always PENDING | No Wi-Fi, no Firebase, or the secret is not registered. Open `/pending` on the setup page to see the waiting measurement. |
| "Firebase FAILED" | The secret or the provisioning entry is wrong, or the clock could not sync. |
| Setup page does not open | Join `Basilience-Scale-Setup` and browse to `http://192.168.4.1/`. |

#include <time.h>
#include <math.h>

#include "LoadCellManager.h"
#include "DisplayManager.h"
#include "NetworkManager.h"
#include "FirebaseManager.h"
#include "Secrets.h"

// ============================================================
// BASILIENCE HARVEST SCALE
// Phase 3 - WiFi + Firebase Integration
// ESP8266 + HX711 + 20 kg Load Cell + 16x2 I2C LCD
// ============================================================

// ------------------------------------------------------------
// PIN ASSIGNMENTS
// ------------------------------------------------------------

constexpr uint8_t HX711_DOUT_PIN = D5;   // GPIO14
constexpr uint8_t HX711_SCK_PIN  = D6;   // GPIO12

// ------------------------------------------------------------
// LCD SETTINGS
// ------------------------------------------------------------

constexpr uint8_t LCD_I2C_ADDRESS = 0x27;
constexpr uint8_t LCD_COLS        = 16;
constexpr uint8_t LCD_ROWS        = 2;

constexpr float CALIBRATION_FACTOR = 112.21f;

// ------------------------------------------------------------
// SCALE SETTINGS
// ------------------------------------------------------------

constexpr uint8_t  TARE_SAMPLES        = 30;
constexpr uint8_t  READING_SAMPLES     = 3;    // was 10 - the 3-sample median filter below provides the rejection this used to rely on the HX711 average alone for
constexpr unsigned long HX711_TIMEOUT_MS   = 1500;
constexpr unsigned long READING_INTERVAL_MS = 300;   // was 500

constexpr unsigned long WARMUP_TIME_MS = 60000;

constexpr unsigned long WARMUP_MIN_TIME_MS = 30000;

// How often (after the minimum) the rolling warm-up window is checked.
constexpr unsigned long WARMUP_EVAL_INTERVAL_MS = 3000;

constexpr uint8_t WARMUP_STABILITY_WINDOW = 5;

constexpr uint8_t WARMUP_REQUIRED_CONSECUTIVE_PASSES = 3;

// ------------------------------------------------------------
// ZERO DEADBAND
// ------------------------------------------------------------

constexpr float ZERO_DEADBAND_GRAMS = 5.0f;

// ------------------------------------------------------------
// SCALE CAPACITY
// ------------------------------------------------------------

constexpr float MAX_WEIGHT_GRAMS = 20000.0f;

constexpr float        UPLOAD_MIN_GRAMS       = 50.0f;
constexpr float        STABLE_THRESHOLD_GRAMS = 10.0f;
constexpr uint8_t      STABLE_READINGS        = 5;    // was 6
constexpr unsigned long STABLE_HOLD_MS        = 1500;  // was 3000

constexpr float RESTACK_THRESHOLD_GRAMS = 25.0f;

constexpr unsigned long EMPTY_SETTLE_MS = 1500;

constexpr uint8_t ZERO_BASELINE_SAMPLES = 9;

constexpr float ZERO_BASELINE_MAX_SPREAD_GRAMS = 8.0f;

constexpr float MAX_SOFTWARE_ZERO_ABS_GRAMS = 100.0f;

constexpr unsigned long FIREBASE_RETRY_INTERVAL_MS = 30000;

constexpr unsigned long PENDING_SYNC_RETRY_INTERVAL_MS = 3000;

// ------------------------------------------------------------
// OBJECTS
// ------------------------------------------------------------

LoadCellManager loadCell(
    HX711_DOUT_PIN,
    HX711_SCK_PIN
);

DisplayManager display(
    LCD_I2C_ADDRESS,
    LCD_COLS,
    LCD_ROWS
);

NetworkManager network;

FirebaseManager firebase(
    FB_API_KEY,
    FB_DATABASE_URL,
    HARVEST_SCALE_DEVICE_SECRET
);

// ------------------------------------------------------------
// STATE
// ------------------------------------------------------------

unsigned long lastReadingTime      = 0;
unsigned long lastLiveUpdateTime   = 0;   // Throttle Firebase liveWeight updates
unsigned long lastFirebaseRetryTime = 0;  // Cooldown for re-attempting firebase.begin()
unsigned long lastPendingSyncRetryTime = 0;  // Cooldown for re-attempting a pending measurement's sync

float displayWeightGrams = 0.0f;

// Stability tracking
float         stableReadings[STABLE_READINGS];
uint8_t       stableIndex      = 0;
bool          bufferFull       = false;
unsigned long stableStartTime  = 0;
bool          isStable         = false;

float   medianWindow[3]   = { 0.0f, 0.0f, 0.0f };
uint8_t medianFilterIndex = 0;
uint8_t medianFilterCount = 0;   // caps at 3 - guards against uninitialized slots right after startup/reset

bool  capturedThisLoad = false;

bool  loadActive = false;

String currentSessionMeasurementId = "";

float lastCapturedWeightGrams = 0.0f;

bool          awaitingAutoZero     = false;
unsigned long emptySettleStartTime = 0;   // when the current settle/retry window started

bool    collectingZeroBaseline = false;
float   zeroBaselineSamples[ZERO_BASELINE_SAMPLES];
uint8_t zeroBaselineCount      = 0;

unsigned long lastZeroUnstableLogTime = 0;

float softwareZeroBiasGrams = 0.0f;

String lastDisplayLine1;
String lastDisplayLine2;
bool   lastDisplayValid = false;

// [PERF] timing reference points - see showIfChanged()'s neighboring
// helpers, setup(), and the CAPTURE/RESET blocks in loop().
unsigned long perfScaleReadyTime      = 0; // last moment the scale became available for a NEW weighing
unsigned long perfLoadDetectedTime    = 0; // when the CURRENT load was first detected
unsigned long perfRemovalDetectedTime = 0; // when the current object's removal was first detected

// ============================================================
// HELPERS
// ============================================================

void resetMedianFilter()
{
    medianWindow[0]   = 0.0f;
    medianWindow[1]   = 0.0f;
    medianWindow[2]   = 0.0f;
    medianFilterIndex = 0;
    medianFilterCount = 0;
}

float pushMedianFilter(float candidate)
{
    medianWindow[medianFilterIndex] = candidate;
    medianFilterIndex = (medianFilterIndex + 1) % 3;

    if (medianFilterCount < 3) { medianFilterCount++; }

    if (medianFilterCount < 3)
    {
        return candidate;
    }

    float a = medianWindow[0];
    float b = medianWindow[1];
    float c = medianWindow[2];

    float lo = fminf(a, fminf(b, c));
    float hi = fmaxf(a, fmaxf(b, c));

    return a + b + c - lo - hi;   // median of 3 = sum - min - max
}

long displayGrams(float grams)
{
    return lroundf(grams);
}

void showIfChanged(const String& line1, const String& line2)
{
    if (lastDisplayValid && line1 == lastDisplayLine1 && line2 == lastDisplayLine2) { return; }
    display.showError(line1, line2);
    lastDisplayLine1 = line1;
    lastDisplayLine2 = line2;
    lastDisplayValid = true;

    Serial.print("[LCD] ");
    Serial.print(line1);
    Serial.print(" / ");
    Serial.println(line2);
}

// Fill stability buffer with a value (e.g. on tare/reset)
void resetStabilityBuffer(float value = 0.0f)
{
    for (uint8_t i = 0; i < STABLE_READINGS; i++)
    {
        stableReadings[i] = value;
    }

    stableIndex     = 0;
    bufferFull      = false;
    stableStartTime = 0;
    isStable        = false;

    resetMedianFilter();
}

void restartStabilityTracking()
{
    for (uint8_t i = 0; i < STABLE_READINGS; i++)
    {
        stableReadings[i] = 0.0f;
    }

    stableIndex     = 0;
    bufferFull      = false;
    stableStartTime = 0;
    isStable        = false;

    resetMedianFilter();
}

// Push reading into circular buffer and check stability
bool checkStability(float newReading)
{
    stableReadings[stableIndex] = newReading;
    stableIndex = (stableIndex + 1) % STABLE_READINGS;

    if (stableIndex == 0) { bufferFull = true; }

    if (!bufferFull) { return false; }

    float minVal = stableReadings[0];
    float maxVal = stableReadings[0];

    for (uint8_t i = 1; i < STABLE_READINGS; i++)
    {
        if (stableReadings[i] < minVal) { minVal = stableReadings[i]; }
        if (stableReadings[i] > maxVal) { maxVal = stableReadings[i]; }
    }

    return (maxVal - minVal) <= STABLE_THRESHOLD_GRAMS;
}

float stabilityAverageGrams()
{
    float sum = 0.0f;
    for (uint8_t i = 0; i < STABLE_READINGS; i++)
    {
        sum += stableReadings[i];
    }
    return sum / STABLE_READINGS;
}

float stabilitySpreadGrams()
{
    if (!bufferFull) { return 0.0f; }

    float minVal = stableReadings[0];
    float maxVal = stableReadings[0];

    for (uint8_t i = 1; i < STABLE_READINGS; i++)
    {
        if (stableReadings[i] < minVal) { minVal = stableReadings[i]; }
        if (stableReadings[i] > maxVal) { maxVal = stableReadings[i]; }
    }

    return maxVal - minVal;
}

float medianOfZeroBaseline()
{
    float sorted[ZERO_BASELINE_SAMPLES];
    for (uint8_t i = 0; i < ZERO_BASELINE_SAMPLES; i++) { sorted[i] = zeroBaselineSamples[i]; }

    for (uint8_t i = 1; i < ZERO_BASELINE_SAMPLES; i++)
    {
        float value = sorted[i];
        int8_t j = (int8_t)i - 1;
        while (j >= 0 && sorted[j] > value)
        {
            sorted[j + 1] = sorted[j];
            j--;
        }
        sorted[j + 1] = value;
    }

    return sorted[ZERO_BASELINE_SAMPLES / 2];
}

// ============================================================
// WARM-UP
// ============================================================

void warmUpScale(unsigned long startTime)
{
    Serial.println();
    Serial.println("====================================");
    Serial.println(" SCALE WARM-UP");
    Serial.println("====================================");
    Serial.println();
    Serial.println("[SCALE] Keep platform EMPTY.");
    Serial.println("[SCALE] Do NOT touch the scale.");

    unsigned long lastPrintTime = 0;
    unsigned long lastLcdTime   = 0;

    float         warmupWindow[WARMUP_STABILITY_WINDOW];
    uint8_t       warmupWindowCount  = 0;
    uint8_t       warmupWindowIndex  = 0;
    bool          haveLastWindowAvg  = false;
    float         lastWindowAvgGrams = 0.0f;
    uint8_t       consecutivePasses  = 0;
    unsigned long lastEvalTime       = 0;
    bool          completedEarly     = false;

    while (millis() - startTime < WARMUP_TIME_MS)
    {
        yield();

        network.update();

        long rawValue = 0;

        if (loadCell.readRawAverage(5, rawValue, HX711_TIMEOUT_MS))
        {
            unsigned long elapsed      = millis() - startTime;
            unsigned long remainingSec = (WARMUP_TIME_MS - elapsed) / 1000;

            if (millis() - lastPrintTime >= 5000)
            {
                lastPrintTime = millis();
                Serial.print("[WARMUP] Raw: ");
                Serial.print(rawValue);
                Serial.print(" | Remaining: ");
                Serial.print(remainingSec);
                Serial.println(" sec");
            }

            if (millis() - lastLcdTime >= 1000)
            {
                lastLcdTime = millis();
                display.showWarmUp(remainingSec);
            }

            float gramsEquiv = (float)rawValue / loadCell.getCalibrationFactor();

            warmupWindow[warmupWindowIndex] = gramsEquiv;
            warmupWindowIndex = (warmupWindowIndex + 1) % WARMUP_STABILITY_WINDOW;
            if (warmupWindowCount < WARMUP_STABILITY_WINDOW) { warmupWindowCount++; }

            if (elapsed >= WARMUP_MIN_TIME_MS &&
                warmupWindowCount >= WARMUP_STABILITY_WINDOW &&
                millis() - lastEvalTime >= WARMUP_EVAL_INTERVAL_MS)
            {
                lastEvalTime = millis();

                float minVal = warmupWindow[0];
                float maxVal = warmupWindow[0];
                float sum    = warmupWindow[0];
                for (uint8_t i = 1; i < WARMUP_STABILITY_WINDOW; i++)
                {
                    if (warmupWindow[i] < minVal) { minVal = warmupWindow[i]; }
                    if (warmupWindow[i] > maxVal) { maxVal = warmupWindow[i]; }
                    sum += warmupWindow[i];
                }

                // spread: short-term noise within THIS window (same shape
                // as checkStability()'s own min/max spread).
                float spread = maxVal - minVal;

                float windowAvg = sum / WARMUP_STABILITY_WINDOW;
                float drift     = haveLastWindowAvg ? fabsf(windowAvg - lastWindowAvgGrams) : spread;
                haveLastWindowAvg  = true;
                lastWindowAvgGrams = windowAvg;

                bool windowPasses = (spread <= ZERO_BASELINE_MAX_SPREAD_GRAMS) &&
                                    (drift  <= ZERO_BASELINE_MAX_SPREAD_GRAMS);

                consecutivePasses = windowPasses ? (consecutivePasses + 1) : 0;

                Serial.print("[WARMUP] ");
                Serial.print(elapsed / 1000);
                Serial.print("s | spread=");
                Serial.print(spread, 1);
                Serial.print(" drift=");
                Serial.print(drift, 1);
                Serial.print(" | ");
                Serial.println(windowPasses ? "ok" : "waiting");

                if (consecutivePasses >= WARMUP_REQUIRED_CONSECUTIVE_PASSES)
                {
                    Serial.print("[WARMUP] Stable early at ");
                    Serial.print(elapsed / 1000.0f, 1);
                    Serial.println("s");
                    completedEarly = true;
                    break;
                }
            }
        }

        delay(10);
    }

    if (!completedEarly)
    {
        Serial.print("[WARMUP] Maximum ");
        Serial.print(WARMUP_TIME_MS / 1000);
        Serial.println("s reached");
    }

    Serial.println("[SCALE] Warm-up complete.");
}

// ============================================================
// POST-REMOVAL SOFTWARE ZERO
// ============================================================

void evaluateZeroBaseline()
{
    float minVal = zeroBaselineSamples[0];
    float maxVal = zeroBaselineSamples[0];

    for (uint8_t i = 1; i < ZERO_BASELINE_SAMPLES; i++)
    {
        if (zeroBaselineSamples[i] < minVal) { minVal = zeroBaselineSamples[i]; }
        if (zeroBaselineSamples[i] > maxVal) { maxVal = zeroBaselineSamples[i]; }
    }

    float spread = maxVal - minVal;

    if (spread > ZERO_BASELINE_MAX_SPREAD_GRAMS)
    {
        // Throttled - a persistently unsettled platform would otherwise log
        // this once per 300ms reading cycle for as long as it stays noisy.
        if (millis() - lastZeroUnstableLogTime >= 2000)
        {
            lastZeroUnstableLogTime = millis();
            Serial.println("[ZERO] Empty baseline unstable — waiting.");
        }
        zeroBaselineCount = 0; // restart collection, keep waiting
        return;
    }

    float candidateBias = medianOfZeroBaseline();

    if (fabsf(candidateBias) > MAX_SOFTWARE_ZERO_ABS_GRAMS)
    {
        Serial.println("[ZERO] Baseline outside safe correction range — keeping previous zero.");
        zeroBaselineCount = 0; // restart collection, keep observing - never falls back to a hardware tare
        return;
    }

    Serial.println("[ZERO] Software zero updated.");
    Serial.print("[ZERO] Old bias: ");
    Serial.print(softwareZeroBiasGrams, 1);
    Serial.println(" g");
    Serial.print("[ZERO] New bias: ");
    Serial.print(candidateBias, 1);
    Serial.println(" g");
    Serial.print("[ZERO] Baseline spread: ");
    Serial.print(spread, 1);
    Serial.println(" g");

    softwareZeroBiasGrams = candidateBias;

    resetStabilityBuffer(0.0f);
    capturedThisLoad            = false;
    loadActive                  = false;
    awaitingAutoZero            = false;
    collectingZeroBaseline      = false;
    zeroBaselineCount           = 0;
    currentSessionMeasurementId = "";
    lastCapturedWeightGrams     = 0.0f;

    lastLiveUpdateTime = 0;

    perfScaleReadyTime = millis();
    Serial.print("[PERF] Re-armed: +");
    Serial.print(perfScaleReadyTime - perfRemovalDetectedTime);
    Serial.println("ms");
}

void showWifiSetupModeOnDisplay()
{
    display.showError("Setup Mode", "Join: Basilience-Scale-Setup");
}

// ============================================================
// SETUP
// ============================================================

void setup()
{
    Serial.begin(115200);
    delay(200); // brief USB-serial settle - not required by any hardware init step below

    Serial.println();
    Serial.println("====================================");
    Serial.println("   Basilience Harvest Scale v3");
    Serial.println("====================================");

    // --------------------------------------------------------
    // LCD
    // --------------------------------------------------------

    display.begin();
    display.showBoot();
    delay(400); // brief branding pause - UI only, not a hardware requirement

    // --------------------------------------------------------
    // HX711
    // --------------------------------------------------------

    Serial.println("[SCALE] Initializing HX711...");

    if (!loadCell.begin(HX711_TIMEOUT_MS))
    {
        Serial.println("[SCALE] ERROR: HX711 not detected. Continuing without it - WiFi/Firebase setup still runs.");
        display.showError("HX711 ERROR!", "Check wiring");
        delay(1000);
    }
    else
    {
        Serial.println("[SCALE] HX711 detected.");
    }
    loadCell.setCalibrationFactor(CALIBRATION_FACTOR);

    // --------------------------------------------------------
    // PHYSICAL WARM-UP TIMING START (see warmUpScale()'s own comment)
    // --------------------------------------------------------

    unsigned long warmupStartTime = millis();
    Serial.print("[PERF] Boot HX711 ready: ");
    Serial.print(warmupStartTime);
    Serial.println("ms");

    if (!firebase.beginLocalStorage())
    {
        Serial.println("[SCALE] WARNING: Local storage unavailable - a confirmed measurement could not be recovered/persisted across reboots.");
    }

    network.setPendingMeasurementProvider(
        [](){ return firebase.hasPendingMeasurement(); },
        [](){ return firebase.getPendingGrams(); },
        [](){ return firebase.getPendingMeasurementId(); },
        []() {
            bool discarded = firebase.discardPendingMeasurement();
            if (discarded)
            {
                capturedThisLoad            = false;
                loadActive                  = false;
                resetStabilityBuffer(0.0f);
                currentSessionMeasurementId = "";
                lastCapturedWeightGrams     = 0.0f;
            }
            return discarded;
        }
    );

    // --------------------------------------------------------
    // WIFI
    // --------------------------------------------------------

    display.showError("Connecting WiFi", "Please wait...");

    Serial.println();
    Serial.println("====================================");
    Serial.println("[WIFI] Loading saved credentials...");
    Serial.println("====================================");

    bool wifiOk = network.connect(showWifiSetupModeOnDisplay);

    if (wifiOk)
    {
        display.showError("WiFi Connected!", network.getIPAddress());
        delay(500);
    }
    else if (network.isProvisioning())
    {
        Serial.println("[WIFI] Setup portal active - scale continues in offline/local mode.");
        delay(1000); // Let showWifiSetupModeOnDisplay()'s message stay readable briefly.
    }
    else
    {
        Serial.println("[WIFI] Offline mode — no Firebase upload.");
        display.showError("WiFi FAILED", "Offline mode");
        delay(1000);
    }

    // --------------------------------------------------------
    // FIREBASE — only if WiFi connected
    // --------------------------------------------------------

    if (wifiOk)
    {
        display.showError("Firebase init...", "Please wait...");

        if (firebase.begin())
        {
            display.showError("Firebase OK!", "");
            delay(400);
        }
        else
        {
            Serial.println("[FB] Firebase init failed.");
            display.showError("Firebase FAILED", "Check config");
            delay(1000);
        }
    }

    // --------------------------------------------------------
    // WARM-UP (60 seconds of physical settling, minus whatever elapsed
    // above since the HX711 finished initializing - see warmUpScale())
    // --------------------------------------------------------

    warmUpScale(warmupStartTime);
    Serial.print("[PERF] Physical warmup complete: ");
    Serial.print(millis());
    Serial.println("ms");

    // --------------------------------------------------------
    // TARE
    // --------------------------------------------------------

    Serial.println();
    Serial.println("====================================");
    Serial.println(" TARE");
    Serial.println("====================================");
    Serial.println("[SCALE] Platform must be EMPTY. Taring...");

    display.showTaring();

    if (!loadCell.tare(TARE_SAMPLES, HX711_TIMEOUT_MS))
    {
        Serial.println("[SCALE] ERROR: Unable to tare. Continuing without it - WiFi/Firebase and the setup portal stay up.");
        display.showError("Tare failed!", "Check HX711");
        delay(1000);
    }
    else
    {
        Serial.println("[SCALE] Tare complete.");

        Serial.print("[SCALE] Tare offset: ");
        Serial.println(loadCell.getOffset());

        softwareZeroBiasGrams = 0.0f;
    }

    Serial.println();
    Serial.println("====================================");
    Serial.println(" SCALE READY");
    Serial.println("====================================");

    resetStabilityBuffer(0.0f);

    display.showReady();
    delay(500);

    perfScaleReadyTime = millis();
    Serial.print("[PERF] Scale ready: ");
    Serial.print(perfScaleReadyTime);
    Serial.println("ms");
}

// ============================================================
// LOOP
// ============================================================

void loop()
{

    network.update();

    firebase.pollReconnect();

    // --------------------------------------------------------
    // READING INTERVAL
    // --------------------------------------------------------

    if (millis() - lastReadingTime < READING_INTERVAL_MS) { return; }
    lastReadingTime = millis();

    float sensorWeightGrams = 0.0f;

    if (!loadCell.readWeightGrams(READING_SAMPLES, sensorWeightGrams, HX711_TIMEOUT_MS))
    {
        Serial.println("[SCALE] ERROR: HX711 read timeout.");
        showIfChanged("Read timeout!", "Check HX711");
        return;
    }

    if (isnan(sensorWeightGrams) || isinf(sensorWeightGrams))
    {
        Serial.println("[SCALE] ERROR: Corrupted reading (NaN/Inf).");
        showIfChanged("Bad reading!", "");
        return;
    }

    if (sensorWeightGrams > MAX_WEIGHT_GRAMS)
    {
        Serial.println("[SCALE] ERROR: Weight exceeds 20 kg.");
        showIfChanged("OVERLOAD!", "Max: 20 kg");
        return;
    }

    if (sensorWeightGrams < -1000.0f)
    {
        Serial.println("[SCALE] ERROR: Invalid negative reading.");
        showIfChanged("Bad reading!", "");
        return;
    }

    if (collectingZeroBaseline && zeroBaselineCount < ZERO_BASELINE_SAMPLES)
    {
        zeroBaselineSamples[zeroBaselineCount] = sensorWeightGrams;
        zeroBaselineCount++;
    }

    float correctedWeightGrams = sensorWeightGrams - softwareZeroBiasGrams;

    bool zeroingCancelledThisCycle = false;

    if (awaitingAutoZero && correctedWeightGrams >= UPLOAD_MIN_GRAMS)
    {
        Serial.println("[SCALE] Zeroing cancelled — load detected.");
        awaitingAutoZero          = false;
        collectingZeroBaseline    = false;
        zeroBaselineCount         = 0;
        zeroingCancelledThisCycle = true;
    }

    float medianCandidate = (correctedWeightGrams < 0.0f) ? 0.0f : correctedWeightGrams;

    float filteredWeightGrams = pushMedianFilter(medianCandidate);

    // --------------------------------------------------------
    // ZERO DEADBAND
    // --------------------------------------------------------

    if (filteredWeightGrams >= -ZERO_DEADBAND_GRAMS && filteredWeightGrams <= ZERO_DEADBAND_GRAMS)
    {
        filteredWeightGrams = 0.0f;
    }

    bool platformEmpty = filteredWeightGrams < UPLOAD_MIN_GRAMS;

    if (platformEmpty && !zeroingCancelledThisCycle)
    {
        if (awaitingAutoZero)
        {
            if (!collectingZeroBaseline)
            {
                if (millis() - emptySettleStartTime >= EMPTY_SETTLE_MS)
                {
                    Serial.println("[SCALE] Platform settled empty — collecting zero baseline.");
                    collectingZeroBaseline = true;
                    zeroBaselineCount      = 0;
                }
                // else: still in the initial settle wait.
            }
            else if (zeroBaselineCount >= ZERO_BASELINE_SAMPLES)
            {
                evaluateZeroBaseline(); // accepts, or restarts collection - see its own comment
            }
            // else: still collecting samples this cycle onward.
        }
        else if (loadActive)
        {
            bool sessionWasCaptured = capturedThisLoad || !currentSessionMeasurementId.isEmpty();
            if (sessionWasCaptured)
            {
                Serial.println("[SCALE] Object removed — waiting for empty platform to settle.");
                awaitingAutoZero       = true;
                collectingZeroBaseline = false;
                emptySettleStartTime   = millis();
                perfRemovalDetectedTime = millis();
            }
            else
            {
                Serial.println("[SCALE] Platform empty. Weighing session reset.");
                resetStabilityBuffer(0.0f);
                loadActive = false;
                currentSessionMeasurementId = "";
                lastCapturedWeightGrams     = 0.0f;
                lastLiveUpdateTime = 0;
            }
        }
    }

    if (capturedThisLoad && !awaitingAutoZero &&
        filteredWeightGrams >= UPLOAD_MIN_GRAMS &&
        fabsf(filteredWeightGrams - lastCapturedWeightGrams) > RESTACK_THRESHOLD_GRAMS)
    {
        Serial.print("[SCALE] Weight changed on platform (restack) - re-evaluating: ");
        Serial.print(lastCapturedWeightGrams, 1);
        Serial.print(" g -> ~");
        Serial.print(filteredWeightGrams, 1);
        Serial.println(" g");
        capturedThisLoad = false;
        restartStabilityTracking();
    }

    if (platformEmpty && network.isConnected() && !firebase.isReady() &&
        millis() - lastFirebaseRetryTime >= FIREBASE_RETRY_INTERVAL_MS)
    {
        lastFirebaseRetryTime = millis();
        firebase.startReconnect();
    }

    if (firebase.isReady() && firebase.hasPendingMeasurement() &&
        millis() - lastPendingSyncRetryTime >= PENDING_SYNC_RETRY_INTERVAL_MS)
    {
        lastPendingSyncRetryTime = millis();

        if (firebase.syncPendingMeasurement())
        {
            Serial.println("[FB] Pending measurement synced (retry).");

            if (capturedThisLoad)
            {
                showIfChanged("SAVED", String(displayGrams(displayWeightGrams)) + " g");
            }
        }
    }

    bool nowStable = false;
    bool blockedByOtherSessionPending =
        firebase.hasPendingMeasurement() && currentSessionMeasurementId.isEmpty();

    if (filteredWeightGrams >= UPLOAD_MIN_GRAMS)
    {
        if (!loadActive)
        {
            // [PERF] Load detected: time since the scale last became
            // available (boot's "Scale ready" or the last "Re-armed").
            perfLoadDetectedTime = millis();
            Serial.print("[PERF] Load detected: +");
            Serial.print(perfLoadDetectedTime - perfScaleReadyTime);
            Serial.println("ms");
        }

        loadActive = true;

        if (!capturedThisLoad && !blockedByOtherSessionPending)
        {
            nowStable = checkStability(filteredWeightGrams);
        }
    }

    float reportedGrams = bufferFull ? stabilityAverageGrams() : filteredWeightGrams;

    Serial.print("[SCALE] sensor=");
    Serial.print(sensorWeightGrams, 1);
    Serial.print(" corrected=");
    Serial.print(correctedWeightGrams, 1);
    Serial.print(" filtered=");
    Serial.print(filteredWeightGrams, 1);
    Serial.print(" spread=");
    Serial.print(stabilitySpreadGrams(), 1);
    Serial.print(" stable=");
    Serial.print(isStable ? "YES" : "NO");

    if (isStable)
    {
        Serial.print(" hold=");
        Serial.print(millis() - stableStartTime);
        Serial.print("/");
        Serial.print(STABLE_HOLD_MS);
    }

    Serial.println();

    if (awaitingAutoZero)
    {
        showIfChanged("ZEROING...", "Please wait");
    }
    else if (blockedByOtherSessionPending)
    {
        showIfChanged("PENDING", "Check WiFi");
    }
    else if (!capturedThisLoad && loadActive)
    {
        displayWeightGrams = reportedGrams;
        showIfChanged("WEIGHING...", "Hold still");
    }
    else if (firebase.hasPendingMeasurement())
    {
        // THIS session's own total, already captured (or its load already
        // removed), still unsynced.
        if (platformEmpty)
        {
            showIfChanged("PENDING", "Check WiFi");
        }
        else
        {
            showIfChanged("PENDING", String(displayGrams(firebase.getPendingGrams())) + " g");
        }
    }
    else if (platformEmpty)
    {
        showIfChanged("READY", "Place harvest");
    }

    if (firebase.isReady() &&
        !loadActive &&
        millis() - lastLiveUpdateTime >= 5000)
    {
        lastLiveUpdateTime = millis();
        firebase.updateLiveWeight(reportedGrams);
    }

    if (filteredWeightGrams >= UPLOAD_MIN_GRAMS && !capturedThisLoad && !blockedByOtherSessionPending)
    {
        if (nowStable)
        {
            // Start stability timer on first stable detection
            if (!isStable)
            {
                isStable        = true;
                stableStartTime = millis();
                Serial.println("[SCALE] Weight stable — waiting to confirm...");
            }

            // Confirm after stable hold time
            if (millis() - stableStartTime >= STABLE_HOLD_MS)
            {
                Serial.print("[SCALE] Stable confirmed: ");
                Serial.print(reportedGrams, 1);
                Serial.println(" g");

                Serial.print("[PERF] Stable confirmed: +");
                Serial.print(millis() - perfLoadDetectedTime);
                Serial.println("ms");

                uint32_t capturedAtEpoch =
                    (time(nullptr) > 8 * 3600 * 2) ? (uint32_t)time(nullptr) : 0;

                bool isRestack = !currentSessionMeasurementId.isEmpty();

                bool staged = isRestack
                    ? firebase.restagePendingMeasurement(reportedGrams, capturedAtEpoch, currentSessionMeasurementId)
                    : firebase.stagePendingMeasurement(reportedGrams, capturedAtEpoch);

                if (staged)
                {
                    capturedThisLoad        = true;
                    isStable                = false;
                    lastCapturedWeightGrams = reportedGrams;

                    String weightLine     = String(displayGrams(displayWeightGrams)) + " g";
                    String measurementId  = firebase.getPendingMeasurementId(); // captured now - syncPendingMeasurement() below clears this on success
                    currentSessionMeasurementId = measurementId; // first capture: assigns it fresh. restack: already equal, no-op.

                    if (isRestack)
                    {
                        Serial.print("[SCALE] Restacked - new total: ");
                        Serial.print(reportedGrams, 1);
                        Serial.println(" g");
                    }

                    bool willAttemptUpload = network.isConnected() && firebase.isReady();
                    if (willAttemptUpload) { showIfChanged("Saving...", weightLine); }

                    unsigned long uploadStart = millis();
                    bool wasUploaded = willAttemptUpload && firebase.syncPendingMeasurement();
                    if (willAttemptUpload)
                    {
                        Serial.print("[PERF] Firebase upload: ");
                        Serial.print(millis() - uploadStart);
                        Serial.println("ms");
                    }

                    if (wasUploaded)
                    {
                        Serial.print("[SCALE] Firebase measurement saved: ");
                        Serial.println(measurementId);
                        showIfChanged("SAVED", weightLine);
                    }
                    else
                    {
                        Serial.print("[SCALE] Measurement captured and pending sync: ");
                        Serial.print(reportedGrams, 1);
                        Serial.print(" g | id: ");
                        Serial.println(measurementId);
                        showIfChanged("PENDING", weightLine);
                    }
                    delay(1500);
                }
                else
                {
                    Serial.println(isRestack
                        ? "[SCALE] ERROR: Unable to persist restacked measurement locally."
                        : "[SCALE] ERROR: Unable to persist measurement locally.");
                    showIfChanged("Save failed!", "Retrying...");
                    delay(1000);
                }
            }
        }
        else
        {
            // Weight is fluctuating — reset stability timer
            isStable        = false;
            stableStartTime = 0;
        }
    }
}
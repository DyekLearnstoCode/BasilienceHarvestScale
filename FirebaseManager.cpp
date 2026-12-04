#include "FirebaseManager.h"

#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <LittleFS.h>
#include <time.h>

namespace
{

const char* BOOTSTRAP_ENDPOINT_URL =
    "https://asia-southeast1-basilience-database.cloudfunctions.net/deviceAuthBootstrap";

const char BOOTSTRAP_CA_CERT[] PROGMEM = R"CERT(
-----BEGIN CERTIFICATE-----
MIIFVzCCAz+gAwIBAgINAgPlk28xsBNJiGuiFzANBgkqhkiG9w0BAQwFADBHMQsw
CQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZpY2VzIExMQzEU
MBIGA1UEAxMLR1RTIFJvb3QgUjEwHhcNMTYwNjIyMDAwMDAwWhcNMzYwNjIyMDAw
MDAwWjBHMQswCQYDVQQGEwJVUzEiMCAGA1UEChMZR29vZ2xlIFRydXN0IFNlcnZp
Y2VzIExMQzEUMBIGA1UEAxMLR1RTIFJvb3QgUjEwggIiMA0GCSqGSIb3DQEBAQUA
A4ICDwAwggIKAoICAQC2EQKLHuOhd5s73L+UPreVp0A8of2C+X0yBoJx9vaMf/vo
27xqLpeXo4xL+Sv2sfnOhB2x+cWX3u+58qPpvBKJXqeqUqv4IyfLpLGcY9vXmX7w
Cl7raKb0xlpHDU0QM+NOsROjyBhsS+z8CZDfnWQpJSMHobTSPS5g4M/SCYe7zUjw
TcLCeoiKu7rPWRnWr4+wB7CeMfGCwcDfLqZtbBkOtdh+JhpFAz2weaSUKK0Pfybl
qAj+lug8aJRT7oM6iCsVlgmy4HqMLnXWnOunVmSPlk9orj2XwoSPwLxAwAtcvfaH
szVsrBhQf4TgTM2S0yDpM7xSma8ytSmzJSq0SPly4cpk9+aCEI3oncKKiPo4Zor8
Y/kB+Xj9e1x3+naH+uzfsQ55lVe0vSbv1gHR6xYKu44LtcXFilWr06zqkUspzBmk
MiVOKvFlRNACzqrOSbTqn3yDsEB750Orp2yjj32JgfpMpf/VjsPOS+C12LOORc92
wO1AK/1TD7Cn1TsNsYqiA94xrcx36m97PtbfkSIS5r762DL8EGMUUXLeXdYWk70p
aDPvOmbsB4om3xPXV2V4J95eSRQAogB/mqghtqmxlbCluQ0WEdrHbEg8QOB+DVrN
VjzRlwW5y0vtOUucxD/SVRNuJLDWcfr0wbrM7Rv1/oFB2ACYPTrIrnqYNxgFlQID
AQABo0IwQDAOBgNVHQ8BAf8EBAMCAYYwDwYDVR0TAQH/BAUwAwEB/zAdBgNVHQ4E
FgQU5K8rJnEaK0gnhS9SZizv8IkTcT4wDQYJKoZIhvcNAQEMBQADggIBAJ+qQibb
C5u+/x6Wki4+omVKapi6Ist9wTrYggoGxval3sBOh2Z5ofmmWJyq+bXmYOfg6LEe
QkEzCzc9zolwFcq1JKjPa7XSQCGYzyI0zzvFIoTgxQ6KfF2I5DUkzps+GlQebtuy
h6f88/qBVRRiClmpIgUxPoLW7ttXNLwzldMXG+gnoot7TiYaelpkttGsN/H9oPM4
7HLwEXWdyzRSjeZ2axfG34arJ45JK3VmgRAhpuo+9K4l/3wV3s6MJT/KYnAK9y8J
ZgfIPxz88NtFMN9iiMG1D53Dn0reWVlHxYciNuaCp+0KueIHoI17eko8cdLiA6Ef
MgfdG+RCzgwARWGAtQsgWSl4vflVy2PFPEz0tv/bal8xa5meLMFrUKTX5hgUvYU/
Z6tGn6D/Qqc6f1zLXbBwHSs09dR2CQzreExZBfMzQsNhFRAbd03OIozUhfJFfbdT
6u9AWpQKXCBfTkBdYiJ23//OYb2MI3jSNwLgjt7RETeJ9r/tSQdirpLsQBqvFAnZ
0E6yove+7u7Y/9waLd64NnHi/Hm3lCXRSHNboTXns5lndcEZOitHTtNCjv0xyBZm
2tIMPNuzjsmhDYAPexZ3FL//2wmUspO8IFgV6dtxQ/PeEMMA3KgqlbbC1j+Qa3bb
bP6MvPJwNQzcmRk13NfIRmPVNnGuV/u3gm3c
-----END CERTIFICATE-----
)CERT";

const char* SECRET_FILE    = "/device_secret.txt";
const char* REFRESH_FILE   = "/refresh_token.txt";
const char* DEVICE_ID_FILE = "/device_id.txt";

const char* MEASUREMENT_SEQUENCE_FILE = "/measurement_seq.txt";

const char* PENDING_GRAMS_FILE          = "/pending_grams.txt";
const char* PENDING_CAPTURED_EPOCH_FILE = "/pending_captured_epoch.txt";
const char* PENDING_UPTIME_FILE         = "/pending_uptime_ms.txt";
const char* PENDING_MEASUREMENT_ID_FILE = "/pending_measurement_id.txt";

const char* LEGACY_QUEUE_FILE_PREFIX = "q_";

String readTextFile(const char* path)
{
    if (!LittleFS.exists(path)) { return ""; }

    File f = LittleFS.open(path, "r");
    if (!f) { return ""; }

    String value = f.readString();
    f.close();
    value.trim();
    return value;
}

bool writeTextFile(const char* path, const String& value)
{
    String tmpPath = String(path) + ".tmp";

    File f = LittleFS.open(tmpPath, "w");
    if (!f)
    {
        Serial.println("[SECURITY] Unable to open temp file for write");
        return false;
    }

    size_t written = f.print(value);
    f.flush();
    f.close();

    if (written != (size_t)value.length())
    {
        Serial.println("[SECURITY] Temp file write incomplete");
        LittleFS.remove(tmpPath);
        return false;
    }

    if (LittleFS.rename(tmpPath, path)) { return true; }

    LittleFS.remove(path);
    if (LittleFS.rename(tmpPath, path)) { return true; }

    Serial.println("[SECURITY] Unable to finalize file replace (rename failed)");
    return false;
}

} // namespace

// ============================================================
// CONSTRUCTOR
// ============================================================

FirebaseManager::FirebaseManager(
    const char* apiKey,
    const char* databaseURL,
    const char* bootstrapDeviceSecret
)
    : _apiKey(apiKey),
      _databaseURL(databaseURL),
      _bootstrapDeviceSecret(bootstrapDeviceSecret),
      _ready(false),
      _readingCount(0),
      _localStorageReady(false),
      _hasPendingMeasurement(false),
      _pendingGrams(0.0f),
      _pendingCapturedAtEpoch(0),
      _pendingUptimeMs(0),
      _pendingMeasurementId(""),
      _pendingCapturedThisBoot(false)
{
}

String FirebaseManager::deviceRoot() const
{
    return "/devices/" + _deviceId + "/harvestScale";
}

// ============================================================
// INITIALIZATION
// ============================================================

bool FirebaseManager::begin()
{
    Serial.println();
    Serial.println("====================================");
    Serial.println(" FIREBASE INIT");
    Serial.println("====================================");

    beginLocalStorage();

    _config.api_key      = _apiKey;
    _config.database_url = _databaseURL;

    _fbData.setBSSLBufferSize(2048, 512);

    loadDeviceId();

    Serial.print("[FB] Connecting");

    Serial.println();
    Serial.println("[FB] Syncing time via NTP (required for TLS certificate validation)...");
    configTime(0, 0, "pool.ntp.org", "time.google.com");

    unsigned long ntpStartedAt = millis();
    while (time(nullptr) < 8 * 3600 * 2 && millis() - ntpStartedAt < 15000UL)
    {
        delay(200);
        yield();
    }

    if (time(nullptr) < 8 * 3600 * 2)
    {
        Serial.println("[FB] WARNING: NTP sync did not complete within 15s - certificate validation will likely fail");
    }
    else
    {
        Serial.print("[FB] Time synced: ");
        Serial.println((unsigned long)time(nullptr));
    }

    bool authenticated = trySecureAuthentication();

    if (!authenticated || _deviceId.length() == 0)
    {
        Serial.println();
        Serial.println("[FB] ERROR: Secure device authentication failed or device identity unavailable.");
        Serial.println("[FB] Check the device secret and bootstrap endpoint.");
        _ready = false;
        return false;
    }

    Firebase.reconnectWiFi(true);

    _ready = true;

    Serial.println();
    Serial.println("[FB] Firebase connected!");
    Serial.print("[FB] Database: ");
    Serial.println(_databaseURL);
    Serial.print("[FB] Device identity: ");
    Serial.println(_deviceId);
    Serial.println("====================================");

    return true;
}

bool FirebaseManager::isReady() const
{
    return _ready && Firebase.ready();
}

// ============================================================
// SECURE DEVICE AUTH
// ============================================================

bool FirebaseManager::trySecureAuthentication()
{
    String secret;
    String refreshToken;
    loadDeviceAuthCredentials(secret, refreshToken);

    if (refreshToken.length() > 0)
    {
        Serial.println();
        Serial.println("[SECURITY] Stored refresh token found");
        if (restoreFromRefreshToken(refreshToken))
        {
            if (_deviceId.length() > 0)
            {
                Serial.println("[SECURITY] Refresh-token authentication succeeded");
                return true;
            }
            Serial.println("[SECURITY] Refresh-token authentication succeeded but device identity is missing/corrupt - falling back to bootstrap to recover it");
        }
        else
        {
            Serial.println("[SECURITY] Refresh-token authentication failed");
        }
    }

    if (secret.length() > 0)
    {
        Serial.println("[SECURITY] Attempting bootstrap with device secret");
        if (bootstrapSecureAuth(secret))
        {
            return true;
        }
        Serial.println("[FB] Bootstrap failed");
    }
    else
    {
        Serial.println("[FB] ERROR: No device secret provisioned - cannot bootstrap identity");
    }

    return false;
}

bool FirebaseManager::restoreFromRefreshToken(const String& refreshToken)
{
    Firebase.setCustomToken(&_config, refreshToken);
    Firebase.begin(&_config, &_auth);

    unsigned long startedAt = millis();
    while (!Firebase.ready() && millis() - startedAt < 10000UL)
    {
        delay(100);
        yield();
    }

    if (!Firebase.ready()) { return false; }

    const char* rotatedRefreshToken = Firebase.getRefreshToken();
    if (rotatedRefreshToken != nullptr && strlen(rotatedRefreshToken) > 0
        && refreshToken != rotatedRefreshToken)
    {
        saveRefreshToken(String(rotatedRefreshToken));
        Serial.println("[SECURITY] Refresh token persisted");
    }

    return true;
}

bool FirebaseManager::bootstrapSecureAuth(const String& secret)
{
    String mac = WiFi.macAddress(); // "AA:BB:CC:DD:EE:FF" - matches the
                                     // colon-separated wire format the
                                     // Cloud Function normalizes.

    Serial.print("[SECURITY] Station MAC (bootstrap identity): ");
    Serial.println(mac);

    const uint8_t MAX_CONNECT_ATTEMPTS = 3;
    int httpCode = 0;
    String response;

    for (uint8_t attempt = 1; attempt <= MAX_CONNECT_ATTEMPTS; attempt++)
    {
        BearSSL::WiFiClientSecure secureClient;
        secureClient.setBufferSizes(1024, 512);
        BearSSL::X509List caCert(BOOTSTRAP_CA_CERT);
        secureClient.setTrustAnchors(&caCert);

        HTTPClient http;
        http.setTimeout(15000);
        if (!http.begin(secureClient, BOOTSTRAP_ENDPOINT_URL))
        {
            Serial.println("[FIREBASE-AUTH] Unable to open bootstrap connection");
            httpCode = 0;
        }
        else
        {
            http.addHeader("Content-Type", "application/json");

            FirebaseJson payload;
            payload.set("mac", mac);
            payload.set("deviceSecret", secret);
            String body;
            payload.toString(body);

            Serial.print("[SECURITY] Requesting device bootstrap token (attempt ");
            Serial.print(attempt);
            Serial.print("/");
            Serial.print(MAX_CONNECT_ATTEMPTS);
            Serial.println(")");
            httpCode = http.POST(body);
            body = "";
            payload.clear();

            if (httpCode > 0) { response = http.getString(); }
            http.end();
        }

        if (httpCode > 0) { break; } // a real server response - stop retrying regardless of what it says

        if (attempt < MAX_CONNECT_ATTEMPTS)
        {
            Serial.print("[FIREBASE-AUTH] Connection-level failure (code ");
            Serial.print(httpCode);
            Serial.println("), retrying...");
            delay(1500);
        }
    }

    if (httpCode <= 0)
    {
        Serial.print("[FIREBASE-AUTH] Bootstrap connection failed after ");
        Serial.print(MAX_CONNECT_ATTEMPTS);
        Serial.print(" attempts, last code ");
        Serial.println(httpCode);
        return false;
    }

    if (httpCode != 200)
    {
        Serial.print("[FIREBASE-AUTH] Bootstrap rejected, HTTP ");
        Serial.println(httpCode);
        return false;
    }

    FirebaseJson responseJson;
    responseJson.setJsonData(response);
    FirebaseJsonData field;

    String customToken;
    if (responseJson.get(field, "customToken")) { customToken = field.stringValue; }

    String resolvedDeviceId;
    if (responseJson.get(field, "deviceId")) { resolvedDeviceId = field.stringValue; }

    response = "";

    if (customToken.isEmpty())
    {
        Serial.println("[FIREBASE-AUTH] Bootstrap response missing token");
        return false;
    }
    Serial.println("[SECURITY] Bootstrap succeeded");

    if (!resolvedDeviceId.isEmpty() && resolvedDeviceId != _deviceId)
    {
        saveDeviceId(resolvedDeviceId);
    }

    Firebase.setCustomToken(&_config, customToken);
    customToken = "";
    Firebase.begin(&_config, &_auth);

    unsigned long startedAt = millis();
    while (!Firebase.ready() && millis() - startedAt < 10000UL)
    {
        delay(100);
        yield();
    }

    if (!Firebase.ready())
    {
        Serial.println("[FIREBASE-AUTH] Sign-in with minted token did not complete");
        return false;
    }
    Serial.println("[SECURITY] Firebase custom-token authentication succeeded");

    const char* newRefreshToken = Firebase.getRefreshToken();
    if (newRefreshToken != nullptr && strlen(newRefreshToken) > 0)
    {
        saveRefreshToken(String(newRefreshToken));
        Serial.println("[SECURITY] Refresh token persisted");
    }

    return true;
}

// ============================================================
// PERSISTENCE (LittleFS)
// ============================================================

void FirebaseManager::loadDeviceAuthCredentials(String& outSecret, String& outRefreshToken)
{
    outSecret = readTextFile(SECRET_FILE);
    outRefreshToken = readTextFile(REFRESH_FILE);

    if (outSecret.isEmpty() && _bootstrapDeviceSecret != nullptr && strlen(_bootstrapDeviceSecret) > 0)
    {
        outSecret = _bootstrapDeviceSecret;
        writeTextFile(SECRET_FILE, outSecret);
        Serial.println("[SECURITY] Device secret seeded from firmware constant and persisted to flash");
    }
}

void FirebaseManager::saveRefreshToken(const String& token)
{
    writeTextFile(REFRESH_FILE, token);
}

void FirebaseManager::loadDeviceId()
{
    _deviceId = readTextFile(DEVICE_ID_FILE);
}

void FirebaseManager::saveDeviceId(const String& id)
{
    writeTextFile(DEVICE_ID_FILE, id);
    _deviceId = id;
}

bool FirebaseManager::beginLocalStorage()
{
    if (_localStorageReady) { return true; }

    if (!LittleFS.begin())
    {
        Serial.println("[SECURITY] LittleFS mount failed - device identity and pending measurements cannot persist");
        return false;
    }

    _localStorageReady = true;

    clearLegacyQueueData();
    loadPendingMeasurementFromDisk();

    return true;
}

void FirebaseManager::clearLegacyQueueData()
{
    constexpr uint8_t MAX_LEGACY_QUEUE_FILES = 32;
    String toRemove[MAX_LEGACY_QUEUE_FILES];
    uint8_t toRemoveCount = 0;

    Dir dir = LittleFS.openDir("/");
    while (dir.next() && toRemoveCount < MAX_LEGACY_QUEUE_FILES)
    {
        String name = dir.fileName();
        if (name.startsWith("/")) { name = name.substring(1); }
        if (name.startsWith(LEGACY_QUEUE_FILE_PREFIX))
        {
            toRemove[toRemoveCount++] = "/" + name;
        }
    }

    for (uint8_t i = 0; i < toRemoveCount; i++)
    {
        LittleFS.remove(toRemove[i]);
    }

    if (toRemoveCount > 0)
    {
        Serial.println("[SCALE] Legacy offline-queue files cleared.");
    }
}

void FirebaseManager::loadPendingMeasurementFromDisk()
{
    String gramsStr    = readTextFile(PENDING_GRAMS_FILE);
    String capturedStr = readTextFile(PENDING_CAPTURED_EPOCH_FILE);
    String uptimeStr   = readTextFile(PENDING_UPTIME_FILE);
    String idStr       = readTextFile(PENDING_MEASUREMENT_ID_FILE);

    if (gramsStr.isEmpty())
    {
        _hasPendingMeasurement = false;
        return;
    }

    _pendingGrams           = gramsStr.toFloat();
    _pendingCapturedAtEpoch = (uint32_t)capturedStr.toInt();
    _pendingUptimeMs        = (uint32_t)uptimeStr.toInt();
    _pendingMeasurementId   = idStr;
    _hasPendingMeasurement  = _pendingGrams > 0.0f && _pendingMeasurementId.length() > 0;

    _pendingCapturedThisBoot = false;

    if (_hasPendingMeasurement)
    {
        Serial.print("[FB] Pending measurement recovered from flash: ");
        Serial.print(_pendingGrams, 1);
        Serial.print(" g | id: ");
        Serial.println(_pendingMeasurementId);
    }
    else if (!gramsStr.isEmpty())
    {
        Serial.println("[FB] WARNING: Discarding unusable pending-measurement record on disk.");
        clearPendingMeasurementFile();
    }
}

void FirebaseManager::clearPendingMeasurementFile()
{
    if (_localStorageReady)
    {
        LittleFS.remove(PENDING_GRAMS_FILE);
        LittleFS.remove(PENDING_CAPTURED_EPOCH_FILE);
        LittleFS.remove(PENDING_UPTIME_FILE);
        LittleFS.remove(PENDING_MEASUREMENT_ID_FILE);
    }
    _hasPendingMeasurement   = false;
    _pendingGrams            = 0.0f;
    _pendingCapturedAtEpoch  = 0;
    _pendingUptimeMs         = 0;
    _pendingMeasurementId    = "";
    _pendingCapturedThisBoot = false;
}

bool FirebaseManager::generateMeasurementId(String& outId)
{
    if (!_localStorageReady && !beginLocalStorage()) { return false; }

    uint32_t sequence = (uint32_t)readTextFile(MEASUREMENT_SEQUENCE_FILE).toInt();
    sequence++;

    if (!writeTextFile(MEASUREMENT_SEQUENCE_FILE, String(sequence)))
    {
        return false;
    }

    outId = "HS_" + String(ESP.getChipId(), HEX) + "_" + String(sequence);
    return true;
}

bool FirebaseManager::updateLiveWeight(float grams)
{
    if (!isReady()) { return false; }

    uint32_t nowEpoch = (time(nullptr) > 8 * 3600 * 2) ? (uint32_t)time(nullptr) : 0;

    FirebaseJson json;
    json.set("liveWeight", grams);
    json.set("lastSeen",   (double)nowEpoch);

    if (Firebase.RTDB.updateNode(&_fbData, deviceRoot(), &json))
    {
        return true;
    }
    else
    {
        Serial.print("[FB] LiveWeight error: ");
        Serial.println(_fbData.errorReason());
        return false;
    }
}

bool FirebaseManager::stagePendingMeasurement(float grams, uint32_t capturedAtEpochSec)
{
    if (!(grams > 0.0f) || isnan(grams) || isinf(grams)) { return false; }

    if (_hasPendingMeasurement) { return false; }

    if (!_localStorageReady && !beginLocalStorage()) { return false; }

    String measurementId;
    if (!generateMeasurementId(measurementId)) { return false; }

    bool persisted =
        writeTextFile(PENDING_GRAMS_FILE, String(grams, 4)) &&
        writeTextFile(PENDING_CAPTURED_EPOCH_FILE, String(capturedAtEpochSec)) &&
        writeTextFile(PENDING_UPTIME_FILE, String((unsigned long)millis())) &&
        writeTextFile(PENDING_MEASUREMENT_ID_FILE, measurementId);

    if (!persisted)
    {
        clearPendingMeasurementFile();
        return false;
    }

    _hasPendingMeasurement   = true;
    _pendingGrams            = grams;
    _pendingCapturedAtEpoch  = capturedAtEpochSec;
    _pendingUptimeMs         = (uint32_t)millis();
    _pendingMeasurementId    = measurementId;
    _pendingCapturedThisBoot = true;
    return true;
}

bool FirebaseManager::restagePendingMeasurement(float grams, uint32_t capturedAtEpochSec, const String& measurementId)
{
    if (!(grams > 0.0f) || isnan(grams) || isinf(grams)) { return false; }
    if (measurementId.isEmpty()) { return false; }

    if (_hasPendingMeasurement && _pendingMeasurementId != measurementId)
    {
        Serial.println("[FB] ERROR: restagePendingMeasurement id mismatch - refusing.");
        return false;
    }

    if (!_localStorageReady && !beginLocalStorage()) { return false; }

    bool persisted =
        writeTextFile(PENDING_GRAMS_FILE, String(grams, 4)) &&
        writeTextFile(PENDING_CAPTURED_EPOCH_FILE, String(capturedAtEpochSec)) &&
        writeTextFile(PENDING_UPTIME_FILE, String((unsigned long)millis())) &&
        writeTextFile(PENDING_MEASUREMENT_ID_FILE, measurementId);

    if (!persisted)
    {
        clearPendingMeasurementFile();
        return false;
    }

    _hasPendingMeasurement   = true;
    _pendingGrams            = grams;
    _pendingCapturedAtEpoch  = capturedAtEpochSec;
    _pendingUptimeMs         = (uint32_t)millis();
    _pendingMeasurementId    = measurementId;
    _pendingCapturedThisBoot = true;
    return true;
}

bool FirebaseManager::hasPendingMeasurement() const
{
    return _hasPendingMeasurement;
}

float FirebaseManager::getPendingGrams() const
{
    return _hasPendingMeasurement ? _pendingGrams : 0.0f;
}

String FirebaseManager::getPendingMeasurementId() const
{
    return _hasPendingMeasurement ? _pendingMeasurementId : String("");
}

bool FirebaseManager::syncPendingMeasurement()
{
    if (!_hasPendingMeasurement) { return false; }
    if (_pendingMeasurementId.isEmpty()) { return false; } // see loadPendingMeasurementFromDisk()'s discard-if-unusable path
    if (!isReady()) { return false; }

    uint32_t syncedAtEpoch = (time(nullptr) > 8 * 3600 * 2) ? (uint32_t)time(nullptr) : 0;

    uint32_t capturedAtToSend = _pendingCapturedAtEpoch;

    if (capturedAtToSend == 0 && _pendingCapturedThisBoot && syncedAtEpoch != 0)
    {
        uint32_t elapsedMs  = (uint32_t)millis() - _pendingUptimeMs; // unsigned subtraction - correct even across one millis() rollover
        uint32_t elapsedSec = elapsedMs / 1000;

        if (elapsedSec <= syncedAtEpoch) // sanity guard against an underflowed/bogus result
        {
            capturedAtToSend = syncedAtEpoch - elapsedSec;
            Serial.print("[FB] Reconstructed capturedAt from same-boot uptime: ");
            Serial.println(capturedAtToSend);
        }
    }

    FirebaseJson json;
    json.set("grams",         _pendingGrams);
    json.set("kg",             _pendingGrams / 1000.0f);
    json.set("capturedAt",    (double)capturedAtToSend);
    json.set("syncedAt",      (double)syncedAtEpoch);
    json.set("uptimeMs",      (double)_pendingUptimeMs);
    json.set("measurementId",  _pendingMeasurementId);

    String path = deviceRoot() + "/harvests/" + _pendingMeasurementId;

    if (!Firebase.RTDB.setJSON(&_fbData, path, &json))
    {
        Serial.print("[FB] Pending measurement sync failed: ");
        Serial.println(_fbData.errorReason());
        return false; // pending record stays on disk (same measurementId) - retried next call
    }

    _readingCount++;

    Serial.print("[FB] Pending measurement synced: ");
    Serial.print(_pendingGrams, 1);
    Serial.print(" g | id: ");
    Serial.println(_pendingMeasurementId);

    // Clear ONLY now that RTDB has confirmed the write - never before.
    clearPendingMeasurementFile();
    return true;
}

bool FirebaseManager::discardPendingMeasurement()
{
    if (!_hasPendingMeasurement) { return false; }

    Serial.print("[FB] WARNING: Pending measurement discarded by user request: ");
    Serial.print(_pendingGrams, 1);
    Serial.print(" g | id: ");
    Serial.println(_pendingMeasurementId);

    clearPendingMeasurementFile();
    return true;
}

// ============================================================
// STATS
// ============================================================

int FirebaseManager::getTotalReadings()
{
    return (int)_readingCount;
}

// ============================================================
// NON-BLOCKING RECONNECT — see the .h's class comment for why this
// deliberately does not attempt a fresh HTTPS bootstrap.
// ============================================================

void FirebaseManager::startReconnect()
{
    if (_reconnectPhase != ReconnectPhase::Idle) { return; } // already in progress

    if (!_localStorageReady && !beginLocalStorage()) { return; }

    if (_deviceId.length() == 0) { loadDeviceId(); }

    String secret, refreshToken;
    loadDeviceAuthCredentials(secret, refreshToken);

    if (refreshToken.length() == 0)
    {
        if (!_loggedNoRefreshToken)
        {
            _loggedNoRefreshToken = true;
            Serial.println("[FIREBASE] No stored refresh token - reconnect needs a reboot to bootstrap a new identity.");
        }
        return;
    }

    _config.api_key      = _apiKey;
    _config.database_url = _databaseURL;
    _fbData.setBSSLBufferSize(2048, 512);

    Serial.println("[FIREBASE] Reconnect: syncing time via NTP...");
    configTime(0, 0, "pool.ntp.org", "time.google.com");

    _reconnectPhase          = ReconnectPhase::WaitingNtp;
    _reconnectPhaseStartedAt = millis();
}

void FirebaseManager::pollReconnect()
{
    if (_reconnectPhase == ReconnectPhase::Idle) { return; }

    if (_reconnectPhase == ReconnectPhase::WaitingNtp)
    {
        // Same NTP-sync sanity check used elsewhere in this file - no
        // delay() here, just a single non-blocking check per call.
        if (time(nullptr) > 8 * 3600 * 2)
        {
            Serial.println("[FIREBASE] Reconnect: time synced, starting auth...");

            String secret, refreshToken;
            loadDeviceAuthCredentials(secret, refreshToken);

            Firebase.setCustomToken(&_config, refreshToken);
            Firebase.begin(&_config, &_auth);

            _reconnectPhase          = ReconnectPhase::WaitingAuth;
            _reconnectPhaseStartedAt = millis();
            return;
        }

        if (millis() - _reconnectPhaseStartedAt >= RECONNECT_NTP_TIMEOUT_MS)
        {
            Serial.println("[FIREBASE] Reconnect: NTP sync timed out - will retry later.");
            _reconnectPhase = ReconnectPhase::Idle;
        }
        return;
    }

    if (_reconnectPhase == ReconnectPhase::WaitingAuth)
    {
        if (Firebase.ready())
        {
            // Two independent files - see begin()'s matching guard.
            if (_deviceId.length() == 0) { loadDeviceId(); }

            if (_deviceId.length() == 0)
            {
                Serial.println("[FIREBASE] Reconnect: authenticated but device identity missing - not marking ready.");
                _reconnectPhase = ReconnectPhase::Idle;
                return;
            }

            const char* rotatedRefreshToken = Firebase.getRefreshToken();
            if (rotatedRefreshToken != nullptr && strlen(rotatedRefreshToken) > 0)
            {
                saveRefreshToken(String(rotatedRefreshToken));
            }

            Firebase.reconnectWiFi(true);
            _ready = true;

            Serial.println("[FIREBASE] Reconnect: authentication restored.");
            _reconnectPhase = ReconnectPhase::Idle;
            return;
        }

        if (millis() - _reconnectPhaseStartedAt >= RECONNECT_AUTH_TIMEOUT_MS)
        {
            Serial.println("[FIREBASE] Reconnect: authentication timed out - will retry later.");
            _reconnectPhase = ReconnectPhase::Idle;
        }
        return;
    }
}

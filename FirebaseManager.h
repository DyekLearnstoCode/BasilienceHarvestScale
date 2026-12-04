#ifndef FIREBASE_MANAGER_H
#define FIREBASE_MANAGER_H

#include <Arduino.h>
#include <Firebase_ESP_Client.h>

class FirebaseManager
{
public:

    FirebaseManager(
        const char* apiKey,
        const char* databaseURL,
        const char* bootstrapDeviceSecret
    );

    // --------------------------------------------------------
    // INITIALIZATION
    // --------------------------------------------------------

    // Call once in setup() AFTER WiFi is connected.
    bool begin();

    bool isReady() const;

    bool beginLocalStorage();

    // --------------------------------------------------------
    // LIVE WEIGHT  (call every loop)
    // --------------------------------------------------------

    bool updateLiveWeight(float grams);

    bool stagePendingMeasurement(float grams, uint32_t capturedAtEpochSec);

    bool restagePendingMeasurement(float grams, uint32_t capturedAtEpochSec, const String& measurementId);

    bool hasPendingMeasurement() const;

    float  getPendingGrams() const;
    String getPendingMeasurementId() const;

    bool syncPendingMeasurement();

    bool discardPendingMeasurement();

    void startReconnect();

    void pollReconnect();

    // --------------------------------------------------------
    // STATS
    // --------------------------------------------------------

    // Get total number of readings stored (optional).
    int getTotalReadings();

private:

    enum class ReconnectPhase : uint8_t
    {
        Idle,
        WaitingNtp,
        WaitingAuth
    };

    ReconnectPhase _reconnectPhase          = ReconnectPhase::Idle;
    unsigned long  _reconnectPhaseStartedAt = 0;
    bool           _loggedNoRefreshToken    = false;

    static const unsigned long RECONNECT_NTP_TIMEOUT_MS  = 15000;
    static const unsigned long RECONNECT_AUTH_TIMEOUT_MS = 10000;

    const char* _apiKey;
    const char* _databaseURL;
    const char* _bootstrapDeviceSecret;

    FirebaseData   _fbData;
    FirebaseAuth   _auth;
    FirebaseConfig _config;

    bool     _ready;
    uint32_t _readingCount;
    String   _deviceId;

    bool _localStorageReady;

    bool     _hasPendingMeasurement;
    float    _pendingGrams;
    uint32_t _pendingCapturedAtEpoch;
    uint32_t _pendingUptimeMs;
    String   _pendingMeasurementId;

    bool _pendingCapturedThisBoot;

    void loadPendingMeasurementFromDisk();
    void clearPendingMeasurementFile();

    void clearLegacyQueueData();

    bool generateMeasurementId(String& outId);

    String deviceRoot() const;

    //==================================================
    // Secure Device Auth (bootstrap + refresh-token identity)
    //==================================================

    bool trySecureAuthentication();

    bool restoreFromRefreshToken(const String& refreshToken);

    bool bootstrapSecureAuth(const String& secret);

    void loadDeviceAuthCredentials(String& outSecret, String& outRefreshToken);
    void saveRefreshToken(const String& token);
    void loadDeviceId();
    void saveDeviceId(const String& id);
};

#endif // FIREBASE_MANAGER_H

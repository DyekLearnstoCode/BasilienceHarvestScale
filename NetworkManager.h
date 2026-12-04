#ifndef NETWORK_MANAGER_H
#define NETWORK_MANAGER_H

#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <DNSServer.h>
#include <functional>

class NetworkManager
{
public:

    NetworkManager();

    bool connect(void (*onProvisioningStart)() = nullptr);

    void update();

    bool isProvisioning() const;

    void setPendingMeasurementProvider(
        std::function<bool()>   hasPending,
        std::function<float()>  getGrams,
        std::function<String()> getMeasurementId,
        std::function<bool()>   discard
    );

    void disconnect();

    bool isConnected() const;

    String getIPAddress() const;
    int    getSignalStrength() const;

private:

    bool attemptConnection();

    void pollReconnect();

    void startProvisioningPortal();
    void setupAPServer();

    String pageShell(const String& bodyHtml) const;
    String buildSetupFormHtml() const;
    String buildSetupSuccessHtml() const;
    String buildSetupFailureHtml() const;
    String buildPendingViewHtml() const;
    String buildPendingDiscardedHtml() const;

    bool loadCredentials(String& ssid, String& password);
    bool saveCredentials(const String& ssid, const String& password);

    std::function<bool()>   _hasPendingMeasurement;
    std::function<float()>  _getPendingGrams;
    std::function<String()> _getPendingMeasurementId;
    std::function<bool()>   _discardPendingMeasurement;

    String _ssid;
    String _password;

    ESP8266WebServer _server{80};
    DNSServer        _dnsServer;
    bool             _provisioning = false;

    static const uint8_t  MAX_RETRIES           = 20;
    static const uint16_t RETRY_DELAY_MS        = 500;

    static const uint32_t RECONNECT_RETRY_INTERVAL_MS = 5000;

    static const uint32_t RECONNECT_TIMEOUT_BEFORE_PORTAL_MS = 30000;

    unsigned long _lastReconnectAttempt = 0;

    unsigned long _disconnectedSince = 0;
};

#endif // NETWORK_MANAGER_H

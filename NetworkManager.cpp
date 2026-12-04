#include "NetworkManager.h"

#include <LittleFS.h>
#include "LogoAsset.h"

namespace
{

const char* WIFI_SSID_FILE     = "/wifi_ssid.txt";
const char* WIFI_PASSWORD_FILE = "/wifi_password.txt";

constexpr size_t MAX_SSID_LEN         = 32;
constexpr size_t MIN_WPA2_PASSWORD_LEN = 8;
constexpr size_t MAX_PASSWORD_LEN      = 63;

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
    File f = LittleFS.open(path, "w");
    if (!f) { return false; }
    f.print(value);
    f.close();
    return true;
}

} // namespace

NetworkManager::NetworkManager()
{
}

bool NetworkManager::loadCredentials(String& ssid, String& password)
{
    if (!LittleFS.begin()) { return false; }

    ssid = readTextFile(WIFI_SSID_FILE);
    password = readTextFile(WIFI_PASSWORD_FILE);

    // An empty password is valid for an open target network; an empty
    // SSID means no credentials have ever been saved.
    return !ssid.isEmpty();
}

bool NetworkManager::saveCredentials(const String& ssid, const String& password)
{
    if (!LittleFS.begin()) { return false; }

    if (!writeTextFile(WIFI_SSID_FILE, ssid)) { return false; }
    if (password.length() > 0 && !writeTextFile(WIFI_PASSWORD_FILE, password)) { return false; }
    if (password.length() == 0) { writeTextFile(WIFI_PASSWORD_FILE, ""); }

    return true;
}

bool NetworkManager::connect(void (*onProvisioningStart)())
{
    if (!loadCredentials(_ssid, _password))
    {
        Serial.println("[WIFI] No saved credentials - starting setup portal (scale continues offline)");
        if (onProvisioningStart != nullptr) { onProvisioningStart(); }
        startProvisioningPortal();
        return false;
    }

    if (attemptConnection())
    {
        _disconnectedSince = 0;
        return true;
    }

    Serial.println("[WIFI] Connection unavailable — local weighing remains active.");
    _disconnectedSince = millis();
    return false;
}

void NetworkManager::update()
{
    if (_provisioning)
    {
        _dnsServer.processNextRequest();
        _server.handleClient();
        return;
    }

    pollReconnect();
}

bool NetworkManager::isProvisioning() const
{
    return _provisioning;
}

void NetworkManager::setPendingMeasurementProvider(
    std::function<bool()>   hasPending,
    std::function<float()>  getGrams,
    std::function<String()> getMeasurementId,
    std::function<bool()>   discard
)
{
    _hasPendingMeasurement     = hasPending;
    _getPendingGrams           = getGrams;
    _getPendingMeasurementId   = getMeasurementId;
    _discardPendingMeasurement = discard;
}

bool NetworkManager::attemptConnection()
{
    Serial.println();
    Serial.println("====================================");
    Serial.println(" WIFI CONNECTION");
    Serial.println("====================================");
    Serial.print("[WIFI] Connecting to: ");
    Serial.println(_ssid);

    WiFi.mode(WIFI_STA);
    WiFi.begin(_ssid.c_str(), _password.c_str());

    uint8_t retries = 0;

    while (WiFi.status() != WL_CONNECTED && retries < MAX_RETRIES)
    {
        delay(RETRY_DELAY_MS);
        ESP.wdtFeed();
        Serial.print(".");
        retries++;
        yield();
    }

    Serial.println();

    if (WiFi.status() != WL_CONNECTED)
    {
        Serial.println("[WIFI] ERROR: Failed to connect.");
        Serial.print("[WIFI] SSID tried: ");
        Serial.println(_ssid);
        return false;
    }

    Serial.println("[WIFI] Connected!");
    Serial.print("[WIFI] IP Address: ");
    Serial.println(WiFi.localIP());
    Serial.print("[WIFI] Signal: ");
    Serial.print(WiFi.RSSI());
    Serial.println(" dBm");
    Serial.println("====================================");

    return true;
}

void NetworkManager::disconnect()
{
    WiFi.disconnect();
    Serial.println("[WIFI] Disconnected.");
}

bool NetworkManager::isConnected() const
{
    return WiFi.status() == WL_CONNECTED;
}

void NetworkManager::pollReconnect()
{
    if (_ssid.isEmpty()) { return; } // never had credentials - connect() already routed this case to the portal directly

    if (isConnected())
    {
        if (_disconnectedSince != 0)
        {
            Serial.println("[WIFI] Connected.");
        }
        _disconnectedSince = 0;
        return;
    }

    unsigned long now = millis();

    if (_disconnectedSince == 0)
    {
        _disconnectedSince = now;
        Serial.println("[WIFI] Connection unavailable — local weighing remains active.");
    }

    if (now - _disconnectedSince >= RECONNECT_TIMEOUT_BEFORE_PORTAL_MS)
    {
        Serial.println("[WIFI] Starting Basilience-Scale-Setup.");
        startProvisioningPortal();
        return;
    }

    if (now - _lastReconnectAttempt < RECONNECT_RETRY_INTERVAL_MS) { return; }
    _lastReconnectAttempt = now;

    WiFi.mode(WIFI_STA);
    WiFi.begin(_ssid.c_str(), _password.c_str());
}

String NetworkManager::getIPAddress() const
{
    return WiFi.localIP().toString();
}

int NetworkManager::getSignalStrength() const
{
    return WiFi.RSSI();
}

void NetworkManager::startProvisioningPortal()
{
    Serial.println();
    Serial.println("====================================");
    Serial.println(" WIFI SETUP PORTAL");
    Serial.println("====================================");

    _disconnectedSince = 0; // no longer meaningful once we're in provisioning mode

    WiFi.mode(WIFI_AP);
    const IPAddress apIp(192, 168, 4, 1);
    const IPAddress gateway(192, 168, 4, 1);
    const IPAddress subnet(255, 255, 255, 0);
    WiFi.softAPConfig(apIp, gateway, subnet);

    if (!WiFi.softAP("Basilience-Scale-Setup"))
    {
        Serial.println("[AP] ERROR: Failed to start Basilience-Scale-Setup");
        return;
    }

    delay(500); // Wait for AP to initialize

    _dnsServer.start(53, "*", WiFi.softAPIP());
    setupAPServer();
    _server.begin();

    _provisioning = true;

    Serial.println("[AP] Connect to Wi-Fi network 'Basilience-Scale-Setup'");
    Serial.print("[AP] Then browse to: http://");
    Serial.println(WiFi.softAPIP());
    Serial.println("[AP] Waiting for setup submission (scale keeps weighing locally)...");
}

void NetworkManager::setupAPServer()
{
    _server.on("/setup", HTTP_POST, [this]() {
        Serial.println("[AP HTTP] POST /setup");

        if (!_server.hasArg("ssid") || _server.arg("ssid").isEmpty())
        {
            Serial.println("[AP HTTP] Invalid setup request");
            _server.send(400, "text/plain", "SSID cannot be empty");
            return;
        }

        String newSsid = _server.arg("ssid");
        String newPassword = _server.hasArg("password") ? _server.arg("password") : "";

        Serial.println("[WIFI] New credentials received.");

        if (newSsid.length() > MAX_SSID_LEN)
        {
            Serial.println("[AP HTTP] Rejected: SSID too long");
            _server.send(400, "text/plain", "SSID must be 32 characters or fewer");
            return;
        }

        if (newPassword.length() > 0 &&
            (newPassword.length() < MIN_WPA2_PASSWORD_LEN || newPassword.length() > MAX_PASSWORD_LEN))
        {
            Serial.println("[AP HTTP] Rejected: password out of range");
            _server.send(400, "text/plain", "Password must be 8-63 characters, or blank for an open network");
            return;
        }

        Serial.print("[AP HTTP] Verifying new network before saving: ");
        Serial.println(newSsid);

        WiFi.mode(WIFI_AP_STA);
        WiFi.begin(newSsid.c_str(), newPassword.c_str());

        uint8_t retries = 0;
        while (WiFi.status() != WL_CONNECTED && retries < MAX_RETRIES)
        {
            delay(RETRY_DELAY_MS);
            ESP.wdtFeed();
            retries++;
            yield();
        }

        if (WiFi.status() != WL_CONNECTED)
        {
            Serial.println("[AP HTTP] New network could not be verified - not saved, portal remains open");
            WiFi.mode(WIFI_AP); // drop the failed STA attempt, keep serving the portal as AP-only
            _server.send(200, "text/html", buildSetupFailureHtml());
            return;
        }

        Serial.println("[AP HTTP] New network verified");

        if (!saveCredentials(newSsid, newPassword))
        {
            Serial.println("[AP HTTP] Unable to persist verified credentials");
            WiFi.mode(WIFI_AP);
            _server.send(500, "text/plain", "Verified but unable to save credentials - try again");
            return;
        }

        Serial.println("[AP] Credentials verified and saved");
        _server.send(200, "text/html", buildSetupSuccessHtml());

        delay(1000);
        ESP.restart();
    });

    _server.on("/status", HTTP_GET, [this]() {
        _server.send(200, "application/json", "{\"status\":\"setup_mode\"}");
    });

    _server.on("/pending", HTTP_GET, [this]() {
        _server.send(200, "text/html", buildPendingViewHtml());
    });

    _server.on("/pending/discard", HTTP_POST, [this]() {
        Serial.println("[AP HTTP] POST /pending/discard");

        bool discarded = _discardPendingMeasurement ? _discardPendingMeasurement() : false;

        if (!discarded)
        {
            Serial.println("[AP HTTP] Nothing pending to discard");
        }

        _server.send(200, "text/html", buildPendingDiscardedHtml());
    });

    _server.on("/", HTTP_GET, [this]() {
        _server.send(200, "text/html", buildSetupFormHtml());
    });

    _server.onNotFound([this]() {
        _server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
        _server.send(302, "text/plain", "");
    });
}

String NetworkManager::pageShell(const String& bodyHtml) const
{
    return
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
        "<title>Basilience Scale Setup</title>"
        "<style>"
        "*{box-sizing:border-box}"
        "body{margin:0;min-height:100vh;display:flex;align-items:center;justify-content:center;"
        "background:#FFFAFA;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Helvetica,Arial,sans-serif;"
        "color:#0B3D33;padding:24px 16px}"
        ".card{width:100%;max-width:360px;background:#fff;border-radius:16px;"
        "box-shadow:0 4px 24px rgba(11,61,51,.12);padding:32px 28px;text-align:left}"
        ".badge{width:88px;height:88px;border-radius:50%;background:#ACE1AF;"
        "display:flex;align-items:center;justify-content:center;margin:0 auto 16px;overflow:hidden}"
        ".badge svg{width:60px;height:60px}"
        ".badge.badge--check{font-size:32px;font-weight:700;color:#116F59}"
        "h1{font-size:20px;margin:0 0 4px;text-align:center}"
        "p.sub{margin:0 0 24px;font-size:14px;color:#2E4F46;line-height:1.4;text-align:center}"
        "label{display:block;font-size:13px;font-weight:600;color:#2E4F46;margin-bottom:6px}"
        "input[type=text],input[type=password]{width:100%;padding:12px 14px;margin-bottom:18px;"
        "border:1px solid #D8E3E0;border-radius:10px;font-size:15px;color:#0B3D33;background:#FFFAFA}"
        "input[type=text]:focus,input[type=password]:focus{outline:none;border-color:#116F59}"
        "button{width:100%;padding:14px;border:none;border-radius:10px;background:#116F59;color:#fff;"
        "font-size:15px;font-weight:600}"
        "button:active{background:#0B3D33}"
        ".hint{margin-top:16px;font-size:12px;color:#2E4F46;text-align:center}"
        ".notice{background:#FFF6E0;border:1px solid #E8D9A8;border-radius:10px;"
        "padding:12px 14px;margin-bottom:18px;font-size:13px;color:#5C4A12;line-height:1.4}"
        ".notice a{color:#116F59;font-weight:600;text-decoration:none}"
        ".weight{font-size:36px;font-weight:700;text-align:center;margin:4px 0 4px;color:#0B3D33}"
        ".weight-id{font-size:12px;color:#2E4F46;text-align:center;margin-bottom:20px;word-break:break-all}"
        ".btn-danger{background:#B3261E}"
        ".btn-danger:active{background:#8C1D17}"
        ".btn-secondary{background:#fff;color:#116F59;border:1px solid #D8E3E0;margin-top:10px}"
        "</style></head><body><div class=\"card\">"
        + bodyHtml +
        "</div></body></html>";
}

String NetworkManager::buildSetupFormHtml() const
{
    String body =
        "<div class=\"badge\">" + String(FPSTR(LOGO_SVG)) + "</div>"
        "<h1>Harvest Scale Setup</h1>"
        "<p class=\"sub\">Enter the Wi-Fi network this scale should join.</p>";

    if (_hasPendingMeasurement && _hasPendingMeasurement())
    {
        body +=
            "<div class=\"notice\">A weighing is saved on this scale but hasn't reached "
            "the server yet. <a href=\"/pending\">View it</a></div>";
    }

    body +=
        "<form method=\"POST\" action=\"/setup\">"
        "<label for=\"ssid\">Network name (SSID)</label>"
        "<input id=\"ssid\" name=\"ssid\" type=\"text\" maxlength=\"32\" autocapitalize=\"off\" autocorrect=\"off\" required>"
        "<label for=\"password\">Password</label>"
        "<input id=\"password\" name=\"password\" type=\"password\" maxlength=\"63\">"
        "<button type=\"submit\">Connect</button>"
        "</form>"
        "<div class=\"hint\">The scale keeps weighing locally while you set this up.</div>";

    return pageShell(body);
}

String NetworkManager::buildSetupSuccessHtml() const
{
    String body =
        "<div class=\"badge badge--check\">&#10003;</div>"
        "<h1>Saved</h1>"
        "<p class=\"sub\">Restarting the scale so it can join your Wi-Fi network...</p>";

    return pageShell(body);
}

String NetworkManager::buildSetupFailureHtml() const
{
    String body =
        "<div class=\"badge badge--check\">&#33;</div>"
        "<h1>Couldn't Connect</h1>"
        "<p class=\"sub\">That network couldn't be reached. Double-check the name and password and try again "
        "- nothing was changed, and the scale is still weighing locally.</p>"
        "<a href=\"/\" style=\"display:block;text-align:center;color:#116F59;font-weight:600;text-decoration:none;margin-top:8px\">&larr; Try again</a>";

    return pageShell(body);
}

String NetworkManager::buildPendingViewHtml() const
{
    bool hasPending = _hasPendingMeasurement && _hasPendingMeasurement();

    if (!hasPending)
    {
        String body =
            "<h1>Nothing Pending</h1>"
            "<p class=\"sub\">There's no unsynced measurement waiting right now - either it "
            "already synced, or nothing's been weighed yet.</p>"
            "<a href=\"/\" style=\"display:block;text-align:center;color:#116F59;font-weight:600;text-decoration:none;margin-top:8px\">&larr; Back</a>";
        return pageShell(body);
    }

    float  grams = _getPendingGrams ? _getPendingGrams() : 0.0f;
    String id    = _getPendingMeasurementId ? _getPendingMeasurementId() : "";

    String body =
        "<h1>Pending Measurement</h1>"
        "<p class=\"sub\">Captured on this scale, not yet saved to the server.</p>"
        "<div class=\"weight\">" + String(grams, 1) + " g</div>"
        "<div class=\"weight-id\">" + id + "</div>"
        "<p class=\"sub\">This will sync automatically the moment the scale reconnects - "
        "nothing is lost by waiting. Only discard it if you're sure you don't need this "
        "weighing recorded.</p>"
        "<form method=\"POST\" action=\"/pending/discard\">"
        "<button type=\"submit\" class=\"btn-danger\">Discard This Measurement</button>"
        "</form>"
        "<a href=\"/\"><button type=\"button\" class=\"btn-secondary\">&larr; Back</button></a>";

    return pageShell(body);
}

String NetworkManager::buildPendingDiscardedHtml() const
{
    String body =
        "<div class=\"badge badge--check\">&#10003;</div>"
        "<h1>Discarded</h1>"
        "<p class=\"sub\">The pending measurement was removed. The scale is ready to weigh "
        "the next item.</p>"
        "<a href=\"/\" style=\"display:block;text-align:center;color:#116F59;font-weight:600;text-decoration:none;margin-top:8px\">&larr; Back</a>";

    return pageShell(body);
}

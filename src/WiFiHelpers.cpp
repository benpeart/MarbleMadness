#include "main.h"
#include "debug.h"
#ifdef WIFI
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <MycilaESPConnect.h>
#include <LittleFS.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include "settings.h"
#include "WiFiHelpers.h"
#ifdef DRD
#include "DoubleResetDetector.h"
#endif // DRD

#ifdef TIME
#include "RealTimeClock.h"
#endif // TIME

#define DEFAULT_HOSTNAME "MarbleMadness"
#define CONNECT_TIMEOUT_S 20 // how long to try the saved network before starting the portal
#define PORTAL_TIMEOUT_S 180 // then restart and try the saved network again

AsyncWebServer webServer(80);
static Mycila::ESPConnect espConnect(webServer);
static Mycila::ESPConnect::Config espConnectConfig;
static bool forcePortal = false; // show the setup portal even though we have settings

#ifdef DRD
static DoubleResetDetector drd(&preferences);
#endif // DRD

// Start the services that need a network. Called each time we get one.
static void startServices()
{
    static bool started = false;
    if (!started)
    {
        started = true;

        // Setup for OTA updates
        ArduinoOTA.setHostname(espConnectConfig.hostname.c_str());
        ArduinoOTA
            .onStart([]()
                     { DB_PRINTLN(ArduinoOTA.getCommand() == U_FLASH ? "Start updating sketch" : "Start updating filesystem"); })
            .onEnd([]()
                   { DB_PRINTLN("\nEnd"); })
            .onProgress([](unsigned int progress, unsigned int total)
                        { DB_PRINTF("Progress: %u%%\r", (progress / (total / 100))); })
            .onError([](ota_error_t error)
                     { DB_PRINTF("OTA Error[%u]\r\n", error); });
        ArduinoOTA.begin();

        // Advertise HTTP service on port 80
        MDNS.addService("http", "tcp", 80);

        // Setup the web UI by serving static files from LittleFS
        if (!LittleFS.begin(false))
        {
            DB_PRINTLN("LittleFS mount failed");
        }
        else
        {
            webServer.serveStatic("/", LittleFS, "/").setDefaultFile("index.html");
            DB_PRINTLN("LittleFS mount success");
        }
    }

    webServer.onNotFound([](AsyncWebServerRequest *request)
                         { request->send(404, "text/plain", "FileNotFound"); });
    webServer.begin();
}

void wifi_setup(void)
{
#ifdef DRD
    // A double reset starts the setup portal. The saved settings are kept, as
    // two quick resets can happen by accident (such as back to back uploads).
    drd.setup();
    forcePortal = drd.isDoubleReset();
#endif // DRD

    // reuse a potentially set hostname, or set a default one
    espConnect.loadConfiguration(espConnectConfig);
    if (!espConnectConfig.hostname.length())
    {
        espConnectConfig.hostname = DEFAULT_HOSTNAME;
    }

    // clear persisted config
    webServer.on("/clear", HTTP_GET, [](AsyncWebServerRequest *request)
                 {
        DB_PRINTLN("Clearing configuration...");
        espConnect.clearConfiguration();
        request->send(200);
        ESP.restart(); });

    // restart the device
    webServer.on("/restart", HTTP_GET, [](AsyncWebServerRequest *request)
                 {
        DB_PRINTLN("Restarting...");
        request->send(200);
        ESP.restart(); });

    // network state listener is required here in async mode
    espConnect.listen([](__unused Mycila::ESPConnect::State previous, Mycila::ESPConnect::State state)
                      {
        switch (state)
        {
            case Mycila::ESPConnect::State::NETWORK_CONNECTED:
            case Mycila::ESPConnect::State::AP_STARTED:
                startServices();
                break;
            case Mycila::ESPConnect::State::PORTAL_COMPLETE:
                // the library only saves by itself when it loaded the settings
                if (forcePortal)
                    espConnect.saveConfiguration();
                break;
            case Mycila::ESPConnect::State::NETWORK_DISCONNECTED:
                webServer.end();
                break;
            default:
                break;
        } });

    espConnect.setConnectTimeout(CONNECT_TIMEOUT_S);
    espConnect.setCaptivePortalTimeout(PORTAL_TIMEOUT_S);
    espConnect.setAutoRestart(true);
    espConnect.setBlocking(false);

    DB_PRINTLN("Connecting to saved WiFi or starting captive portal in the background...");

    String apName = espConnectConfig.hostname.c_str();
    apName += "AP";
    if (forcePortal)
    {
        // with no network name the library goes straight to the portal
        Mycila::ESPConnect::Config config = espConnectConfig;
        config.wifiSSID = "";
        config.apMode = false;
        espConnect.begin(apName.c_str(), "", config);
    }
    else
    {
        // Use the automatic form of begin that handles NVS save/load
        espConnect.begin(espConnectConfig.hostname.c_str(), apName.c_str());
    }

#ifdef TIME
    // intialize the real time clock
    rtc_setup();
#endif // TIME
}

void wifi_loop(void)
{
#ifdef DRD
    drd.loop();
#endif // DRD

    espConnect.loop();

    // check for OTA updates
    ArduinoOTA.handle();
}
#endif // WIFI

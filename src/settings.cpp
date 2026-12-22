#include "settings.h"
#include "debug.h"
#include "modes.h"
#include "render.h"
#include "RealTimeClock.h"

// -- EEPROM
Preferences preferences;
#define PREF_VERSION 1 // if setting structure has been changed, increment this number to reset all settings
#define PREF_NAMESPACE "pref"
#define PREF_KEY_VERSION "ver"

// A copy of what is stored in EEPROM so we can compare and only write out changes
marblemadness_settings EEPROMSettings;

// global settings anyone can read/write
marblemadness_settings settings;

// used for modes that don't have their own speed and brightness saved yet
static int defaultSpeed;
static int defaultBrightness;

// the mode that settings.speed and settings.brightness belong to ("" = none)
static char levelsMode[64] = "";

// NVS keys are limited to 15 characters, so use a hash of the mode name. The
// table index can't be used as it changes when modes are added.
static String LevelKey(char prefix, const char *modeName)
{
    uint32_t hash = 2166136261u; // FNV-1a
    for (const char *c = modeName; *c; ++c)
        hash = (hash ^ (uint8_t)*c) * 16777619u;
    char key[16];
    snprintf(key, sizeof(key), "%c%08lx", prefix, (unsigned long)hash);
    return String(key);
}

// write the current mode's speed and brightness if they have changed
static void PersistLevels()
{
    if (!levelsMode[0])
        return;
    if (EEPROMSettings.brightness != settings.brightness)
    {
        EEPROMSettings.brightness = settings.brightness;
        preferences.putInt(LevelKey('b', levelsMode).c_str(), EEPROMSettings.brightness);
        DB_PRINTF("settingsPersist: %s brightness = %d\r\n", levelsMode, EEPROMSettings.brightness);
    }
    if (EEPROMSettings.speed != settings.speed)
    {
        EEPROMSettings.speed = settings.speed;
        preferences.putInt(LevelKey('s', levelsMode).c_str(), EEPROMSettings.speed);
        DB_PRINTF("settingsPersist: %s speed = %d\r\n", levelsMode, EEPROMSettings.speed);
    }
}

void settingsLoadMode(const char *modeName)
{
    PersistLevels(); // don't lose a change made just before switching
    levelsMode[0] = 0;

    settings.speed = preferences.getInt(LevelKey('s', modeName).c_str(), defaultSpeed);
    settings.brightness = preferences.getInt(LevelKey('b', modeName).c_str(), defaultBrightness);
    EEPROMSettings.speed = settings.speed;
    EEPROMSettings.brightness = settings.brightness;
    strlcpy(levelsMode, modeName, sizeof(levelsMode));

    FastLED.setBrightness(dim8_raw(settings.brightness));
    leds_dirty = true;
}

float speedScale()
{
    int speed = constrain((int)settings.speed, MIN_SPEED, MAX_SPEED);
    return (speed < 128) ? 0.4f + 0.6f * speed / 127.0f : 1.0f + (speed - 127) / 128.0f;
}

// load persisted settings
void settingsSetup()
{
    // Init EEPROM, if not done before
    preferences.begin(PREF_NAMESPACE, false); // false = RW-mode
    if (preferences.getUInt(PREF_KEY_VERSION, 0) != PREF_VERSION)
    {
        preferences.clear(); // Remove all preferences under the opened namespace
        preferences.putUInt(PREF_KEY_VERSION, PREF_VERSION);
        DB_PRINTF("EEPROM init complete, all preferences deleted, new pref_version: %d\n", PREF_VERSION);
    }

    // load our settings from persistent storage
    defaultBrightness = preferences.getInt("brightness", MAX_BRIGHTNESS);
    defaultSpeed = preferences.getInt("speed", (MIN_SPEED + MAX_SPEED) / 2);
    EEPROMSettings.brightness = defaultBrightness;
    EEPROMSettings.speed = defaultSpeed;
    EEPROMSettings.mode = preferences.getInt("mode", 0);
#ifdef TIME
    EEPROMSettings.clockFace = preferences.getInt("clockFace", 0);
    EEPROMSettings.clockColor = CRGB::White;
    preferences.getBytes("clockColor", &EEPROMSettings.clockColor, sizeof(EEPROMSettings.clockColor));
#endif // TIME

    // copy the persisted settings to the current settings
    settings = EEPROMSettings;
};

// persist any changes to the settings
void settingsPersist()
{
    // if any changes have been made and not persisted, write them out now
    PersistLevels();
    if (EEPROMSettings.mode != settings.mode)
    {
        EEPROMSettings.mode = settings.mode;
        preferences.putInt("mode", EEPROMSettings.mode);
        DB_PRINTF("settingsPersist: mode = %s\r\n", getMarbleMadnessMode(EEPROMSettings.mode));
    }
#ifdef TIME
    if (EEPROMSettings.clockFace != settings.clockFace)
    {
        EEPROMSettings.clockFace = settings.clockFace;
        preferences.putInt("clockFace", EEPROMSettings.clockFace);
        DB_PRINTF("settingsPersist: clockFace = %s\r\n", getClockFace(EEPROMSettings.clockFace));
    }
    if (EEPROMSettings.clockColor != settings.clockColor)
    {
        EEPROMSettings.clockColor = settings.clockColor;
        preferences.putBytes("clockColor", &EEPROMSettings.clockColor, sizeof(EEPROMSettings.clockColor));
        DB_PRINTF("settingsPersist: clockColor = #%06X\r\n", EEPROMSettings.clockColor.r << 16 | EEPROMSettings.clockColor.g << 8 | EEPROMSettings.clockColor.b);
    }
#endif // TIME
};

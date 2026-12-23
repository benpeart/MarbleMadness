#include "main.h"
#include "debug.h"
#include "settings.h"
#include "modes.h"

#include "MarbleMadness.h"
#include "blackHole.h"
#include "hourglass.h"
#include "snowGlobe.h"
#include "physicsClock.h"
#include "pinball.h"
#include "brickBreaker.h"
#include "bounce.h"
#include "Ringer.h"
#include "life.h"
#include "MarbleRoller.h"
#include "MarbleTrack.h"
#include "pachinko.h"
#include "physicsRoller.h"
#include "XYfire.h"
#include "xymatrix.h"
#include "connect4.h"
#include "sand.h"
#include "water.h"

#ifdef TIME
#include "RealTimeClock.h"
#endif // TIME

// maximum lenth of a valid mode name
#define MAX_MODE_NAME 64

// how long Random shows each mode
#define RANDOM_MODE_MILLIS 60000

// Random is implemented below the table of modes it picks from
static void random_enter();
static void random_loop();
static void random_leave();

// Data structure to represent each mode the MarbleMadness can be in.
struct MarbleMadnessMode
{
    void (*enterFunc)(void);            // pointer to the function to call when entering the mode
    void (*renderFunc)(void);           // pointer to the function that will render the mode
    void (*exitFunc)(void);             // pointer to the function to call when exiting the mode
    const char modeName[MAX_MODE_NAME]; // name of the mode to use in the UI and REST APIs
    int showInRESTAPI : 1;              // flag if the mode should be shown in the REST APIs
    bool inRandom;                      // flag if Random can pick this mode
};

// This look up table lists each of the display/animation drawing functions
MarbleMadnessMode MarbleMadnessLUT[]{
    {random_enter, random_loop, random_leave, "Random", true, false},
    {NULL, mode_marbleroller, NULL, "MarbleRoller", true, true},
    {marbletrack_enter, marbletrack_loop, NULL, "MarbleTrack", true, true},
    {physicsRoller_enter, physicsRoller_loop, physicsRoller_leave, "PhysicsRoller", true, true},
    {ringer_enter, ringer_loop, ringer_leave, "Ringer", true, true},
    {bounce_enter, bounce_loop, bounce_leave, "Bounce", true, true},
    {pachinko_enter, pachinko_loop, pachinko_leave, "Pachinko", true, true},
    {life_enter, life_loop, life_leave, "Life", true, true},
    {connect4_enter, connect4_loop, connect4_leave, "Connect4 Clock", true, true},
    {NULL, mode_xy_fire, NULL, "Fire", true, true},
    {NULL, mode_xy_matrix, NULL, "Matrix", true, true},
    {blackhole_enter, blackhole_loop, blackhole_leave, "BlackHole", true, true},
    {hourglass_enter, hourglass_loop, hourglass_leave, "Hourglass", true, true},
    {snowglobe_enter, snowglobe_loop, snowglobe_leave, "SnowGlobe", true, true},
    {physicsclock_enter, physicsclock_loop, physicsclock_leave, "Physics Clock", true, true},
    {pinball_enter, pinball_loop, pinball_leave, "Pinball", true, true},
    {brickbreaker_enter, brickbreaker_loop, brickbreaker_leave, "Brick Breaker", true, true},
    {sand_enter, sand_loop, NULL, "Falling Sand", true, true},
    {water_enter, water_loop, water_leave, "Water", true, true},
#ifdef DEBUG
    {NULL, mode_xy_test, NULL, "xy_test", true, false},
    {NULL, mode_test, NULL, "test", true, false},
#endif
    {NULL, mode_off, NULL, "off", false, false} // make it obvious we're entering 'regular' modes
};
uint8_t marblemadnessModes = (sizeof(MarbleMadnessLUT) / sizeof(MarbleMadnessLUT[0])); // total number of valid modes in table

// Start showing a mode: load its speed and brightness, clear the display and enter it
static void enterMode(int mode)
{
    settingsLoadMode(MarbleMadnessLUT[mode].modeName);
    DB_PRINTF("enterMode: %s\r\n", MarbleMadnessLUT[mode].modeName);
    FastLED.clear(true);
    leds_dirty = true;

    // call the enter function for the new mode if it exists
    if (MarbleMadnessLUT[mode].enterFunc)
    {
        (*MarbleMadnessLUT[mode].enterFunc)();
    }
}

// call the exit function for a mode iff it is valid
static void exitMode(int mode)
{
    if (mode >= 0 && mode < marblemadnessModes && MarbleMadnessLUT[mode].exitFunc)
    {
        (*MarbleMadnessLUT[mode].exitFunc)();
    }
}

// Random leaves settings.mode alone so that it is what gets saved and reported,
// and keeps track of the mode it is showing here.
static int randomMode = -1; // index of the mode being shown (-1 = none yet)
static uint32_t randomStart;

static void showRandomMode()
{
    // pick a different mode than the last one
    int next;
    do
    {
        next = random(marblemadnessModes);
    } while (!MarbleMadnessLUT[next].inRandom || next == randomMode);

    randomMode = next;
    randomStart = millis();
    enterMode(randomMode);
}

static void random_enter()
{
    showRandomMode();
}

static void random_loop()
{
    if (millis() - randomStart >= RANDOM_MODE_MILLIS)
    {
        exitMode(randomMode);
        showRandomMode();
    }
    (*MarbleMadnessLUT[randomMode].renderFunc)();
}

static void random_leave()
{
    exitMode(randomMode);
}

void marbleMadnessModeRender()
{
    // call the render function for the current mode
    (*MarbleMadnessLUT[settings.mode].renderFunc)();
}

void setMarbleMadnessMode(const char *newMode)
{
    for (int x = 0; x < marblemadnessModes; x++)
    {
        if (String(MarbleMadnessLUT[x].modeName).equalsIgnoreCase(newMode))
        {
            // if the mode changed
            if (settings.mode != x)
            {
                exitMode(settings.mode);
                settings.mode = x;
                enterMode(x);
            }
            break;
        }
    }
}

const char *getMarbleMadnessMode(int mode)
{
    if (mode < 0 || mode >= marblemadnessModes)
        return MarbleMadnessLUT[0].modeName;

    return MarbleMadnessLUT[mode].modeName;
}

bool getMarbleMadnessModeShowInRESTAPI(int mode)
{
    if (mode < 0 || mode >= marblemadnessModes)
        return false;

    return MarbleMadnessLUT[mode].showInRESTAPI;
}

// All Pixels off
void mode_off()
{
    // nothing to see here... (the pixels got cleared by the button press)
}

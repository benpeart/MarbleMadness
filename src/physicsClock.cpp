#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "settings.h"
#include "displaynumbers.h"
#include "physicsClock.h"

// The time is made of solid blocks and marbles rain down on it. When the minute
// changes the digits vanish, anything caught on them falls, and the new time appears.

#define MARBLE_COUNT 24
#define CLOCK_COLS 17
#define CLOCK_ROWS 5
#define CLOCK_LEFT ((NUM_COLS - CLOCK_COLS) / 2)
#define CLOCK_TOP 5     // top LED row of the digits
#define DIGIT_SCALE 2   // digits are drawn twice as tall to give the marbles something to hit
#define DROP_MS 900     // how long the digits stay gone when the time changes

static b2BodyId marbles[MARBLE_COUNT];
static b2BodyId blocks[CLOCK_ROWS][CLOCK_COLS];
static bool digits[CLOCK_ROWS][CLOCK_COLS];
static int shownMinute;
static uint32_t dropStart; // when the digits were removed (0 = they're in place)

// is there a digit block at this LED?
static bool IsDigit(int gx, int gy)
{
    int col = gx - CLOCK_LEFT;
    int row = (gy - CLOCK_TOP) / DIGIT_SCALE;
    if (col < 0 || col >= CLOCK_COLS || gy < CLOCK_TOP || row >= CLOCK_ROWS)
        return false;
    return digits[row][col];
}

// put a marble back above the display
static void Respawn(int i)
{
    b2Vec2 position = {random(0, (WIDTH - 1) * 10) / 10.0f, HEIGHT + random(10, 60) / 10.0f};
    b2Body_SetTransform(marbles[i], position, b2MakeRot(0.0f));
    b2Body_SetLinearVelocity(marbles[i], (b2Vec2){random(-20, 21) / 10.0f, 0.0f});
}

// The functions below must be called while holding the world mutex

static void RemoveDigits()
{
    for (int row = 0; row < CLOCK_ROWS; ++row)
    {
        for (int col = 0; col < CLOCK_COLS; ++col)
        {
            if (b2Body_IsValid(blocks[row][col]))
                b2DestroyBody(blocks[row][col]);
            blocks[row][col] = B2_NULL_ID;
            digits[row][col] = false;
        }
    }
}

static void AddDigits(const struct tm &timeinfo)
{
    int hour = timeinfo.tm_hour % 12;
    if (hour == 0)
        hour = 12;

    drawTime17x5(hour / 10, hour % 10, timeinfo.tm_min / 10, timeinfo.tm_min % 10, 0, 0,
                 [](int col, int row)
                 { digits[row][col] = true; });

    for (int row = 0; row < CLOCK_ROWS; ++row)
    {
        for (int col = 0; col < CLOCK_COLS; ++col)
        {
            if (!digits[row][col])
                continue;
            float top = HEIGHT - (CLOCK_TOP + row * DIGIT_SCALE);
            blocks[row][col] = CreateWall(CLOCK_LEFT + col, top - (DIGIT_SCALE - 1) * 0.5f, 1.0f, DIGIT_SCALE);
        }
    }

    // move any marble that would now be stuck inside a digit
    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        b2Vec2 position = b2Body_GetPosition(marbles[i]);
        if (IsDigit((int)lroundf(position.x), HEIGHT - (int)lroundf(position.y)))
            Respawn(i);
    }
    shownMinute = timeinfo.tm_min;
}

static void setupWorld()
{
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, -9.8f};
    worldDef.enableSleep = false; // resting marbles must fall when the digits vanish
    world = b2CreateWorld(&worldDef);

    // side walls only, marbles fall out of the bottom
    CreateWall(-1.0f, (float)HEIGHT, 1.0f, HEIGHT * 2.0f);
    CreateWall((float)WIDTH, (float)HEIGHT, 1.0f, HEIGHT * 2.0f);

    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        marbles[i] = CreateCircle(0.0f, 0.0f, 0.4f, 0.05f, 0.5f);
        // stagger the first drop
        b2Body_SetTransform(marbles[i], (b2Vec2){(float)random(0, WIDTH), HEIGHT + i * 0.9f}, b2MakeRot(0.0f));
    }

    memset(digits, 0, sizeof(digits));
    for (int row = 0; row < CLOCK_ROWS; ++row)
        for (int col = 0; col < CLOCK_COLS; ++col)
            blocks[row][col] = B2_NULL_ID;

    shownMinute = -1;
    dropStart = 0;
}

void physicsclock_enter()
{
    DB_PRINTLN("Entering Physics Clock mode");
    setupWorld();
    physics_enter();
}

void physicsclock_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving Physics Clock mode");
}

void physicsclock_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        CRGB colors[] = {CRGB::Red, CRGB::Green, CRGB::Blue, CRGB::Purple, CRGB::Cyan, CRGB::Orange};
        uint32_t now = physicsMillis();
        struct tm timeinfo;
        // don't wait for the time, getLocalTime() blocks for 5s by default
        bool haveTime = getLocalTime(&timeinfo, 0);

        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            if (haveTime && timeinfo.tm_min != shownMinute)
            {
                if (shownMinute >= 0 && !dropStart)
                {
                    RemoveDigits();
                    dropStart = now;
                }
                else if (!dropStart || now - dropStart >= DROP_MS)
                {
                    AddDigits(timeinfo);
                    dropStart = 0;
                }
            }

            for (int i = 0; i < MARBLE_COUNT; ++i)
            {
                if (b2Body_GetPosition(marbles[i]).y < 0.0f)
                    Respawn(i);
            }
            xSemaphoreGive(worldMutex);
        }

        FastLED.clear();
        for (int gy = 0; gy < NUM_ROWS; ++gy)
        {
            for (int gx = 0; gx < NUM_COLS; ++gx)
            {
                if (IsDigit(gx, gy))
                    leds[XY(gx, gy)] = settings.clockColor;
            }
        }

        for (int i = 0; i < MARBLE_COUNT; ++i)
        {
            b2Vec2 position = b2Body_GetPosition(marbles[i]);
            int gx = (int)lroundf(position.x);
            int gy = HEIGHT - (int)lroundf(position.y);
            if (!IsDigit(gx, gy))
            {
                // dimmer than the digits so the time stays readable
                CRGB color = colors[i % (sizeof(colors) / sizeof(colors[0]))];
                leds[XY(gx, gy)] = color.nscale8(110);
            }
        }

        leds_dirty = true;
    }
}

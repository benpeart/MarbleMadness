#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "hourglass.h"

// Marbles pour through a narrow neck. Once they have all made it through,
// gravity flips and they pour back.

#define MARBLE_COUNT 36
#define MARBLE_RADIUS 0.45f
#define GRAVITY 9.8f
#define NECK_Y 10.0f
#define SETTLE_MS 2000  // pause after the last marble gets through
#define TIMEOUT_MS 30000 // flip anyway if a marble never makes it
#define JAM_MS 1500      // shake the neck if nothing gets through for this long

// the glass, as wall segments in world coords (y is up)
static const float glass[][4] = {
    {1.0f, 19.0f, 7.8f, NECK_Y}, // upper left
    {7.8f, NECK_Y, 1.0f, 1.0f},  // lower left
    {17.0f, 19.0f, 10.2f, NECK_Y}, // upper right
    {10.2f, NECK_Y, 17.0f, 1.0f},  // lower right
};
#define GLASS_COUNT (sizeof(glass) / sizeof(glass[0]))

static b2BodyId marbles[MARBLE_COUNT];
static float direction; // -1 = gravity pulls down, 1 = up
static int throughCount;
static uint32_t flipTime;     // when gravity last flipped
static uint32_t progressTime; // when a marble last got through the neck
static uint32_t doneTime;     // when the last marble got through (0 = not yet)

static void setupWorld()
{
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, -GRAVITY};
    worldDef.enableSleep = false; // sleeping marbles wouldn't notice gravity flipping
    world = b2CreateWorld(&worldDef);

    for (int i = 0; i < GLASS_COUNT; ++i)
        CreateLine(glass[i][0], glass[i][1], glass[i][2], glass[i][3], 0.5f);

    // caps at the top and bottom
    CreateWall(9.0f, HEIGHT + 1.0f, WIDTH + 2.0f, 1.0f);
    CreateWall(9.0f, 0.0f, WIDTH + 2.0f, 1.0f);

    // fill the top half, one row at a time
    int count = 0;
    for (float y = HEIGHT - 0.1f; count < MARBLE_COUNT && y > NECK_Y; y -= 1.0f)
    {
        float wallX = 7.8f - (y - NECK_Y) * (6.8f / 9.0f);
        for (float x = wallX + 1.0f; count < MARBLE_COUNT && x <= (WIDTH - 1) - wallX - 1.0f; x += 1.0f)
            marbles[count++] = CreateCircle(x, y, MARBLE_RADIUS, 0.05f, 0.2f);
    }
    // any that didn't fit start just above the neck
    while (count < MARBLE_COUNT)
        marbles[count++] = CreateCircle(9.0f, NECK_Y + 2.0f, MARBLE_RADIUS, 0.05f, 0.2f);

    direction = -1.0f;
    throughCount = 0;
    doneTime = 0;
    flipTime = progressTime = physicsMillis();
}

void hourglass_enter()
{
    DB_PRINTLN("Entering Hourglass mode");
    setupWorld();
    physics_enter();
}

void hourglass_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving Hourglass mode");
}

// Track progress, clear jams and flip. Must be called while holding the world mutex.
static void UpdateGlass(uint32_t now)
{
    int count = 0;
    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        // "through" means on the side gravity is pulling toward
        if ((b2Body_GetPosition(marbles[i]).y - NECK_Y) * direction > 0.0f)
            ++count;
    }

    if (count > throughCount)
        progressTime = now;
    throughCount = count;

    if (count == MARBLE_COUNT && !doneTime)
        doneTime = now;

    if ((doneTime && now - doneTime >= SETTLE_MS) || now - flipTime >= TIMEOUT_MS)
    {
        direction = -direction;
        b2World_SetGravity(world, (b2Vec2){0.0f, direction * GRAVITY});
        throughCount = 0;
        doneTime = 0;
        flipTime = progressTime = now;
    }
    else if (!doneTime && now - progressTime >= JAM_MS)
    {
        // marbles can wedge in the neck, so give the ones nearby a kick
        for (int i = 0; i < MARBLE_COUNT; ++i)
        {
            if (fabsf(b2Body_GetPosition(marbles[i]).y - NECK_Y) < 2.5f)
                b2Body_SetLinearVelocity(marbles[i], (b2Vec2){random(-30, 31) / 10.0f, -direction * random(10, 40) / 10.0f});
        }
        progressTime = now;
    }
}

void hourglass_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        CRGB colors[] = {CRGB::Orange, CRGB::Yellow, CRGB::Red, CRGB::Gold};

        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            UpdateGlass(physicsMillis());
            xSemaphoreGive(worldMutex);
        }

        FastLED.clear();

        // draw the glass by stepping along each wall
        for (int i = 0; i < GLASS_COUNT; ++i)
        {
            for (int step = 0; step <= 20; ++step)
            {
                float t = step / 20.0f;
                int gx = (int)lroundf(glass[i][0] + t * (glass[i][2] - glass[i][0]));
                int gy = HEIGHT - (int)lroundf(glass[i][1] + t * (glass[i][3] - glass[i][1]));
                leds[XY(gx, gy)] = CRGB(0x102030);
            }
        }

        for (int i = 0; i < MARBLE_COUNT; ++i)
        {
            b2Vec2 position = b2Body_GetPosition(marbles[i]);
            int gx = (int)lroundf(position.x);
            int gy = HEIGHT - (int)lroundf(position.y);
            leds[XY(gx, gy)] = colors[i % (sizeof(colors) / sizeof(colors[0]))];
        }

        leds_dirty = true;
    }
}

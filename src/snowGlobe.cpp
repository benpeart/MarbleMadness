#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "snowGlobe.h"

// A box full of marbles with slowly rotating gravity, and a good shake now and then.

#define MARBLE_COUNT 60
#define GRAVITY 15.0f
#define ROTATE_SPEED 0.6f // radians per second (~10s per turn)
#define SHAKE_MS 25000       // time between shakes
#define SHAKE_LENGTH_MS 1000 // how long each shake lasts
#define SHAKE_KICK_MS 120    // time between kicks during a shake
#define SHAKE_SPEED 25

static b2BodyId marbles[MARBLE_COUNT];
static uint32_t startTime;
static uint32_t shakeTime;
static uint32_t kickTime;

static void setupWorld()
{
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, -GRAVITY};
    worldDef.enableSleep = false; // sleeping marbles wouldn't notice gravity turning
    world = b2CreateWorld(&worldDef);

    // box in the visible area: x = 0..WIDTH-1, y = 1..HEIGHT
    CreateWall(-1.0f, (HEIGHT + 1) * 0.5f, 1.0f, HEIGHT + 2.0f);        // left wall
    CreateWall((float)WIDTH, (HEIGHT + 1) * 0.5f, 1.0f, HEIGHT + 2.0f); // right wall
    CreateWall((WIDTH - 1) * 0.5f, 0.0f, WIDTH + 2.0f, 1.0f);           // floor
    CreateWall((WIDTH - 1) * 0.5f, HEIGHT + 1.0f, WIDTH + 2.0f, 1.0f);  // ceiling

    for (int i = 0; i < MARBLE_COUNT; ++i)
        marbles[i] = CreateCircle((float)(i % WIDTH), (float)(1 + i / WIDTH), 0.48f, 0.05f, 0.4f);

    startTime = shakeTime = kickTime = physicsMillis();
}

void snowglobe_enter()
{
    DB_PRINTLN("Entering SnowGlobe mode");
    setupWorld();
    physics_enter();
}

void snowglobe_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving SnowGlobe mode");
}

void snowglobe_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        uint32_t now = physicsMillis();
        float angle = ROTATE_SPEED * (now - startTime) / 1000.0f;

        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            // starts pointing down, then turns
            b2World_SetGravity(world, (b2Vec2){GRAVITY * sinf(angle), -GRAVITY * cosf(angle)});

            if ((int32_t)(now - shakeTime) >= SHAKE_MS)
                shakeTime = now + SHAKE_LENGTH_MS; // start shaking

            // shakeTime is when the current shake ends
            if ((int32_t)(shakeTime - now) > 0 && now - kickTime >= SHAKE_KICK_MS)
            {
                kickTime = now;
                for (int i = 0; i < MARBLE_COUNT; ++i)
                {
                    b2Body_SetLinearVelocity(marbles[i], (b2Vec2){(float)random(-SHAKE_SPEED, SHAKE_SPEED + 1),
                                                                  (float)random(-SHAKE_SPEED, SHAKE_SPEED + 1)});
                }
            }
            xSemaphoreGive(worldMutex);
        }

        FastLED.clear();
        for (int i = 0; i < MARBLE_COUNT; ++i)
        {
            b2Vec2 position = b2Body_GetPosition(marbles[i]);
            int gx = (int)lroundf(position.x);
            int gy = HEIGHT - (int)lroundf(position.y);
            // rainbow by marble so you can watch them mix
            leds[XY(gx, gy)] = CHSV(i * 256 / MARBLE_COUNT, 230, 255);
        }

        leds_dirty = true;
    }
}

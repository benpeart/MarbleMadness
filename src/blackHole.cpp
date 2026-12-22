#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "blackHole.h"

// Marbles orbit a wandering black hole, get swallowed one at a time and, once
// they are all gone, burst back out in a supernova.

#define MARBLE_COUNT 12

#define GRAVITY_STRENGTH 350.0f // how hard the black hole pulls
#define HORIZON_RADIUS 1.2f     // marbles closer than this are swallowed
#define HORIZON_GROWTH 0.06f    // the hole grows with each marble it eats
#define BURST_RADIUS 2.2f       // marbles reappear on a ring this big
#define BURST_SPEED 18.0f
#define COAST_MS 1200  // no gravity right after a burst so the marbles can fly
#define COLLAPSE_MS 800 // pause with an empty screen before the burst
#define FLASH_MS 400

static b2BodyId marbles[MARBLE_COUNT];
static bool swallowed[MARBLE_COUNT];
static int swallowedCount;
static b2Vec2 hole;
static uint32_t lastFrame;
static uint32_t cycleStart; // when the current orbit cycle began
static uint32_t emptySince; // when the last marble was swallowed (0 = not empty)
static uint32_t flashStart; // when the last burst happened (0 = no flash)

// The hole drifts around the middle of the display (world coords, y is up)
static b2Vec2 HolePosition(uint32_t now)
{
    float t = now / 1000.0f;
    return (b2Vec2){(WIDTH - 1) * 0.5f + 4.0f * sinf(t * 0.31f),
                    (HEIGHT + 1) * 0.5f + 4.0f * sinf(t * 0.23f)};
}

// Scatter the marbles around the hole with enough sideways speed to orbit it
static void StartOrbits()
{
    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        float angle = i * TWO_PI / MARBLE_COUNT;
        float radius = random(50, 85) / 10.0f;
        b2Vec2 position = {constrain(hole.x + radius * cosf(angle), 0.0f, (float)(WIDTH - 1)),
                           constrain(hole.y + radius * sinf(angle), 1.0f, (float)HEIGHT)};

        float speed = sqrtf(GRAVITY_STRENGTH / radius) * (random(80, 111) / 100.0f);
        b2Body_SetTransform(marbles[i], position, b2MakeRot(0.0f));
        b2Body_SetLinearVelocity(marbles[i], (b2Vec2){-speed * sinf(angle), speed * cosf(angle)});
    }
}

// Throw every swallowed marble back out of the hole
static void Supernova()
{
    float offset = random(0, 628) / 100.0f;
    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        float angle = offset + i * TWO_PI / MARBLE_COUNT;
        float c = cosf(angle);
        float s = sinf(angle);

        b2Body_Enable(marbles[i]);
        b2Body_SetTransform(marbles[i], (b2Vec2){hole.x + BURST_RADIUS * c, hole.y + BURST_RADIUS * s}, b2MakeRot(0.0f));
        // mostly outward with a little swirl
        b2Body_SetLinearVelocity(marbles[i], (b2Vec2){BURST_SPEED * (c - 0.4f * s), BURST_SPEED * (s + 0.4f * c)});
        swallowed[i] = false;
    }
    swallowedCount = 0;
}

// Pull on the marbles and swallow any that cross the event horizon.
// Must be called while holding the world mutex.
static void UpdateMarbles(uint32_t now, float dt)
{
    uint32_t age = now - cycleStart;
    bool coasting = flashStart && (age < COAST_MS);

    // drag slowly increases so every marble eventually spirals in
    float drag = 0.1f + 0.03f * (age / 1000.0f);
    float horizon = HORIZON_RADIUS + HORIZON_GROWTH * swallowedCount;

    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        if (swallowed[i] || coasting)
            continue;

        b2Vec2 position = b2Body_GetPosition(marbles[i]);
        float dx = hole.x - position.x;
        float dy = hole.y - position.y;
        float distSq = dx * dx + dy * dy;
        float dist = sqrtf(distSq);

        if (dist < horizon)
        {
            b2Body_Disable(marbles[i]);
            swallowed[i] = true;
            ++swallowedCount;
            continue;
        }

        // change the velocity directly so the pull doesn't depend on how the
        // render loop lines up with the physics task
        float pull = GRAVITY_STRENGTH / (distSq + 1.0f);
        float damping = max(0.0f, 1.0f - drag * dt);
        b2Vec2 velocity = b2Body_GetLinearVelocity(marbles[i]);
        velocity.x = velocity.x * damping + (dx / dist) * pull * dt;
        velocity.y = velocity.y * damping + (dy / dist) * pull * dt;
        b2Body_SetLinearVelocity(marbles[i], velocity);
    }

    if (swallowedCount == MARBLE_COUNT)
    {
        if (!emptySince)
        {
            emptySince = now;
        }
        else if (now - emptySince >= COLLAPSE_MS)
        {
            Supernova();
            emptySince = 0;
            flashStart = cycleStart = now;
        }
    }
}

// Draw the event horizon, its swirling accretion disk and the supernova flash
static void DrawHole(uint32_t now)
{
    float horizon = HORIZON_RADIUS + HORIZON_GROWTH * swallowedCount;
    float spin = now / 150.0f;

    float flashRadius = -10.0f;
    if (flashStart && (now - flashStart < FLASH_MS))
        flashRadius = 16.0f * (now - flashStart) / FLASH_MS;

    for (int gy = 0; gy < NUM_ROWS; ++gy)
    {
        for (int gx = 0; gx < NUM_COLS; ++gx)
        {
            float dx = gx - hole.x;
            float dy = (HEIGHT - gy) - hole.y;
            float dist = sqrtf(dx * dx + dy * dy);

            if (dist < horizon)
            {
                leds[XY(gx, gy)] = CRGB::Black;
            }
            else if (dist < horizon + 1.2f)
            {
                // two bright arms rotating around the hole
                float glow = 0.5f + 0.5f * sinf(2.0f * atan2f(dy, dx) - spin);
                leds[XY(gx, gy)] = CHSV(192 + (uint8_t)(32 * glow), 255, 20 + (uint8_t)(110 * glow));
            }

            if (fabsf(dist - flashRadius) < 0.8f)
                leds[XY(gx, gy)] = CRGB::White;
        }
    }
}

// ----- Physics setup -----
static void setupWorld()
{
    // create the world, the black hole supplies all of the gravity
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, 0.0f};
    world = b2CreateWorld(&worldDef);

    // box in the visible area: x = 0..WIDTH-1, y = 1..HEIGHT
    CreateWall(-1.0f, (HEIGHT + 1) * 0.5f, 1.0f, HEIGHT + 2.0f);        // left wall
    CreateWall((float)WIDTH, (HEIGHT + 1) * 0.5f, 1.0f, HEIGHT + 2.0f); // right wall
    CreateWall((WIDTH - 1) * 0.5f, 0.0f, WIDTH + 2.0f, 1.0f);           // floor
    CreateWall((WIDTH - 1) * 0.5f, HEIGHT + 1.0f, WIDTH + 2.0f, 1.0f);  // ceiling

    for (int i = 0; i < MARBLE_COUNT; ++i)
    {
        marbles[i] = CreateCircle(0.0f, 0.0f, 0.5f);
        swallowed[i] = false;
    }
    swallowedCount = 0;

    lastFrame = cycleStart = physicsMillis();
    emptySince = flashStart = 0;
    hole = HolePosition(lastFrame);
    StartOrbits();
}

void blackhole_enter()
{
    // Initialize physics world and start physics task
    DB_PRINTLN("Entering BlackHole mode");
    physicsTimeFactor = 0.5f; // the orbits are too frantic at full speed
    setupWorld();
    physics_enter();
}

void blackhole_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving BlackHole mode");
}

void blackhole_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        CRGB colors[] = {
            CRGB::Red,      // Bold and warm
            CRGB::Green,    // Natural and vibrant
            CRGB::Blue,     // Cool and deep
            CRGB::Yellow,   // Bright and energetic
            CRGB::Cyan,     // Tropical and fresh
            CRGB::Orange,   // Warm and punchy
            CRGB::Pink,     // Playful and vivid
            CRGB::LimeGreen // Electric and sharp
        };

        uint32_t now = physicsMillis();
        float dt = min((now - lastFrame) / 1000.0f, 0.05f); // don't jump after a stall
        lastFrame = now;
        hole = HolePosition(now);

        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            UpdateMarbles(now, dt);
            xSemaphoreGive(worldMutex);
        }

        // fade instead of clear so the marbles leave comet trails
        fadeToBlackBy(leds, NUM_LEDS, 70);
        DrawHole(now);

        // Draw marbles at their current positions
        for (int i = 0; i < MARBLE_COUNT; ++i)
        {
            if (swallowed[i])
                continue;

            b2Vec2 position = b2Body_GetPosition(marbles[i]);
            int gx = (int)lroundf(position.x);
            int gy = HEIGHT - (int)lroundf(position.y);
            leds[XY(gx, gy)] = colors[i % (sizeof(colors) / sizeof(colors[0]))];
        }

        leds_dirty = true;
    }
}

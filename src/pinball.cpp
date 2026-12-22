#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "pinball.h"

// A pinball table that plays itself. The flippers usually save the ball but
// now and then they miss and it drains.

#define GRAVITY 12.0f
#define MAX_BALL_SPEED 24.0f // much faster and the ball can pass through things
#define FLIPPER_LENGTH 3.5f
#define FLIPPER_Y 3.0f
#define FLIPPER_ANGLE (30.0f * DEG_TO_RAD)
#define FLIP_MS 180        // how long a flipper stays up
#define MISS_PERCENT 25    // chance the player misses
#define DRAIN_PAUSE_MS 1200
#define FLASH_MS 150

struct Bumper
{
    float x, y;
    uint32_t hitTime;
};
static Bumper bumpers[] = {{5.0f, 14.0f, 0}, {13.0f, 14.0f, 0}, {9.0f, 11.0f, 0}};
#define BUMPER_COUNT (sizeof(bumpers) / sizeof(bumpers[0]))
#define BUMPER_RADIUS 1.0f

struct Flipper
{
    b2BodyId body;
    float pivotX;
    float side;         // 1 = left flipper, -1 = right flipper
    uint32_t flipUntil; // flipper is up until this time
    uint32_t ignoreUntil; // the player already decided about this ball
};
static Flipper flippers[2];

// guides that funnel the ball toward the flippers
static const float guides[][4] = {
    {-0.5f, 7.0f, 4.5f, 3.2f},
    {18.5f, 7.0f, 13.5f, 3.2f},
};
#define GUIDE_COUNT (sizeof(guides) / sizeof(guides[0]))

static b2BodyId ball;
static uint32_t drainedAt; // when the ball drained (0 = in play)
static uint32_t slowSince; // when the ball stopped moving

static void Launch()
{
    b2Body_SetTransform(ball, (b2Vec2){17.5f, 9.0f}, b2MakeRot(0.0f));
    b2Body_SetLinearVelocity(ball, (b2Vec2){random(-60, -10) / 10.0f, random(170, 220) / 10.0f});
    drainedAt = 0;
    slowSince = 0;
}

static void CreateFlipper(Flipper &flipper, float pivotX, float side)
{
    b2BodyDef bodyDef = b2DefaultBodyDef();
    bodyDef.type = b2_kinematicBody;
    bodyDef.position = (b2Vec2){pivotX, FLIPPER_Y};
    bodyDef.rotation = b2MakeRot(-side * FLIPPER_ANGLE);
    flipper.body = b2CreateBody(world, &bodyDef);

    // a bar that sticks out from the pivot toward the middle of the table
    b2Polygon bar = b2MakeOffsetBox(FLIPPER_LENGTH * 0.5f, 0.3f, (b2Vec2){side * FLIPPER_LENGTH * 0.5f, 0.0f}, b2MakeRot(0.0f));
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    b2CreatePolygonShape(flipper.body, &shapeDef, &bar);

    flipper.pivotX = pivotX;
    flipper.side = side;
    flipper.flipUntil = flipper.ignoreUntil = 0;
}

static void setupWorld()
{
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, -GRAVITY};
    world = b2CreateWorld(&worldDef);

    // sides and top, the bottom is open so the ball can drain
    CreateWall(-1.0f, HEIGHT * 0.5f, 1.0f, HEIGHT + 4.0f);
    CreateWall((float)WIDTH, HEIGHT * 0.5f, 1.0f, HEIGHT + 4.0f);
    CreateWall((WIDTH - 1) * 0.5f, HEIGHT + 1.0f, WIDTH + 2.0f, 1.0f);

    for (int i = 0; i < GUIDE_COUNT; ++i)
        CreateLine(guides[i][0], guides[i][1], guides[i][2], guides[i][3], 0.5f);

    for (int i = 0; i < BUMPER_COUNT; ++i)
    {
        CreateCircle(bumpers[i].x, bumpers[i].y, BUMPER_RADIUS, 0.0f, 0.9f, b2_staticBody);
        bumpers[i].hitTime = 0;
    }

    CreateFlipper(flippers[0], 4.5f, 1.0f);
    CreateFlipper(flippers[1], 13.5f, -1.0f);

    ball = CreateCircle(0.0f, 0.0f, 0.5f, 0.0f, 0.4f);
    Launch();
}

void pinball_enter()
{
    DB_PRINTLN("Entering Pinball mode");
    setupWorld();
    physics_enter();
}

void pinball_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving Pinball mode");
}

// Play the game. Must be called while holding the world mutex.
static void UpdateTable(uint32_t now)
{
    if (drainedAt)
    {
        if (now - drainedAt >= DRAIN_PAUSE_MS)
            Launch();
        return;
    }

    b2Vec2 position = b2Body_GetPosition(ball);
    b2Vec2 velocity = b2Body_GetLinearVelocity(ball);

    if (position.y < 0.0f)
    {
        drainedAt = now;
        return;
    }

    // bumpers kick the ball away
    for (int i = 0; i < BUMPER_COUNT; ++i)
    {
        float dx = position.x - bumpers[i].x;
        float dy = position.y - bumpers[i].y;
        float dist = sqrtf(dx * dx + dy * dy);
        if (dist > 0.01f && dist < BUMPER_RADIUS + 0.7f && now - bumpers[i].hitTime > FLASH_MS)
        {
            bumpers[i].hitTime = now;
            velocity = (b2Vec2){dx / dist * 14.0f, dy / dist * 14.0f};
            b2Body_SetLinearVelocity(ball, velocity);
        }
    }

    // flippers
    for (int i = 0; i < 2; ++i)
    {
        Flipper &flipper = flippers[i];
        // distance from the pivot toward the middle of the table
        float reach = (position.x - flipper.pivotX) * flipper.side;

        if (now >= flipper.ignoreUntil && velocity.y <= 0.5f && position.y < 5.0f && reach > -1.0f && reach < 3.7f)
        {
            flipper.ignoreUntil = now + 500;
            if (random(100) >= MISS_PERCENT)
            {
                flipper.flipUntil = now + FLIP_MS;
                // hit the ball directly, a fast moving flipper can miss it
                velocity = (b2Vec2){flipper.side * random(-20, 80) / 10.0f, random(160, 220) / 10.0f};
                b2Body_SetLinearVelocity(ball, velocity);
            }
        }

        float target = flipper.side * ((now < flipper.flipUntil) ? FLIPPER_ANGLE : -FLIPPER_ANGLE);
        float angle = b2Rot_GetAngle(b2Body_GetRotation(flipper.body));
        b2Body_SetAngularVelocity(flipper.body, constrain((target - angle) * 25.0f, -18.0f, 18.0f));
    }

    float speed = sqrtf(velocity.x * velocity.x + velocity.y * velocity.y);
    if (speed > MAX_BALL_SPEED)
        b2Body_SetLinearVelocity(ball, (b2Vec2){velocity.x * MAX_BALL_SPEED / speed, velocity.y * MAX_BALL_SPEED / speed});

    // nudge the table if the ball gets stuck
    if (speed > 1.0f)
        slowSince = 0;
    else if (!slowSince)
        slowSince = now;
    else if (now - slowSince > 1500)
    {
        b2Body_SetLinearVelocity(ball, (b2Vec2){random(-50, 51) / 10.0f, 8.0f});
        slowSince = 0;
    }
}

// light the LEDs along a line given in world coords
static void DrawLine(float x1, float y1, float x2, float y2, const CRGB &color)
{
    for (int step = 0; step <= 12; ++step)
    {
        float t = step / 12.0f;
        int gx = (int)lroundf(x1 + t * (x2 - x1));
        int gy = HEIGHT - (int)lroundf(y1 + t * (y2 - y1));
        leds[XY(gx, gy)] = color;
    }
}

void pinball_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        uint32_t now = physicsMillis();
        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            UpdateTable(now);
            xSemaphoreGive(worldMutex);
        }

        // fade so the ball leaves a short trail
        fadeToBlackBy(leds, NUM_LEDS, 110);

        for (int i = 0; i < GUIDE_COUNT; ++i)
            DrawLine(guides[i][0], guides[i][1], guides[i][2], guides[i][3], CRGB(0x102040));

        for (int i = 0; i < BUMPER_COUNT; ++i)
        {
            bool flash = bumpers[i].hitTime && (now - bumpers[i].hitTime < FLASH_MS);
            int cx = (int)bumpers[i].x;
            int cy = HEIGHT - (int)bumpers[i].y;
            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    if (dx && dy && !flash)
                        continue; // the corners only light on a hit
                    leds[XY(cx + dx, cy + dy)] = flash ? CRGB(CRGB::White) : CRGB(0x800060);
                }
            }
        }

        for (int i = 0; i < 2; ++i)
        {
            b2Vec2 tip = b2Body_GetWorldPoint(flippers[i].body, (b2Vec2){flippers[i].side * FLIPPER_LENGTH, 0.0f});
            DrawLine(flippers[i].pivotX, FLIPPER_Y, tip.x, tip.y, CRGB::Orange);
        }

        if (!drainedAt)
        {
            b2Vec2 position = b2Body_GetPosition(ball);
            leds[XY((int)lroundf(position.x), HEIGHT - (int)lroundf(position.y))] = CRGB::Cyan;
        }
        else if ((now - drainedAt) % 400 < 200)
        {
            DrawLine(5.0f, 1.0f, 13.0f, 1.0f, CRGB::Red); // drain warning
        }

        leds_dirty = true;
    }
}

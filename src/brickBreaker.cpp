#include "main.h"
#include "debug.h"
#include "render.h"
#include "physics.h"
#include "brickBreaker.h"

// Several marbles chew through a colorful wall while a paddle tries to keep
// them in play.

#define BALL_COUNT 3
#define BALL_SPEED 12.0f
#define BRICK_ROWS 5
#define BRICK_TOP 1          // top LED row of the wall
#define PADDLE_WIDTH 5.0f
#define PADDLE_Y 2.0f
#define PADDLE_SPEED 14.0f
#define BRICKS_LEFT_TO_WIN 4 // don't wait forever for the last few bricks
#define REBUILD_MS 1500

static b2BodyId balls[BALL_COUNT];
static b2BodyId bricks[BRICK_ROWS][NUM_COLS];
static b2ShapeId brickShapes[BRICK_ROWS][NUM_COLS];
static b2BodyId paddle;
static int brickCount;
static uint32_t clearedAt; // when the wall was cleared (0 = still playing)

static void Launch(int i)
{
    float x = b2Body_GetPosition(paddle).x + i - 1.0f;
    float angle = random(45, 136) * DEG_TO_RAD; // upward
    b2Body_SetTransform(balls[i], (b2Vec2){x, PADDLE_Y + 1.5f}, b2MakeRot(0.0f));
    b2Body_SetLinearVelocity(balls[i], (b2Vec2){BALL_SPEED * cosf(angle), BALL_SPEED * sinf(angle)});
}

static void BuildWall()
{
    brickCount = 0;
    for (int row = 0; row < BRICK_ROWS; ++row)
    {
        for (int col = 0; col < NUM_COLS; ++col)
        {
            if (b2Body_IsValid(bricks[row][col]))
                b2DestroyBody(bricks[row][col]);

            b2BodyDef bodyDef = b2DefaultBodyDef();
            bodyDef.position = (b2Vec2){(float)col, (float)(HEIGHT - (BRICK_TOP + row))};
            bricks[row][col] = b2CreateBody(world, &bodyDef);

            b2Polygon box = b2MakeBox(0.5f, 0.5f);
            b2ShapeDef shapeDef = b2DefaultShapeDef();
            shapeDef.enableContactEvents = true;
            brickShapes[row][col] = b2CreatePolygonShape(bricks[row][col], &shapeDef, &box);
            ++brickCount;
        }
    }
}

// Break the bricks that were hit during the last physics step. This runs on the
// physics task while it holds the world mutex.
static void BreakBricks()
{
    b2ContactEvents events = b2World_GetContactEvents(world);
    for (int i = 0; i < events.beginCount; ++i)
    {
        b2ShapeId a = events.beginEvents[i].shapeIdA;
        b2ShapeId b = events.beginEvents[i].shapeIdB;
        for (int row = 0; row < BRICK_ROWS; ++row)
        {
            for (int col = 0; col < NUM_COLS; ++col)
            {
                if (b2Body_IsValid(bricks[row][col]) &&
                    (B2_ID_EQUALS(a, brickShapes[row][col]) || B2_ID_EQUALS(b, brickShapes[row][col])))
                {
                    b2DestroyBody(bricks[row][col]);
                    bricks[row][col] = B2_NULL_ID;
                    --brickCount;
                }
            }
        }
    }
}

static void setupWorld()
{
    b2WorldDef worldDef = b2DefaultWorldDef();
    worldDef.gravity = (b2Vec2){0.0f, 0.0f};
    world = b2CreateWorld(&worldDef);

    // sides and top, the bottom is open
    CreateWall(-1.0f, HEIGHT * 0.5f, 1.0f, HEIGHT + 4.0f);
    CreateWall((float)WIDTH, HEIGHT * 0.5f, 1.0f, HEIGHT + 4.0f);
    CreateWall((WIDTH - 1) * 0.5f, HEIGHT + 1.0f, WIDTH + 2.0f, 1.0f);

    b2BodyDef paddleDef = b2DefaultBodyDef();
    paddleDef.type = b2_kinematicBody;
    paddleDef.position = (b2Vec2){(WIDTH - 1) * 0.5f, PADDLE_Y};
    paddle = b2CreateBody(world, &paddleDef);
    b2Polygon box = b2MakeBox(PADDLE_WIDTH * 0.5f, 0.5f);
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    b2CreatePolygonShape(paddle, &shapeDef, &box);

    memset(bricks, 0, sizeof(bricks));
    BuildWall();
    clearedAt = 0;

    for (int i = 0; i < BALL_COUNT; ++i)
    {
        balls[i] = CreateCircle(0.0f, 0.0f, 0.5f, 0.0f, 1.0f);
        Launch(i);
    }
}

void brickbreaker_enter()
{
    DB_PRINTLN("Entering Brick Breaker mode");
    setupWorld();
    physicsStepCallback = BreakBricks;
    physics_enter();
}

void brickbreaker_leave()
{
    physics_leave();
    DB_PRINTLN("Leaving Brick Breaker mode");
}

// Move the paddle and keep the balls going. Must be called while holding the world mutex.
static void UpdateGame(uint32_t now)
{
    float paddleX = b2Body_GetPosition(paddle).x;
    float targetX = (WIDTH - 1) * 0.5f;
    float lowest = HEIGHT * 2.0f;

    for (int i = 0; i < BALL_COUNT; ++i)
    {
        b2Vec2 position = b2Body_GetPosition(balls[i]);
        b2Vec2 velocity = b2Body_GetLinearVelocity(balls[i]);

        if (position.y < 0.0f)
        {
            Launch(i);
            continue;
        }

        // chase the lowest ball that is on its way down
        if (velocity.y < 0.0f && position.y > PADDLE_Y && position.y < lowest)
        {
            lowest = position.y;
            targetX = position.x;
        }

        // keep the speed up and don't let a ball bounce side to side forever
        float vy = velocity.y;
        if (fabsf(vy) < 4.0f)
            vy = (vy < 0.0f) ? -4.0f : 4.0f;
        float scale = BALL_SPEED / sqrtf(velocity.x * velocity.x + vy * vy);
        b2Body_SetLinearVelocity(balls[i], (b2Vec2){velocity.x * scale, vy * scale});
    }

    targetX = constrain(targetX, PADDLE_WIDTH * 0.5f - 0.5f, WIDTH - 0.5f - PADDLE_WIDTH * 0.5f);
    b2Body_SetLinearVelocity(paddle, (b2Vec2){constrain((targetX - paddleX) * 10.0f, -PADDLE_SPEED, PADDLE_SPEED), 0.0f});

    if (brickCount <= BRICKS_LEFT_TO_WIN)
    {
        if (!clearedAt)
            clearedAt = now;
        else if (now - clearedAt >= REBUILD_MS)
        {
            BuildWall();
            for (int i = 0; i < BALL_COUNT; ++i)
                Launch(i); // so no ball is inside the new wall
            clearedAt = 0;
        }
    }
}

void brickbreaker_loop()
{
    // ~60 FPS
    EVERY_N_MILLIS(16)
    {
        CRGB rowColors[BRICK_ROWS] = {CRGB::Red, CRGB::OrangeRed, CRGB::Gold, CRGB::Green, CRGB::Blue};
        CRGB ballColors[BALL_COUNT] = {CRGB::White, CRGB::Cyan, CRGB::Pink};

        if (xSemaphoreTake(worldMutex, portMAX_DELAY))
        {
            UpdateGame(physicsMillis());

            // fade so the balls leave a short trail
            fadeToBlackBy(leds, NUM_LEDS, 110);

            for (int row = 0; row < BRICK_ROWS; ++row)
            {
                for (int col = 0; col < NUM_COLS; ++col)
                {
                    if (b2Body_IsValid(bricks[row][col]))
                    {
                        CRGB color = rowColors[row];
                        leds[XY(col, BRICK_TOP + row)] = color.nscale8(140);
                    }
                }
            }

            int px = (int)lroundf(b2Body_GetPosition(paddle).x);
            for (int dx = -2; dx <= 2; ++dx)
                leds[XY(px + dx, HEIGHT - (int)PADDLE_Y)] = CRGB::Purple;

            for (int i = 0; i < BALL_COUNT; ++i)
            {
                b2Vec2 position = b2Body_GetPosition(balls[i]);
                leds[XY((int)lroundf(position.x), HEIGHT - (int)lroundf(position.y))] = ballColors[i];
            }
            xSemaphoreGive(worldMutex);
        }

        leds_dirty = true;
    }
}

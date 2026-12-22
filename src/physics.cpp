#include "main.h"
#include "debug.h"
#include "physics.h"
#include "settings.h"
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>

// ID of the Box2D world instance
b2WorldId world = B2_NULL_ID;

// ----- Physics world -----
TaskHandle_t physicsTaskHandle = NULL;
// The task is created once and never deleted. Its stack is reserved at build
// time: creating a task per mode could fail, without any error, when there was
// no 32KB block of internal RAM free, leaving the marbles frozen.
static StackType_t physicsStack[32768]; // in bytes on the ESP32
static StaticTask_t physicsTaskBuffer;
static bool stepping = false; // only changed while holding worldMutex
SemaphoreHandle_t worldMutex = xSemaphoreCreateMutex();
void (*physicsStepCallback)(void) = NULL;
float physicsTimeFactor = 1.0f;
static volatile uint32_t simMillis = 1; // never 0, modes use that to mean "not set"

// ----- Box2D memory -----
// Left alone, anything 4KB and up goes to PSRAM which is much slower than
// internal RAM. Put some of it in internal RAM, but only up to a fixed budget:
// WiFi needs internal RAM too and may not have claimed it yet when a world is
// created at boot.
#define INTERNAL_BUDGET (80 * 1024)
#define INTERNAL_RESERVE (64 * 1024)
static int internalUsed = 0; // Box2D's bytes in internal RAM

static void *Box2DAlloc(unsigned int size, int alignment)
{
    void *mem = NULL;
    if (internalUsed + size <= INTERNAL_BUDGET && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >= size + INTERNAL_RESERVE)
        mem = heap_caps_aligned_alloc(alignment, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!mem)
    {
        // over budget: use PSRAM, falling back to whatever is available
        mem = heap_caps_aligned_alloc(alignment, size, MALLOC_CAP_SPIRAM);
        if (!mem)
            mem = heap_caps_aligned_alloc(alignment, size, MALLOC_CAP_DEFAULT);
    }
    if (mem && esp_ptr_internal(mem))
        internalUsed += heap_caps_get_allocated_size(mem);
    return mem;
}

static void Box2DFree(void *mem)
{
    if (esp_ptr_internal(mem))
        internalUsed -= heap_caps_get_allocated_size(mem);
    heap_caps_free(mem);
}

// set before any world is created
static const bool allocatorSet = (b2SetAllocator(Box2DAlloc, Box2DFree), true);

uint32_t physicsMillis()
{
    return simMillis;
}

// 1x with the slider in the middle, down to 0.4x at the bottom and up to 2x at the top
static float TimeScale()
{
    int speed = constrain((int)settings.speed, MIN_SPEED, MAX_SPEED);
    float scale = (speed < 128) ? 0.4f + 0.6f * speed / 127.0f : 1.0f + (speed - 127) / 128.0f;
    return scale * physicsTimeFactor;
}

b2BodyId CreateWall(float x, float y, float w, float h)
{
    // Create the body
    b2BodyDef bodyDef = b2DefaultBodyDef();
    bodyDef.position = (b2Vec2){x, y}; // Center of the wall
    b2BodyId body = b2CreateBody(world, &bodyDef);

    // Use b2MakeBox to generate the polygon
    b2Polygon box = b2MakeBox(w * 0.5f, h * 0.5f); // half extents

    // Create the shape definition
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    shapeDef.material = (b2SurfaceMaterial){
        .friction = 0.0f,
        .restitution = 0.0f};

    // Attach the shape to the body
    b2CreatePolygonShape(body, &shapeDef, &box);
    DB_PRINTF("Created wall (x=%.3f,y=%.3f,w=%.3f,h=%.3f)\r\n", x, y, w, h);
    return body;
}

b2BodyId CreateCircle(float x, float y, float r, float friction, float restitution, b2BodyType type)
{
    // Create the body
    b2BodyDef def = b2DefaultBodyDef();
    def.type = type;
    def.position = (b2Vec2){x, y};
    b2BodyId body = b2CreateBody(world, &def);

    // create the circle shape
    b2Circle circle = {0};
    circle.radius = r;

    // Create the shape definition
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    shapeDef.density = 5.5f;
    shapeDef.material = (b2SurfaceMaterial){
        .friction = friction,
        .restitution = restitution};

    // Attach the shape to the body
    b2CreateCircleShape(body, &shapeDef, &circle);
    DB_PRINTF("Created circle (x=%.3f,y=%.3f,r=%.3f)\r\n", x, y, r);
    return body;
}

b2BodyId CreateLine(float wx1, float wy1, float wx2, float wy2, float thickness, float friction, float restitution)
{
    // Compute center point
    float cx = (wx1 + wx2) * 0.5f;
    float cy = (wy1 + wy2) * 0.5f;

    // Compute length and angle
    float dx = wx2 - wx1;
    float dy = wy2 - wy1;
    float length = sqrtf(dx * dx + dy * dy);
    if (length < 1e-6f)
    {
        // Too short
        return B2_NULL_ID;
    }

    float angle = atan2f(dy, dx);

    // Create the body at the center with rotation
    b2BodyDef bodyDef = b2DefaultBodyDef();
    bodyDef.position = (b2Vec2){cx, cy};
    b2BodyId body = b2CreateBody(world, &bodyDef);

    // Apply local rotation to the polygon (make an offset box)
    b2Polygon rotated = b2MakeOffsetBox(length * 0.5f, thickness * 0.5f, b2Vec2_zero, b2MakeRot(angle));

    // Shape definition
    b2ShapeDef shapeDef = b2DefaultShapeDef();
    shapeDef.material = (b2SurfaceMaterial){
        .friction = friction,
        .restitution = restitution};

    // Create polygon shape
    b2CreatePolygonShape(body, &shapeDef, &rotated);

    DB_PRINTF("Created line world (%.2f,%.2f)-(%.2f,%.2f) len=%.2f angle=%.2f\r\n", wx1, wy1, wx2, wy2, length, angle * 180.0f / M_PI);

    return body;
}

// ----- Step timing -----
#define BUCKET_US 50
#define BUCKET_COUNT 400 // up to 20ms, anything slower goes in the last bucket
static portMUX_TYPE statsLock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t histogram[BUCKET_COUNT];
static uint32_t statSteps, statTicks, statMaxUs;
static uint64_t statTotalUs;
static int64_t statStartUs;

static void ResetStats()
{
    memset(histogram, 0, sizeof(histogram));
    statSteps = statTicks = statMaxUs = 0;
    statTotalUs = 0;
    statStartUs = esp_timer_get_time();
}

static void RecordStep(uint32_t us)
{
    portENTER_CRITICAL(&statsLock);
    ++histogram[min(us / BUCKET_US, (uint32_t)(BUCKET_COUNT - 1))];
    ++statSteps;
    statTotalUs += us;
    statMaxUs = max(statMaxUs, us);
    portEXIT_CRITICAL(&statsLock);
}

// the time that the given percentage of steps were faster than
static uint32_t Percentile(uint32_t percent)
{
    uint32_t wanted = (uint32_t)((uint64_t)statSteps * percent / 100);
    uint32_t seen = 0;
    for (int i = 0; i < BUCKET_COUNT; ++i)
    {
        seen += histogram[i];
        if (seen > wanted)
            return (i + 1) * BUCKET_US;
    }
    return 0;
}

PhysicsStats physicsGetStats(bool reset)
{
    PhysicsStats stats = {};
    portENTER_CRITICAL(&statsLock);
    stats.seconds = (esp_timer_get_time() - statStartUs) / 1000000.0f;
    stats.ticksPerSec = stats.seconds > 0 ? statTicks / stats.seconds : 0;
    stats.steps = statSteps;
    stats.avgUs = statSteps ? (uint32_t)(statTotalUs / statSteps) : 0;
    stats.p50Us = Percentile(50);
    stats.p95Us = Percentile(95);
    stats.maxUs = statMaxUs;
    stats.stackFree = physicsTaskHandle ? uxTaskGetStackHighWaterMark(physicsTaskHandle) : 0;
    if (reset)
        ResetStats();
    portEXIT_CRITICAL(&statsLock);
    return stats;
}

// ----- Physics task (Core 0) -----
void physicsTask(void *pvParameters)
{
    TickType_t wake = xTaskGetTickCount();
    uint32_t frame = 0;
    while (true)
    {
        // wait until we get the world mutex
        if (xSemaphoreTake(worldMutex, portMAX_DELAY) && !stepping)
        {
            xSemaphoreGive(worldMutex); // no mode is using physics
        }
        else
        {
            // then step the world and release the mutex
            // when running fast, take more steps rather than bigger ones so
            // that marbles don't pass through things. Up to 10% fast is done in
            // one step: the middle of the slider is 127 or 128 and a second step
            // would double the work for no visible difference.
            float scale = TimeScale();
            int steps = (scale > 1.1f) ? 2 : 1;
            float dt = scale / (60.0f * steps);
            for (int i = 0; i < steps; ++i)
            {
                int64_t start = esp_timer_get_time();
                b2World_Step(world, dt, 1);
                RecordStep((uint32_t)(esp_timer_get_time() - start));
                if (physicsStepCallback)
                    physicsStepCallback();
            }
            static float fraction = 0.0f;
            fraction += scale * 1000.0f / 60.0f;
            simMillis += (uint32_t)fraction;
            fraction -= (uint32_t)fraction;
            ++statTicks;
            xSemaphoreGive(worldMutex);
        }

        // Run 60 times a second on a fixed schedule so that the time spent
        // stepping doesn't slow the simulation down. 1000/60 isn't a whole
        // number of milliseconds so the periods go 16, 17, 17.
        TickType_t period = pdMS_TO_TICKS((frame + 1) * 1000 / 60 - frame * 1000 / 60);
        frame = (frame + 1) % 60;
        if (!xTaskDelayUntil(&wake, period))
        {
            // the step took longer than the period. Rest anyway so the idle task
            // can run (or the watchdog resets us) and don't try to catch up.
            vTaskDelay(1);
            wake = xTaskGetTickCount();
        }
    }
}

void physics_enter()
{
    // the mode has built its world, start stepping it
    DB_PRINTLN("Starting physics");
    physicsGetStats(true); // don't mix in the previous mode's timing
    if (xSemaphoreTake(worldMutex, portMAX_DELAY))
    {
        stepping = true;
        xSemaphoreGive(worldMutex);
    }
    if (!physicsTaskHandle)
        physicsTaskHandle = xTaskCreateStaticPinnedToCore(physicsTask, "physicsTask", sizeof(physicsStack), NULL, 1,
                                                          physicsStack, &physicsTaskBuffer, 0);
}

void physics_leave()
{
    if (xSemaphoreTake(worldMutex, portMAX_DELAY))
    {
        stepping = false;
        physicsStepCallback = NULL;
        physicsTimeFactor = 1.0f;
        if (!B2_IS_NULL(world))
            b2DestroyWorld(world);
        world = B2_NULL_ID;
        xSemaphoreGive(worldMutex);
    }
    DB_PRINTLN("Stopped physics");
}

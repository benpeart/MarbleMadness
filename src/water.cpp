// the simulation is all floating point math, build it for speed not size
#pragma GCC optimize("O2")

#include "main.h"
#include "debug.h"
#include "settings.h"
#include "render.h"
#include "water.h"
#include <esp_heap_caps.h>

// A tank of water that rocks back and forth and now and then rolls right over.
//
// This is a small FLIP fluid simulation, not the physics engine. Particles carry
// the water around and a grid with one cell per LED stops it from compressing.
// Distances are in LEDs with y up.

#define PARTICLE_RADIUS 0.3f
#define PARTICLE_COLS 30
#define PARTICLE_ROWS 15 // together these fill a bit less than half the tank
#define PARTICLE_COUNT (PARTICLE_COLS * PARTICLE_ROWS)

#define GRAVITY 30.0f
#define ROCK_ANGLE 0.35f  // radians either side of level
#define ROCK_PERIOD (22.0f / 7.0f)
#define ROCK_SECONDS 22.0f // rock for this long (7 times)...
#define ROLL_SECONDS 8.0f  // ...then turn all the way around

#define SEPARATE_PASSES 1
#define PRESSURE_PASSES 20
#define OVER_RELAXATION 1.9f
#define FLIP_RATIO 0.9f    // 0 is thick and smooth, 1 is lively and noisy
#define REST_DENSITY 3.0f  // particles in a cell full of water
#define MAX_VELOCITY 40.0f

#define STEP_MICROS 16667 // 60 steps a second

// particles are sorted into cells one particle across to find their neighbors
#define HASH_SIZE 32
static_assert(HASH_SIZE * 2 * PARTICLE_RADIUS >= NUM_COLS && HASH_SIZE * 2 * PARTICLE_RADIUS >= NUM_ROWS, "HASH_SIZE too small");

struct Particle
{
    float x, y, vx, vy;
};

// everything is only allocated while the mode is running
struct Tank
{
    Particle particles[PARTICLE_COUNT];

    // velocities are kept on the sides of the cells: u on the left and right,
    // v on the bottom and top. All arrays are indexed [row][column].
    float u[NUM_ROWS][NUM_COLS + 1], v[NUM_ROWS + 1][NUM_COLS];
    float oldU[NUM_ROWS][NUM_COLS + 1], oldV[NUM_ROWS + 1][NUM_COLS];
    float weightU[NUM_ROWS][NUM_COLS + 1], weightV[NUM_ROWS + 1][NUM_COLS];
    float density[NUM_ROWS][NUM_COLS]; // particles around the center of each cell
    bool wet[NUM_ROWS][NUM_COLS];      // does the cell hold any particles

    uint16_t hashStart[HASH_SIZE * HASH_SIZE + 1];
    uint16_t sorted[PARTICLE_COUNT];
};

static Tank *tank = NULL;
static float simTime;
static uint32_t nextStep;

// the four grid points around a position and how much each of them counts
struct Splat
{
    int i, j;
    float w00, w10, w01, w11; // w10 is one column over, w01 one row up
};

// x and y are in the units of an array of the given size
static inline Splat Around(float x, float y, int cols, int rows)
{
    x = constrain(x, 0.0f, (float)(cols - 1));
    y = constrain(y, 0.0f, (float)(rows - 1));
    Splat s;
    s.i = min((int)x, cols - 2);
    s.j = min((int)y, rows - 2);
    float tx = x - s.i;
    float ty = y - s.j;
    s.w00 = (1.0f - tx) * (1.0f - ty);
    s.w10 = tx * (1.0f - ty);
    s.w01 = (1.0f - tx) * ty;
    s.w11 = tx * ty;
    return s;
}

static void KeepInTank(Particle &p)
{
    if (p.x < PARTICLE_RADIUS)
    {
        p.x = PARTICLE_RADIUS;
        p.vx = 0.0f;
    }
    else if (p.x > NUM_COLS - PARTICLE_RADIUS)
    {
        p.x = NUM_COLS - PARTICLE_RADIUS;
        p.vx = 0.0f;
    }
    if (p.y < PARTICLE_RADIUS)
    {
        p.y = PARTICLE_RADIUS;
        p.vy = 0.0f;
    }
    else if (p.y > NUM_ROWS - PARTICLE_RADIUS)
    {
        p.y = NUM_ROWS - PARTICLE_RADIUS;
        p.vy = 0.0f;
    }
}

static void MoveParticles(float dt, float gx, float gy)
{
    for (Particle &p : tank->particles)
    {
        p.vx = constrain(p.vx + gx * dt, -MAX_VELOCITY, MAX_VELOCITY);
        p.vy = constrain(p.vy + gy * dt, -MAX_VELOCITY, MAX_VELOCITY);
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        KeepInTank(p);
    }
}

static inline int HashColumn(float x)
{
    return constrain((int)(x * (1.0f / (2.0f * PARTICLE_RADIUS))), 0, HASH_SIZE - 1);
}

// push apart any particles that overlap, otherwise they clump together
static void SeparateParticles()
{
    // sort the particles by cell: count them, find where each cell ends, then
    // fill each cell from its end so that hashStart finishes at its start
    uint16_t *start = tank->hashStart;
    memset(start, 0, sizeof(tank->hashStart));
    for (const Particle &p : tank->particles)
        ++start[HashColumn(p.y) * HASH_SIZE + HashColumn(p.x)];
    for (int c = 1; c <= HASH_SIZE * HASH_SIZE; ++c)
        start[c] += start[c - 1];
    for (int i = 0; i < PARTICLE_COUNT; ++i)
    {
        const Particle &p = tank->particles[i];
        tank->sorted[--start[HashColumn(p.y) * HASH_SIZE + HashColumn(p.x)]] = i;
    }

    const float apart = 2.0f * PARTICLE_RADIUS;
    for (int pass = 0; pass < SEPARATE_PASSES; ++pass)
    {
        for (int i = 0; i < PARTICLE_COUNT; ++i)
        {
            Particle &p = tank->particles[i];
            int column = HashColumn(p.x);
            int row = HashColumn(p.y);
            int lastColumn = min(column + 1, HASH_SIZE - 1);
            for (int r = max(row - 1, 0); r <= min(row + 1, HASH_SIZE - 1); ++r)
            {
                // the cells in a row are next to each other in the sorted list
                int first = r * HASH_SIZE + max(column - 1, 0);
                int end = start[r * HASH_SIZE + lastColumn + 1];
                for (int k = start[first]; k < end; ++k)
                {
                    int j = tank->sorted[k];
                    if (j <= i)
                        continue; // each pair once
                    Particle &q = tank->particles[j];
                    float dx = q.x - p.x;
                    float dy = q.y - p.y;
                    float distSq = dx * dx + dy * dy;
                    if (distSq >= apart * apart || distSq == 0.0f)
                        continue;
                    float dist = sqrtf(distSq);
                    float push = 0.5f * (apart - dist) / dist;
                    p.x -= dx * push;
                    p.y -= dy * push;
                    q.x += dx * push;
                    q.y += dy * push;
                }
            }
        }
    }

    for (Particle &p : tank->particles)
        KeepInTank(p);
}

static inline void Add(float (*values)[NUM_COLS + 1], float (*weights)[NUM_COLS + 1], const Splat &s, float value)
{
    values[s.j][s.i] += value * s.w00;
    values[s.j][s.i + 1] += value * s.w10;
    values[s.j + 1][s.i] += value * s.w01;
    values[s.j + 1][s.i + 1] += value * s.w11;
    weights[s.j][s.i] += s.w00;
    weights[s.j][s.i + 1] += s.w10;
    weights[s.j + 1][s.i] += s.w01;
    weights[s.j + 1][s.i + 1] += s.w11;
}

static inline void AddV(const Splat &s, float value)
{
    tank->v[s.j][s.i] += value * s.w00;
    tank->v[s.j][s.i + 1] += value * s.w10;
    tank->v[s.j + 1][s.i] += value * s.w01;
    tank->v[s.j + 1][s.i + 1] += value * s.w11;
    tank->weightV[s.j][s.i] += s.w00;
    tank->weightV[s.j][s.i + 1] += s.w10;
    tank->weightV[s.j + 1][s.i] += s.w01;
    tank->weightV[s.j + 1][s.i + 1] += s.w11;
}

// copy the particle velocities onto the grid
static void ParticlesToGrid()
{
    memset(tank->u, 0, sizeof(tank->u));
    memset(tank->v, 0, sizeof(tank->v));
    memset(tank->weightU, 0, sizeof(tank->weightU));
    memset(tank->weightV, 0, sizeof(tank->weightV));
    memset(tank->density, 0, sizeof(tank->density));
    memset(tank->wet, 0, sizeof(tank->wet));

    for (const Particle &p : tank->particles)
    {
        tank->wet[min((int)p.y, NUM_ROWS - 1)][min((int)p.x, NUM_COLS - 1)] = true;

        Add(tank->u, tank->weightU, Around(p.x, p.y - 0.5f, NUM_COLS + 1, NUM_ROWS), p.vx);
        AddV(Around(p.x - 0.5f, p.y, NUM_COLS, NUM_ROWS + 1), p.vy);

        Splat s = Around(p.x - 0.5f, p.y - 0.5f, NUM_COLS, NUM_ROWS);
        tank->density[s.j][s.i] += s.w00;
        tank->density[s.j][s.i + 1] += s.w10;
        tank->density[s.j + 1][s.i] += s.w01;
        tank->density[s.j + 1][s.i + 1] += s.w11;
    }

    // average, and nothing flows through the sides of the tank
    for (int j = 0; j < NUM_ROWS; ++j)
    {
        for (int i = 0; i <= NUM_COLS; ++i)
        {
            if (i == 0 || i == NUM_COLS)
                tank->u[j][i] = 0.0f;
            else if (tank->weightU[j][i] > 0.0f)
                tank->u[j][i] /= tank->weightU[j][i];
        }
    }
    for (int j = 0; j <= NUM_ROWS; ++j)
    {
        for (int i = 0; i < NUM_COLS; ++i)
        {
            if (j == 0 || j == NUM_ROWS)
                tank->v[j][i] = 0.0f;
            else if (tank->weightV[j][i] > 0.0f)
                tank->v[j][i] /= tank->weightV[j][i];
        }
    }

    memcpy(tank->oldU, tank->u, sizeof(tank->u));
    memcpy(tank->oldV, tank->v, sizeof(tank->v));
}

// adjust the grid until as much water flows out of each wet cell as flows in
static void SolvePressure()
{
    // indexed by how many sides are open, to save dividing in the loop
    const float share[5] = {0.0f, OVER_RELAXATION, OVER_RELAXATION / 2, OVER_RELAXATION / 3, OVER_RELAXATION / 4};

    for (int pass = 0; pass < PRESSURE_PASSES; ++pass)
    {
        for (int j = 0; j < NUM_ROWS; ++j)
        {
            for (int i = 0; i < NUM_COLS; ++i)
            {
                if (!tank->wet[j][i])
                    continue;

                // which sides are open
                int left = i > 0, right = i < NUM_COLS - 1;
                int bottom = j > 0, top = j < NUM_ROWS - 1;

                float outflow = tank->u[j][i + 1] - tank->u[j][i] + tank->v[j + 1][i] - tank->v[j][i];
                // push extra water out of crowded cells or the tank slowly shrinks
                float crowding = tank->density[j][i] - REST_DENSITY;
                if (crowding > 0.0f)
                    outflow -= crowding;

                float push = -outflow * share[left + right + bottom + top];
                tank->u[j][i] -= left * push;
                tank->u[j][i + 1] += right * push;
                tank->v[j][i] -= bottom * push;
                tank->v[j + 1][i] += top * push;
            }
        }
    }
}

// Get a particle's new velocity from the grid, using only the sides of cells
// that have water next to them. FLIP adds the grid's change to the particle's
// velocity, PIC replaces it with the grid's, a mix of the two works best.
static void GridToParticles()
{
    for (Particle &p : tank->particles)
    {
        {
            Splat s = Around(p.x, p.y - 0.5f, NUM_COLS + 1, NUM_ROWS);
            const float weights[4] = {s.w00, s.w10, s.w01, s.w11};
            float total = 0.0f, pic = 0.0f, change = 0.0f;
            for (int n = 0; n < 4; ++n)
            {
                int i = s.i + (n & 1), j = s.j + (n >> 1);
                if (!((i > 0 && tank->wet[j][i - 1]) || (i < NUM_COLS && tank->wet[j][i])))
                    continue;
                total += weights[n];
                pic += weights[n] * tank->u[j][i];
                change += weights[n] * (tank->u[j][i] - tank->oldU[j][i]);
            }
            if (total > 0.0f)
            {
                float inverse = 1.0f / total;
                p.vx = (1.0f - FLIP_RATIO) * pic * inverse + FLIP_RATIO * (p.vx + change * inverse);
            }
        }
        {
            Splat s = Around(p.x - 0.5f, p.y, NUM_COLS, NUM_ROWS + 1);
            const float weights[4] = {s.w00, s.w10, s.w01, s.w11};
            float total = 0.0f, pic = 0.0f, change = 0.0f;
            for (int n = 0; n < 4; ++n)
            {
                int i = s.i + (n & 1), j = s.j + (n >> 1);
                if (!((j > 0 && tank->wet[j - 1][i]) || (j < NUM_ROWS && tank->wet[j][i])))
                    continue;
                total += weights[n];
                pic += weights[n] * tank->v[j][i];
                change += weights[n] * (tank->v[j][i] - tank->oldV[j][i]);
            }
            if (total > 0.0f)
            {
                float inverse = 1.0f / total;
                p.vy = (1.0f - FLIP_RATIO) * pic * inverse + FLIP_RATIO * (p.vy + change * inverse);
            }
        }
    }
}

static void Step(float dt)
{
    // rock the tank, then turn it all the way around, over and over
    simTime = fmodf(simTime + dt, ROCK_SECONDS + ROLL_SECONDS);
    float angle = (simTime < ROCK_SECONDS)
                      ? ROCK_ANGLE * sinf(simTime * (TWO_PI / ROCK_PERIOD))
                      : (simTime - ROCK_SECONDS) * (TWO_PI / ROLL_SECONDS);

    MoveParticles(dt, GRAVITY * sinf(angle), -GRAVITY * cosf(angle));
    SeparateParticles();
    ParticlesToGrid();
    SolvePressure();
    GridToParticles();
}

static void Draw()
{
    for (int j = 0; j < NUM_ROWS; ++j)
    {
        for (int i = 0; i < NUM_COLS; ++i)
        {
            CRGB color = CRGB::Black;

            // how full the cell is, ignoring stray drops
            float level = (tank->density[j][i] / REST_DENSITY - 0.2f) / 0.6f;
            if (level > 0.0f)
            {
                // deep blue, turning pale where the water moves fast
                float u = 0.5f * (tank->u[j][i] + tank->u[j][i + 1]);
                float v = 0.5f * (tank->v[j][i] + tank->v[j + 1][i]);
                float foam = constrain((sqrtf(u * u + v * v) - 8.0f) / 12.0f, 0.0f, 1.0f);
                color = blend(CRGB(0, 30, 255), CRGB(120, 210, 255), (uint8_t)(foam * 255.0f));

                // pick out the surface
                if (j < NUM_ROWS - 1 && tank->density[j + 1][i] < 0.4f * REST_DENSITY)
                    color = blend(color, CRGB(0, 200, 255), 128);

                color.nscale8(40 + (uint8_t)(215.0f * min(level, 1.0f)));
            }
            leds[XY(i, NUM_ROWS - 1 - j)] = color;
        }
    }
    leds_dirty = true;
}

void water_enter()
{
    DB_PRINTLN("Entering Water mode");
    tank = (Tank *)heap_caps_malloc(sizeof(Tank), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!tank) // slower, but better than nothing
        tank = (Tank *)malloc(sizeof(Tank));
    if (!tank)
    {
        DB_PRINTLN("ERROR: not enough memory for the water");
        return;
    }
    memset(tank, 0, sizeof(Tank));

    // start as a settled block in the bottom of the tank
    for (int row = 0; row < PARTICLE_ROWS; ++row)
    {
        for (int column = 0; column < PARTICLE_COLS; ++column)
        {
            Particle &p = tank->particles[row * PARTICLE_COLS + column];
            p.x = PARTICLE_RADIUS * (1 + 2 * column + (row & 1));
            p.y = PARTICLE_RADIUS * (1 + 1.732f * row);
        }
    }

    simTime = 0.0f;
    nextStep = micros();
}

void water_leave()
{
    free(tank);
    tank = NULL;
}

void water_loop()
{
    uint32_t now = micros();
    if (!tank || (int32_t)(now - nextStep) < 0)
        return;

    nextStep += STEP_MICROS;
    if ((int32_t)(now - nextStep) > 0)
        nextStep = now + STEP_MICROS; // fell behind, don't rush to catch up

    // the speed setting changes how much time passes in each step. When running
    // fast take two smaller steps so that the water stays stable.
    float scale = speedScale();
    int steps = (scale > 1.1f) ? 2 : 1;
    for (int i = 0; i < steps; ++i)
        Step(scale / (60.0f * steps));

    Draw();
}

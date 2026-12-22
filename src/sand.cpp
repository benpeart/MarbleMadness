#include "main.h"
#include "debug.h"
#include "settings.h"
#include "render.h"
#include "sand.h"

// Sand pours from a swinging spout and piles up on the floor and on a few ledges.
// When enough has fallen the ledges vanish and a hole opens in the floor to drain
// it away, then it starts again with new ledges. This is a simple grid of cells,
// not the physics engine: each grain is one LED.

#define STEPS_PER_SEC 12 // with the speed slider in the middle, a grain falls one LED per step
#define FULL_GRAINS 170  // stop pouring after this many grains
#define LEDGE_COUNT 3
#define SETTLE_STEPS 45  // pause between pouring and draining
#define STUCK_STEPS 10   // nothing has moved for this long, so open the whole floor
#define EMPTY_STEPS 30   // pause on the empty screen

// cell values
#define EMPTY 0
#define LEDGE 1
#define FIRST_HUE 2 // from here up the cell holds a grain and the value is its hue

static uint8_t grid[NUM_ROWS][NUM_COLS]; // row 0 is the top of the display

enum Phase
{
    POURING,
    SETTLING,
    DRAINING, // through the hole
    DUMPING,  // through the whole floor
    RESTING
};
static Phase phase;
static int grains;         // how many are on the screen
static int timer;          // steps spent waiting in the current phase
static uint32_t stepCount;
static uint8_t hue;        // of the next grain
static uint32_t nextStep;  // micros() when the next step is due

static void BuildLedges()
{
    // one ledge at each of these heights, somewhere random
    const int rows[LEDGE_COUNT] = {6, 10, 14};
    for (int i = 0; i < LEDGE_COUNT; ++i)
    {
        int length = random8(3, 7);
        int x = random8(1, NUM_COLS - length);
        for (int j = 0; j < length; ++j)
            grid[rows[i]][x + j] = LEDGE;
    }
}

static void RemoveLedges()
{
    for (int y = 0; y < NUM_ROWS; ++y)
        for (int x = 0; x < NUM_COLS; ++x)
            if (grid[y][x] == LEDGE)
                grid[y][x] = EMPTY;
}

static bool IsFree(int x, int y)
{
    return x >= 0 && x < NUM_COLS && grid[y][x] == EMPTY;
}

// move every grain down by one if it can, returns how many moved
static int Fall()
{
    int moved = 0;
    // alternate the direction so that piles don't lean to one side
    bool leftFirst = stepCount & 1;

    // bottom up so that a grain only moves once
    for (int y = NUM_ROWS - 2; y >= 0; --y)
    {
        for (int i = 0; i < NUM_COLS; ++i)
        {
            int x = leftFirst ? i : NUM_COLS - 1 - i;
            if (grid[y][x] < FIRST_HUE)
                continue;

            int to = x;
            if (!IsFree(x, y + 1))
            {
                // blocked, try to slide off to one side or the other
                int side = random8(2) ? 1 : -1;
                if (IsFree(x + side, y + 1))
                    to = x + side;
                else if (IsFree(x - side, y + 1))
                    to = x - side;
                else
                    continue;
            }
            grid[y + 1][to] = grid[y][x];
            grid[y][x] = EMPTY;
            ++moved;
        }
    }
    return moved;
}

// let the grains in the bottom row between two columns drop out of the display
static int Drain(int first, int last)
{
    int drained = 0;
    for (int x = first; x <= last; ++x)
    {
        if (grid[NUM_ROWS - 1][x] >= FIRST_HUE)
        {
            grid[NUM_ROWS - 1][x] = EMPTY;
            --grains;
            ++drained;
        }
    }
    return drained;
}

static void Step()
{
    ++stepCount;

    // drain first so that the grains above fall into the gap in the same step
    int moved = 0;
    if (phase == DRAINING)
        moved = Drain(NUM_COLS / 2 - 1, NUM_COLS / 2 + 1);
    else if (phase == DUMPING)
        moved = Drain(0, NUM_COLS - 1);
    moved += Fall();

    switch (phase)
    {
    case POURING:
    {
        // the spout swings from side to side
        int x = NUM_COLS / 2 + (int)lroundf(6.0f * sinf(stepCount * 0.045f));
        if (grains >= FULL_GRAINS || grid[0][x] != EMPTY) // enough, or piled to the top
        {
            phase = SETTLING;
            timer = 0;
        }
        else
        {
            grid[0][x] = hue;
            ++grains;
            // slowly change colour so that the layers show
            hue = (hue == 255) ? FIRST_HUE : hue + 1;
        }
        break;
    }

    case SETTLING:
        if (++timer >= SETTLE_STEPS)
        {
            RemoveLedges(); // sand resting on them avalanches down
            phase = DRAINING;
            timer = 0;
        }
        break;

    case DRAINING:
        // the hole leaves a slope of sand on each side
        timer = moved ? 0 : timer + 1;
        if (timer >= STUCK_STEPS)
            phase = DUMPING;
        break;

    case DUMPING:
        if (grains == 0)
        {
            phase = RESTING;
            timer = 0;
        }
        break;

    case RESTING:
        if (++timer >= EMPTY_STEPS)
        {
            BuildLedges();
            phase = POURING;
        }
        break;
    }
}

static void Draw()
{
    for (int y = 0; y < NUM_ROWS; ++y)
    {
        for (int x = 0; x < NUM_COLS; ++x)
        {
            CRGB color = CRGB::Black;
            if (grid[y][x] == LEDGE)
                color = CRGB(0x161616);
            else if (grid[y][x] >= FIRST_HUE)
                color = CHSV(grid[y][x], 230, 255);
            leds[XY(x, y)] = color;
        }
    }
    leds_dirty = true;
}

void sand_enter()
{
    DB_PRINTLN("Entering Falling Sand mode");
    memset(grid, EMPTY, sizeof(grid));
    BuildLedges();
    phase = POURING;
    grains = timer = 0;
    stepCount = 0;
    hue = random8(FIRST_HUE, 255);
    nextStep = micros();
}

void sand_loop()
{
    uint32_t now = micros();
    if ((int32_t)(now - nextStep) < 0)
        return;

    // the speed slider sets how often the sand moves
    uint32_t interval = (uint32_t)(1000000.0f / (STEPS_PER_SEC * speedScale()));
    nextStep += interval;
    if ((int32_t)(now - nextStep) > 0)
        nextStep = now + interval; // fell behind, don't rush to catch up

    Step();
    Draw();
}

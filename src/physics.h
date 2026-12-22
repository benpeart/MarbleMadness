#ifndef PHYSICS_H
#define PHYSICS_H

#include <Arduino.h>

// ----- Box2D (full version) -----
// You have to edit constants.h and set B2_MAX_WORLDS to 1 for it to run on an ESP32
#include <box2d/box2d.h>

// Before modifying anything in the physics world, you must take the mutex
// and release it when done
extern b2WorldId world;
extern SemaphoreHandle_t worldMutex;

// helper functions
b2BodyId CreateWall(float x, float y, float w, float h);
b2BodyId CreateCircle(float x, float y, float r, float friction = 0.3f, float restitution = 0.85f, b2BodyType type = b2_dynamicBody);

// Create a thin box (polygon) between two points (world coords: bottom-left is 0,0)
b2BodyId CreateLine(float x1, float y1, float x2, float y2, float thickness = 0.9f, float friction = 0.0f, float restitution = 0.0f);

// optional, called by the physics task after each step while it holds the mutex.
// physics_leave() clears it.
extern void (*physicsStepCallback)(void);

// Lets a mode run the whole simulation slower or faster than the speed setting
// alone would. Set it when entering the mode, physics_leave() puts it back to 1.
extern float physicsTimeFactor;

// The simulation's clock. The speed setting controls how fast it and the marbles run. Use it instead of millis() for game timing so that
// timers keep pace with the marbles.
uint32_t physicsMillis();

// How long the physics steps have been taking, reported by /api/perf
struct PhysicsStats
{
    float seconds;    // length of the measuring window
    float ticksPerSec; // times per second the task ran, the target is 60
    uint32_t steps;   // calls to b2World_Step()
    uint32_t avgUs;   // time per b2World_Step() call
    uint32_t p50Us;
    uint32_t p95Us;
    uint32_t maxUs;
    uint32_t stackFree; // bytes of the physics task's stack never used
};
// get the statistics since the last reset, and optionally start a new window
PhysicsStats physicsGetStats(bool reset);

void physics_enter();
void physics_leave();

#endif // PHYSICS_H

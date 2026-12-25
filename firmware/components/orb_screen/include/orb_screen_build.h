#pragma once
#include "orb_screen.h"
#include "orb_build.h"

/* A create callback may enumerate stable chunks on every invocation. Only the
 * next chunk executes; locals are recomputed, object handles live in screen
 * state. Keep non-repeatable effects inside chunks. This uses ordinary C
 * calls, without retaining a stack or a borrowed model between UI slots.
 * Updates do not enter this path. Outside a budget scope create still drains
 * exactly the same chunks synchronously (tools and deterministic previews). */
/* Framework-owned recipe cursor for kit/legacy helpers. Only create callbacks
 * receive a cursor; update paths retain their existing synchronous semantics. */
orb_build_plan_t *orb_screen_build_plan(orb_screen_instance_t *);
/* Initialize projection/feedback once, before any recipe can yield. */
bool orb_screen_build_first(orb_screen_instance_t *);
int orb_screen_build_chunk(orb_screen_instance_t *, unsigned ordinal, unsigned units);
void orb_screen_build_defer(orb_screen_instance_t *);
/* Structural restores schedule the same recipe cursor as create. The caller
 * applies context now; completion retries restore only after the recipe ends. */
void orb_screen_restore_rebuild(orb_screen_instance_t *, void (*build)(orb_screen_instance_t *));
void orb_screen_restore_defer(orb_screen_instance_t *);
bool orb_screen_restore_pending(const orb_screen_instance_t *);
bool orb_screen_build_pending(const orb_screen_instance_t *);
int orb_screen_build_resume(orb_screen_instance_t *);

/* ordinal starts at zero in each create invocation, including inside loops.
 * The body is skipped for completed chunks and returns success on a yield;
 * the framework distinguishes pending construction from a finished create. */
#define ORB_SCREEN_BUILD(instance, ordinal, units) \
    for (int orb_chunk = orb_screen_build_chunk(instance, ++(ordinal), units); orb_chunk; orb_chunk = 0) \
        if (orb_chunk < 0) return true; else

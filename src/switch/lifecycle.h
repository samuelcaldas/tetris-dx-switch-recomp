/**
 * @file lifecycle.h
 * @brief Pure, host-testable lifecycle state machine (SPEC-008).
 *
 * The libnx applet hooks (in platform_switch.cpp) translate OS events into
 * these transitions; the state machine itself has no OS dependency so the
 * host can test the sleep/resume/exit logic.
 *
 *   RUNNING --focus lost--> SUSPENDED (save flush requested)
 *   SUSPENDED --resume--> RUNNING (frame-pacing clock reset)
 *   any --exit request--> EXIT_REQUESTED
 *
 * Sleep on the Switch is observed as focus loss: with
 * AppletFocusHandlingMode_SuspendHomeSleep the process is suspended when
 * HOME is opened or the console sleeps, and AppletHookType_OnResume fires
 * on wake. The flush must happen in the focus-loss hook, before the
 * process is frozen.
 */

#ifndef TETRISDX_LIFECYCLE_SWITCH_H
#define TETRISDX_LIFECYCLE_SWITCH_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SwitchLifecycleState {
    SWITCH_LIFECYCLE_RUNNING = 0,
    SWITCH_LIFECYCLE_SUSPENDED = 1,
    SWITCH_LIFECYCLE_EXIT_REQUESTED = 2,
} SwitchLifecycleState;

typedef struct SwitchLifecycle {
    SwitchLifecycleState state;
    int save_flush_requested; /* 1 until consumed by take_flush_request() */
    int pacing_reset_requested; /* 1 until consumed: vsync clock must restart */
} SwitchLifecycle;

static inline void switch_lifecycle_init(SwitchLifecycle* lc) {
    if (!lc) return;
    lc->state = SWITCH_LIFECYCLE_RUNNING;
    lc->save_flush_requested = 0;
    lc->pacing_reset_requested = 0;
}

/** Focus lost / sleep: suspend the game clock and request a save flush. */
static inline void switch_lifecycle_on_focus_lost(SwitchLifecycle* lc) {
    if (!lc || lc->state == SWITCH_LIFECYCLE_EXIT_REQUESTED) return;
    lc->state = SWITCH_LIFECYCLE_SUSPENDED;
    lc->save_flush_requested = 1;
}

/** Wake / resume: back to running; the pacing clock must be reset so the
 * first frame after wake does not try to "catch up" the sleep time. */
static inline void switch_lifecycle_on_resume(SwitchLifecycle* lc) {
    if (!lc || lc->state == SWITCH_LIFECYCLE_EXIT_REQUESTED) return;
    lc->state = SWITCH_LIFECYCLE_RUNNING;
    lc->pacing_reset_requested = 1;
}

/** HOME / system exit request. */
static inline void switch_lifecycle_on_exit_request(SwitchLifecycle* lc) {
    if (!lc) return;
    lc->state = SWITCH_LIFECYCLE_EXIT_REQUESTED;
    lc->save_flush_requested = 1;
}

static inline int switch_lifecycle_is_suspended(const SwitchLifecycle* lc) {
    return lc && lc->state == SWITCH_LIFECYCLE_SUSPENDED;
}

static inline int switch_lifecycle_should_exit(const SwitchLifecycle* lc) {
    return lc && lc->state == SWITCH_LIFECYCLE_EXIT_REQUESTED;
}

/** Returns 1 once per flush request (clears the flag). */
static inline int switch_lifecycle_take_flush_request(SwitchLifecycle* lc) {
    if (!lc || !lc->save_flush_requested) return 0;
    lc->save_flush_requested = 0;
    return 1;
}

/** Returns 1 once per resume (clears the flag). */
static inline int switch_lifecycle_take_pacing_reset(SwitchLifecycle* lc) {
    if (!lc || !lc->pacing_reset_requested) return 0;
    lc->pacing_reset_requested = 0;
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_LIFECYCLE_SWITCH_H */

#ifndef TRACY_H
#define TRACY_H

#ifdef TRACY_ENABLE
#define TRACY_FN(...) __VA_ARGS__
#else
#define TRACY_FN(...) // noop
#endif                // TRACY_ENABLE

#ifdef TRACY_ENABLE
#include <tracy/TracyC.h>
#endif // TRACY_ENABLE

#define TRACY_WHEN_CONNECTED(fn) TRACY_FN(if (TracyCIsConnected){fn})

/**
 * Frame
 */

#define TRACY_MARK_FRAME TRACY_FN(TracyCFrameMark)

#define TRACY_RESCHEDULE TRACY_FN(TracyCFrameMark)

/**
 * Messaging
 *
 * Formatting runs only while a profiler is connected; the client is built with
 * TRACY_ON_DEMAND, so a disconnected message would be discarded anyway.
 */

#define TRACY_MESSAGE(...)                                                                                             \
  TRACY_FN(if (TracyCIsConnected) {                                                                                    \
    int len = snprintf(NULL, 0, __VA_ARGS__) + 1;                                                                      \
    char str[len];                                                                                                     \
    snprintf(str, len, __VA_ARGS__);                                                                                   \
    TracyCMessage(str, len);                                                                                           \
  })
#define TRACY_MESSAGE_COLOR(color, ...)                                                                                \
  TRACY_FN(if (TracyCIsConnected) {                                                                                    \
    int len = snprintf(NULL, 0, __VA_ARGS__) + 1;                                                                      \
    char str[len];                                                                                                     \
    snprintf(str, len, __VA_ARGS__);                                                                                   \
    TracyCMessageC(str, len, color);                                                                                   \
  })
#define TRACY_MESSAGE_ERROR(...) TRACY_FN(TRACY_MESSAGE_COLOR(0xFF0000, __VA_ARGS__))

/**
 * Zone
 */

#define TRACY_ZONE_START TRACY_FN(TracyCZone(ctx, true))
#define TRACY_ZONE_START_N(name) TRACY_FN(TracyCZoneN(ctx, name, true))
#define TRACY_ZONE_END TRACY_FN(TracyCZoneEnd(ctx);)
#define TRACY_ZONE_END_FAIL TRACY_FN(TRACY_ZONE_TEXT_f("Fail On Line: %d", __LINE__) TracyCZoneEnd(ctx);)

/**
 * Zone Helpers
 *
 * The formatting variants run only for an active zone, which TRACY_ON_DEMAND
 * makes false while no profiler is connected, so a draw pays no snprintf then.
 */

#define TRACY_ZONE_TEXT(txt, size) TRACY_FN(TracyCZoneText(ctx, txt, size);)
#define TRACY_ZONE_TEXT_f(...)                                                                                         \
  TRACY_FN(if (ctx.active) {                                                                                           \
    int len = snprintf(NULL, 0, __VA_ARGS__) + 1;                                                                      \
    char str[len];                                                                                                     \
    snprintf(str, len, __VA_ARGS__);                                                                                   \
    TracyCZoneText(ctx, str, len);                                                                                     \
  })
#define TRACY_ZONE_NAME(txt, size) TRACY_FN(TracyCZoneName(ctx, txt, size);)
#define TRACY_ZONE_NAME_f(...)                                                                                         \
  TRACY_FN(if (ctx.active) {                                                                                           \
    int len = snprintf(NULL, 0, __VA_ARGS__) + 1;                                                                      \
    char str[len];                                                                                                     \
    snprintf(str, len, __VA_ARGS__);                                                                                   \
    TracyCZoneName(ctx, str, len);                                                                                     \
  })
#define TRACY_ZONE_COLOR(color) TRACY_FN(TracyCZoneColor(ctx, color);)
#define TRACY_ZONE_VALUE(value) TRACY_FN(TracyCZoneValue(ctx, value);)

/**
 * GPU Zone (Vulkan GPU zones are currently no-ops; CPU zones remain active)
 */

#define TRACY_GPU_ZONE_START_NAME(renderer, name) // noop
#define TRACY_GPU_ZONE_START(renderer)            // noop
#define TRACY_GPU_ZONE_END                        // noop
#define TRACY_GPU_ZONE_COLLECT(renderer)          // noop

/**
 * GPU Context
 */

#define TRACY_GPU_CONTEXT_NEW(renderer) NULL
#define TRACY_GPU_CONTEXT_DESTROY(tracy_data) // noop

/**
 * GPU/CPU Zones Helpers
 */

#define TRACY_BOTH_ZONES_START(renderer) TRACY_FN(TRACY_ZONE_START TRACY_GPU_ZONE_START(renderer))
#define TRACY_BOTH_ZONES_END TRACY_FN(TRACY_ZONE_END TRACY_GPU_ZONE_END)
#define TRACY_BOTH_ZONES_END_FAIL TRACY_FN(TRACY_ZONE_END_FAIL TRACY_GPU_ZONE_END)

#endif // !TRACY_H

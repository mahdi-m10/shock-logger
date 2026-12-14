#pragma once
// Push-button debounce (L6): a press is the first edge after at least
// quiet_us with no edges, while the line had settled high (released, with
// a pull-up).
//
// Contacts bounce in bursts of edges a few ms apart, so only the first edge
// of a press is accepted. This needs an interrupt on both edges, so every
// bounce restarts the quiet time.
//
// The direction of that first edge comes from the level the line settled at
// before it, not from a read in the ISR: by the time the ISR reads the pin,
// a bouncing contact may already have flipped back. Reading low at the start
// of a release would count as a second press. The settled level is reliable:
// the last ISR of a burst runs after its last edge, because the GPIO driver
// clears the edge flag before calling the handler.
//
// Header-only and always inlined: the button ISR keeps it in IRAM, and the
// laptop unit tests (test/test_debounce) include it directly.

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t last_edge_us;   // time of the latest edge, accepted or not
    bool    seen;           // false until the first edge
    bool    low;            // level read at the latest edge; starts high (released)
} debounce_t;

// Call on every edge. low_now: the line reads low now. Returns true if this
// edge is a new press.
static inline __attribute__((always_inline))
bool debounce_edge(debounce_t *d, bool low_now, int64_t now_us, int64_t quiet_us)
{
    bool quiet = !d->seen || (now_us - d->last_edge_us) >= quiet_us;
    bool press = quiet && !d->low;   // was settled high, so this edge takes it low
    d->last_edge_us = now_us;
    d->seen = true;
    d->low = low_now;
    return press;
}

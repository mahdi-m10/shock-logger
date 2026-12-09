#pragma once
// Static ring buffer of the last PRE_SAMPLES samples
#include "shared.h"

void ringbuf_push(const sample_t *s);
// Copy the buffered history, oldest first, into out[0..PRE_SAMPLES-1].
void ringbuf_snapshot(sample_t *out);

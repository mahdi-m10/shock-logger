// Static ring buffer. No allocation at run time.
#include "ringbuf.h"

static sample_t buf[PRE_SAMPLES];
static int head;

void ringbuf_push(const sample_t *s)
{
    buf[head] = *s;
    head = (head + 1) % PRE_SAMPLES;
}

void ringbuf_snapshot(sample_t *out)
{
    for (int i = 0; i < PRE_SAMPLES; i++)
        out[i] = buf[(head + i) % PRE_SAMPLES];   // oldest first
}

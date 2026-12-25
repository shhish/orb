#include "orb_game_exchange.h"
#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>

#define WORDS 256
#define POSES 200000u
static struct {
    game_exchange_t box;
    uint32_t slots[3][WORDS];
    atomic_bool done;
} s_mailbox;

static void *produce(void *context)
{
    (void)context;
    for (uint32_t pose = 1; pose <= POSES; ++pose) {
        uint32_t *slot = s_mailbox.slots[s_mailbox.box.producer];
        for (unsigned i = 0; i < WORDS; ++i) slot[i] = pose ^ (i * 0x9e3779b9u);
        game_exchange_publish(&s_mailbox.box);
        if (pose % 127 == 0) sched_yield();
    }
    atomic_store(&s_mailbox.done, true);
    return NULL;
}
int main(void)
{
    game_exchange_init(&s_mailbox.box);
    /* Publish an initial complete pose before allowing a consumer. */
    for (unsigned i = 0; i < WORDS; ++i)
        s_mailbox.slots[s_mailbox.box.producer][i] = i * 0x9e3779b9u;
    game_exchange_publish(&s_mailbox.box);
    pthread_t writer;
    assert(pthread_create(&writer, NULL, produce, NULL) == 0);
    uint32_t previous = 0;
    unsigned reads = 0;
    do {
        const uint32_t *pose = s_mailbox.slots[game_exchange_read(&s_mailbox.box)];
        uint32_t sequence = pose[0];
        assert(sequence >= previous);
        for (unsigned i = 0; i < WORDS; ++i) assert(pose[i] == (sequence ^ (i * 0x9e3779b9u)));
        previous = sequence;
        if (++reads % 17 == 0) sched_yield();
    } while (!atomic_load(&s_mailbox.done));
    assert(pthread_join(writer, NULL) == 0);
    const uint32_t *final = s_mailbox.slots[game_exchange_read(&s_mailbox.box)];
    assert(final[0] == POSES);
    printf("mailbox: %u publications, %u coherent reads; newest final pose; no retries on reader\n", POSES, reads);
    return 0;
}

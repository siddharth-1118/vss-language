#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#include "pqc.h"
#include "argon2id.h"

#define NUM_THREADS 8
#define ITERS 20

typedef struct {
    int tid;
    uint8_t sample[32];
} thread_arg_t;

static void *worker_fn(void *arg) {
    thread_arg_t *t = (thread_arg_t *)arg;
    for (int i = 0; i < ITERS; i++) {
        uint8_t buf[32];
        assert(vss_csprng(buf, sizeof(buf)));
        if (i == 0) memcpy(t->sample, buf, 32);
    }
    char phc[VSS_ARGON2ID_PHC_MAX_LEN];
    assert(vss_argon2id_hash_password("thread-pw", 9, 8192, 1, 1, phc, sizeof(phc)));
    assert(vss_argon2id_verify_password("thread-pw", 9, phc));
    assert(!vss_argon2id_verify_password("wrong-pw", 8, phc));
    return NULL;
}

int main(void) {
    /* 1. Concurrency test */
    pthread_t th[NUM_THREADS];
    thread_arg_t args[NUM_THREADS];
    for (int i = 0; i < NUM_THREADS; i++) {
        args[i].tid = i;
        assert(pthread_create(&th[i], NULL, worker_fn, &args[i]) == 0);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        assert(pthread_join(th[i], NULL) == 0);
    }
    for (int i = 0; i < NUM_THREADS; i++) {
        for (int j = i + 1; j < NUM_THREADS; j++) {
            assert(memcmp(args[i].sample, args[j].sample, 32) != 0);
        }
    }
    printf("[PASS] 8-thread concurrent CSPRNG + Argon2id hash/verify\n");

    /* 2. Bounds & memory-failure / invalid-input checks */
    assert(vss_csprng(NULL, 0) == true);
    assert(vss_csprng(NULL, 32) == false);
    uint8_t out[32];
    assert(!vss_argon2id_raw((const uint8_t *)"pw", 2, (const uint8_t *)"short", 5, NULL, 0, NULL, 0, 1, 32, 1, out, 32));
    assert(!vss_argon2id_raw((const uint8_t *)"pw", 2, (const uint8_t *)"12345678", 8, NULL, 0, NULL, 0, 0, 32, 1, out, 32));
    assert(!vss_argon2id_raw((const uint8_t *)"pw", 2, (const uint8_t *)"12345678", 8, NULL, 0, NULL, 0, 1, 4, 1, out, 32));
    assert(!vss_argon2id_raw((const uint8_t *)"pw", 2, (const uint8_t *)"12345678", 8, NULL, 0, NULL, 0, 1, 32, 1, out, 2));
    assert(!vss_mlkem_keygen(999, out, out));
    assert(!vss_mldsa_keygen(999, out, out));
    assert(!vss_slhdsa_keygen((VSS_SlhDsaParam)99, out, out));
    assert(!vss_hybrid_kem_keygen(NULL, NULL));
    assert(!vss_hybrid_kem_encaps(NULL, NULL, NULL));
    assert(!vss_hybrid_kem_decaps(NULL, NULL, NULL));
    printf("[PASS] Bounds & invalid-input failure behavior\n");
    return 0;
}

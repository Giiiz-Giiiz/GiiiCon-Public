#include "giii/core/handle.h"
#include "giii_test.h"

static giii_handle_slot_t slots[4];
static giii_htable_t t;

static void test_alloc_get_free(void)
{
    giii_htable_init(&t, slots, 4);
    int obj = 7;
    giii_handle_t h;
    CHECK(giii_htable_alloc(&t, GIII_HTYPE_FILE, 1, &obj, &h) == GIII_OK);
    CHECK(h != GIII_HANDLE_INVALID);
    void *out = NULL;
    CHECK(giii_htable_get(&t, h, GIII_HTYPE_FILE, 1, &out) == GIII_OK && out == &obj);
    CHECK(giii_htable_free(&t, h, 1) == GIII_OK);
    CHECK(giii_htable_get(&t, h, GIII_HTYPE_FILE, 1, &out) == GIII_ERR_STALE_HANDLE);
    CHECK(t.used == 0);
}

static void test_reused_slot_rejects_old_handle(void)
{
    giii_htable_init(&t, slots, 1);
    giii_handle_t a, b;
    giii_htable_alloc(&t, GIII_HTYPE_FILE, 1, NULL, &a);
    giii_htable_free(&t, a, 1);
    giii_htable_alloc(&t, GIII_HTYPE_FILE, 1, NULL, &b);
    CHECK(a != b);
    CHECK(giii_htable_get(&t, a, GIII_HTYPE_FILE, 1, NULL) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_htable_get(&t, b, GIII_HTYPE_FILE, 1, NULL) == GIII_OK);
}

static void test_forged_wrong_type_and_other_owner(void)
{
    giii_htable_init(&t, slots, 4);
    giii_handle_t h;
    giii_htable_alloc(&t, GIII_HTYPE_FILE, 1, NULL, &h);
    CHECK(giii_htable_get(&t, h, GIII_HTYPE_SOCKET, 1, NULL) == GIII_ERR_INVALID_ARG);
    CHECK(giii_htable_get(&t, h, GIII_HTYPE_FILE, 2, NULL) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_htable_free(&t, h, 2) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_htable_get(&t, h, GIII_HTYPE_FILE, GIII_OWNER_OS, NULL) == GIII_OK);
    CHECK(giii_htable_get(&t, 0xffffffffu, GIII_HTYPE_ANY, 1, NULL) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_htable_get(&t, h + 1, GIII_HTYPE_ANY, 1, NULL) == GIII_ERR_STALE_HANDLE);
    CHECK(giii_htable_get(&t, h ^ (1u << 16), GIII_HTYPE_ANY, 1, NULL) == GIII_ERR_STALE_HANDLE);
}

static int revoked;
static void on_revoke(void *ctx, giii_handle_t h, uint8_t type, void *object)
{
    (void)ctx;
    (void)h;
    (void)type;
    (void)object;
    revoked++;
}

static void test_revoke_owner_and_exhaustion(void)
{
    giii_htable_init(&t, slots, 4);
    giii_handle_t h;
    for (int i = 0; i < 3; i++) {
        giii_htable_alloc(&t, GIII_HTYPE_TIMER, 5, NULL, &h);
    }
    giii_htable_alloc(&t, GIII_HTYPE_TIMER, 6, NULL, &h);
    CHECK(giii_htable_alloc(&t, GIII_HTYPE_TIMER, 6, NULL, &h) == GIII_ERR_NO_MEM);
    CHECK(giii_htable_count_owner(&t, 5, GIII_HTYPE_ANY) == 3);
    revoked = 0;
    CHECK(giii_htable_revoke_owner(&t, 5, on_revoke, NULL) == 3);
    CHECK(revoked == 3 && t.used == 1 && t.high_water == 4);
    CHECK(giii_htable_alloc(&t, GIII_HTYPE_ANY, 6, NULL, &h) == GIII_ERR_INVALID_ARG);
}

int main(void)
{
    RUN(test_alloc_get_free);
    RUN(test_reused_slot_rejects_old_handle);
    RUN(test_forged_wrong_type_and_other_owner);
    RUN(test_revoke_owner_and_exhaustion);
    TEST_EXIT();
}

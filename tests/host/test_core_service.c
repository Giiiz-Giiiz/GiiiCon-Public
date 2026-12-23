#include "giii/core/service.h"
#include "giii_test.h"

typedef struct {
    giii_service_header_t hdr;
    int (*ping)(void);
    int (*added_in_1_1)(void);
} demo_ops_t;

static int ping(void)
{
    return 42;
}

static const demo_ops_t ops = {
    .hdr = {.struct_size = sizeof(demo_ops_t), .major = 1, .minor = 1},
    .ping = ping,
};

static giii_service_desc_t items[4];
static giii_registry_t reg;
static int exits;
static void on_exit_hook(void *ctx, giii_owner_t o)
{
    (void)ctx;
    (void)o;
    exits++;
}

static void test_version_checks(void)
{
    giii_registry_init(&reg, items, 4);
    giii_service_desc_t d = {.name = "giii.demo", .ops = &ops.hdr, .on_owner_exit = on_exit_hook};
    CHECK(giii_registry_add(&reg, &d) == GIII_OK);
    CHECK(giii_registry_add(&reg, &d) == GIII_ERR_EXISTS);
    const giii_service_header_t *h = NULL;
    char why[96];
    CHECK(giii_registry_get(&reg, "giii.demo", 1, 0, sizeof(giii_service_header_t), &h, why,
                            sizeof(why)) == GIII_OK);
    CHECK(((const demo_ops_t *)h)->ping() == 42);
    CHECK(giii_registry_get(&reg, "giii.demo", 2, 0, 0, &h, why, sizeof(why)) ==
          GIII_ERR_INCOMPATIBLE);
    CHECK_CONTAINS(why, "major 1, app needs 2");
    CHECK(giii_registry_get(&reg, "giii.demo", 1, 2, 0, &h, why, sizeof(why)) ==
          GIII_ERR_INCOMPATIBLE);
    CHECK(giii_registry_get(&reg, "giii.demo", 1, 0, sizeof(demo_ops_t) + 8, &h, why,
                            sizeof(why)) == GIII_ERR_INCOMPATIBLE);
    CHECK(giii_registry_get(&reg, "giii.nope", 1, 0, 0, &h, why, sizeof(why)) ==
          GIII_ERR_UNSUPPORTED);
    giii_registry_owner_exit(&reg, 3);
    CHECK(exits == 1);
}

int main(void)
{
    RUN(test_version_checks);
    TEST_EXIT();
}

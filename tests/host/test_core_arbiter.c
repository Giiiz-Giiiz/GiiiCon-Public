#include "giii/core/arbiter.h"
#include "giii_test.h"

static giii_handle_slot_t slots[32];
static giii_htable_t ht;
static giii_resource_rec_t res[4];
static giii_lease_rec_t leases[8];
static giii_arbiter_t arb;
static int granted[8], revoked[8];

static void notify(void *ctx, giii_owner_t owner, giii_handle_t lease, giii_resource_id_t r,
                   giii_lease_notify_t what)
{
    (void)ctx;
    (void)lease;
    (void)r;
    if (what == GIII_LEASE_NOTIFY_GRANTED) {
        granted[owner]++;
    } else {
        revoked[owner]++;
    }
}

static giii_resource_id_t setup(uint8_t max_holders)
{
    memset(granted, 0, sizeof(granted));
    memset(revoked, 0, sizeof(revoked));
    giii_htable_init(&ht, slots, 32);
    giii_arbiter_init(&arb, &ht, res, 4, leases, 8, notify, NULL);
    giii_resource_desc_t d = {.name = "camera", .max_holders = max_holders};
    giii_resource_id_t id;
    giii_arbiter_register(&arb, &d, &id);
    return id;
}

static void test_busy_reports_holder(void)
{
    giii_resource_id_t cam = setup(1);
    giii_handle_t a, b;
    giii_lease_result_t r;
    CHECK(giii_arbiter_acquire(&arb, cam, 1, GIII_PRIO_FOREGROUND, 0, &a, &r) == GIII_OK);
    CHECK(r.state == GIII_LEASE_GRANTED);
    CHECK(giii_arbiter_acquire(&arb, cam, 2, GIII_PRIO_FOREGROUND, 0, &b, &r) == GIII_ERR_BUSY);
    CHECK(r.busy_owner == 1);
    CHECK(giii_arbiter_holds(&arb, a, 1, cam));
    CHECK(!giii_arbiter_holds(&arb, a, 2, cam));
}

static void test_wait_queue_priority_then_fifo(void)
{
    giii_resource_id_t cam = setup(1);
    giii_handle_t a, b, c, d;
    giii_lease_result_t r;
    giii_arbiter_acquire(&arb, cam, 1, GIII_PRIO_APP, 0, &a, &r);
    giii_arbiter_acquire(&arb, cam, 2, GIII_PRIO_APP, GIII_LEASE_WAIT, &b, &r);
    CHECK(r.state == GIII_LEASE_QUEUED);
    giii_arbiter_acquire(&arb, cam, 3, GIII_PRIO_FOREGROUND, GIII_LEASE_WAIT, &c, &r);
    giii_arbiter_acquire(&arb, cam, 4, GIII_PRIO_APP, GIII_LEASE_WAIT, &d, &r);
    CHECK(giii_arbiter_release(&arb, a, 1) == GIII_OK);
    CHECK(granted[3] == 1 && granted[2] == 0);
    giii_arbiter_release(&arb, c, 3);
    CHECK(granted[2] == 1 && granted[4] == 0);
    giii_arbiter_release_owner(&arb, 2);
    CHECK(granted[4] == 1);
    CHECK(giii_arbiter_release(&arb, a, 1) == GIII_ERR_STALE_HANDLE);
}

static void test_preemption_only_of_preemptible_lower_priority(void)
{
    giii_resource_id_t cam = setup(1);
    giii_handle_t a, b;
    giii_lease_result_t r;
    giii_arbiter_acquire(&arb, cam, 1, GIII_PRIO_BACKGROUND, 0, &a, &r);
    CHECK(giii_arbiter_acquire(&arb, cam, 2, GIII_PRIO_SYSTEM, GIII_LEASE_PREEMPT, &b, &r) ==
          GIII_ERR_BUSY); /* not preemptible */
    giii_arbiter_release(&arb, a, 1);
    giii_arbiter_acquire(&arb, cam, 1, GIII_PRIO_BACKGROUND, GIII_LEASE_PREEMPTIBLE, &a, &r);
    CHECK(giii_arbiter_acquire(&arb, cam, 2, GIII_PRIO_SYSTEM, GIII_LEASE_PREEMPT, &b, &r) ==
          GIII_OK);
    CHECK(revoked[1] == 1 && r.state == GIII_LEASE_GRANTED);
    CHECK(!giii_arbiter_holds(&arb, a, 1, cam));
}

static void test_shared_resource_and_idempotence(void)
{
    giii_resource_id_t audio = setup(2);
    giii_handle_t a, a2, b, c;
    giii_lease_result_t r;
    giii_arbiter_acquire(&arb, audio, 1, GIII_PRIO_APP, 0, &a, &r);
    CHECK(giii_arbiter_acquire(&arb, audio, 1, GIII_PRIO_APP, 0, &a2, &r) == GIII_ERR_EXISTS);
    CHECK(a == a2);
    CHECK(giii_arbiter_acquire(&arb, audio, 2, GIII_PRIO_APP, 0, &b, &r) == GIII_OK);
    CHECK(giii_arbiter_acquire(&arb, audio, 3, GIII_PRIO_APP, 0, &c, &r) == GIII_ERR_BUSY);
    giii_owner_t owners[4];
    CHECK(giii_arbiter_holders(&arb, audio, owners, 4) == 2);
    CHECK(giii_arbiter_release_owner(&arb, 1) == 1 && giii_arbiter_release_owner(&arb, 2) == 1);
    CHECK(ht.used == 0);
}

int main(void)
{
    RUN(test_busy_reports_holder);
    RUN(test_wait_queue_priority_then_fifo);
    RUN(test_preemption_only_of_preemptible_lower_priority);
    RUN(test_shared_resource_and_idempotence);
    TEST_EXIT();
}

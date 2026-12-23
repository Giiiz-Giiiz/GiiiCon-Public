#include "giii/net/peer.h"
#include <string.h>
void giii_peer_close(giii_ble_t *b, giii_owner_t owner, const giii_peer_session_t *s)
{
    if (b == NULL || s == NULL || b->sup == NULL ||
        !giii_sup_has_perm(b->sup, owner, GIII_PERM_BLUETOOTH))
        return;
    if (s->scan)
        (void)giii_ble_scan_stop(b, owner, s->scan);
    if (s->advertisement)
        (void)giii_ble_adv_stop(b, owner, s->advertisement);
    if (s->service)
        (void)giii_ble_gatt_remove(b, owner, s->service);
    (void)giii_ble_gatt_apply(b, false);
}
giii_err_t giii_peer_open(giii_ble_t *b, giii_owner_t owner, const uint8_t uuid[16],
                          const char *name, const uint8_t *intro, size_t len,
                          giii_peer_session_t *out)
{
    if (b == NULL || uuid == NULL || name == NULL || out == NULL || len > 64 ||
        (len && intro == NULL) || strlen(name) > 8)
        return GIII_ERR_INVALID_ARG;
    giii_gatt_svc_def_t def = {.nchars = 2};
    memcpy(def.uuid.uuid, uuid, 16);
    for (int i = 0; i < 2; i++) {
        memcpy(def.chars[i].uuid.uuid, uuid, 16);
        def.chars[i].uuid.uuid[0] ^= (uint8_t)(i + 1);
        def.chars[i].max_len = i == 0 ? 64 : 512;
        def.chars[i].props = i == 0 ? GIII_GATT_READ : GIII_GATT_WRITE | GIII_GATT_NOTIFY;
    }
    giii_peer_session_t s = {0};
    giii_err_t err = giii_ble_gatt_add(b, owner, &def, &s.service, NULL, 0);
    if (err != GIII_OK)
        return err;
    err = giii_ble_set_value(b, owner, s.service, 0, intro, (uint8_t)len);
    if (err != GIII_OK)
        goto fail;
    err = giii_ble_gatt_apply(b, false);
    if (err != GIII_OK)
        goto fail;
    uint8_t adv[31] = {2, 1, 6, 17, 7};
    memcpy(adv + 5, uuid, 16);
    size_t n = strlen(name);
    uint8_t adv_len = 21;
    if (n != 0) {
        adv[21] = (uint8_t)(n + 1);
        adv[22] = 9;
        for (size_t i = 0; i < n; i++)
            adv[23 + i] = (uint8_t)name[i];
        adv_len = (uint8_t)(23 + n);
    }
    err = giii_ble_adv_start(b, owner, adv, adv_len, NULL, 0, 100, true, &s.advertisement, NULL, 0);
    if (err != GIII_OK)
        goto fail;
    giii_ble_filter_t f = {.active = true, .rssi_min = -127, .has_uuid128 = true};
    memcpy(f.uuid128, uuid, 16);
    err = giii_ble_scan_start(b, owner, &f, &s.scan);
    if (err != GIII_OK)
        goto fail;
    *out = s;
    return GIII_OK;
fail:
    giii_peer_close(b, owner, &s);
    return err;
}

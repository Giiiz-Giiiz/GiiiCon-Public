/*
 * Service registry with versioned ABI.
 *
 * Every service operations table starts with giii_service_header_t. A client
 * asks for (name, major, min_minor) and gets the table only if the major
 * matches, the minor is new enough and the struct is at least as large as the
 * client expects — otherwise GIII_ERR_INCOMPATIBLE with a reason, before use.
 */
#pragma once

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_MATURITY_EXPERIMENTAL = 0,
    GIII_MATURITY_STABLE = 1,
} giii_maturity_t;

typedef struct {
    uint32_t struct_size; /* sizeof the full ops table */
    uint16_t major;
    uint16_t minor;
    uint8_t maturity; /* giii_maturity_t (#31) */
    uint8_t reserved[3];
} giii_service_header_t;

typedef struct {
    const char *name; /* "giii.storage" */
    const giii_service_header_t *ops;
    /* Called when an owner exits so the service reclaims its resources. */
    void (*on_owner_exit)(void *ctx, giii_owner_t owner);
    /* Called when permissions are revoked; the service must stop dependent work. */
    void (*on_permission_revoked)(void *ctx, giii_owner_t owner, uint32_t perms);
    void *ctx;
} giii_service_desc_t;

typedef struct {
    giii_service_desc_t *items;
    uint16_t capacity;
    uint16_t count;
} giii_registry_t;

giii_err_t giii_registry_init(giii_registry_t *r, giii_service_desc_t *items, uint16_t capacity);
giii_err_t giii_registry_add(giii_registry_t *r, const giii_service_desc_t *desc);
giii_err_t giii_registry_get(const giii_registry_t *r, const char *name, uint16_t major,
                             uint16_t min_minor, uint32_t min_struct_size,
                             const giii_service_header_t **ops, char *why, size_t why_len);
void giii_registry_owner_exit(const giii_registry_t *r, giii_owner_t owner);
void giii_registry_permission_revoked(const giii_registry_t *r, giii_owner_t owner, uint32_t perms);

#ifdef __cplusplus
}
#endif

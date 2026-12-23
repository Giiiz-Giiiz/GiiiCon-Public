#pragma once
#include "giii/net/app.h"
#include "lua.h"
/* Called with the giii table on the stack. Closures capture the owner, never a guest owner. */
void giii_lua_network_register(lua_State *L, giii_net_app_t *app, giii_owner_t owner);

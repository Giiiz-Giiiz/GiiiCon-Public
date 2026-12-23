/*
 * Sliding puzzle (#9 sample): one sprite for the tiles, one draw batch per change,
 * touch to move. Runs unchanged in the host tests and on the device.
 */
#include "giii_wasm.h"

static uint8_t board[9] = {1, 2, 3, 4, 5, 6, 7, 8, 0};
static uint8_t cmds[1024];
static uint16_t tile_px[32 * 32];
static int32_t tile;
static uint32_t moves;

static void draw(void)
{
    giii_batch_t b = {cmds, 0, sizeof(cmds)};
    giii_clear(&b, giii_rgb(16, 24, 48));
    for (int i = 0; i < 9; i++) {
        int16_t x = (int16_t)(70 + (i % 3) * 60), y = (int16_t)(30 + (i / 3) * 60);
        if (board[i] != 0) {
            giii_blit(&b, 0, x, y, 0, 0, 32, 32);
            char label[2] = {(char)('0' + board[i]), 0};
            giii_text(&b, (int16_t)(x + 36), (int16_t)(y + 8), 20, 20, 0xFFFF, label);
        }
    }
    giii_submit(&b, &tile, 1);
}

static void shuffle(uint32_t seed)
{
    for (int k = 0; k < 40; k++) {
        int hole = 0;
        while (board[hole] != 0) {
            hole++;
        }
        static const int8_t d[4] = {-3, 3, -1, 1};
        seed = seed * 1103515245u + 12345u;
        int n = hole + d[(seed >> 16) & 3];
        if (n < 0 || n > 8 ||
            ((d[(seed >> 16) & 3] == -1 || d[(seed >> 16) & 3] == 1) && n / 3 != hole / 3)) {
            continue;
        }
        board[hole] = board[n];
        board[n] = 0;
    }
}

int32_t giii_start(void)
{
    for (int i = 0; i < 32 * 32; i++) {
        tile_px[i] = (i % 32 == 0 || i < 32) ? 0xFFFF : giii_rgb(200, 120, 40);
    }
    tile = giii_sprite_create(32, 32, tile_px, sizeof(tile_px));
    if (tile < 0) {
        giii_log(3, "no sprite");
        return 1;
    }
    shuffle((uint32_t)giii_time_us());
    draw();
    return 0;
}

static void tap(int x, int y)
{
    int col = (x - 70) / 60, row = (y - 30) / 60;
    if (x < 70 || y < 30 || col > 2 || row > 2) {
        return;
    }
    int i = row * 3 + col;
    static const int8_t d[4] = {-3, 3, -1, 1};
    for (int k = 0; k < 4; k++) {
        int n = i + d[k];
        if (n >= 0 && n <= 8 && (k < 2 || n / 3 == i / 3) && board[n] == 0) {
            board[n] = board[i];
            board[i] = 0;
            moves++;
            draw();
            break;
        }
    }
}

int32_t giii_event(int32_t type, int32_t a, int32_t b, int32_t handle, int64_t t_us)
{
    (void)handle;
    (void)t_us;
    if (type == GIII_EV_INPUT && (a & 0xFF) == 3 /* touch */ && ((a >> 8) & 0xFF) == 1) {
        tap(b & 0xFFFF, (b >> 16) & 0xFFFF);
    }
    return 0;
}

#include "astar.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

void astar_ctx_init(astar_ctx_t* ctx) {
    memset(ctx->stamp, 0, sizeof(ctx->stamp));
    memset(ctx->bfs_stamp, 0, sizeof(ctx->bfs_stamp));
    ctx->gen = 0u;
    ctx->bfs_gen = 0u;
}

static inline uint32_t astar_next_gen(astar_ctx_t* ctx) {
    ctx->gen++;
    if (ctx->gen == 0u) {
        memset(ctx->stamp, 0, sizeof(ctx->stamp));
        ctx->gen = 1u;
    }
    return ctx->gen;
}

static inline uint32_t astar_next_bfs_gen(astar_ctx_t* ctx) {
    ctx->bfs_gen++;
    if (ctx->bfs_gen == 0u) {
        memset(ctx->bfs_stamp, 0, sizeof(ctx->bfs_stamp));
        ctx->bfs_gen = 1u;
    }
    return ctx->bfs_gen;
}

// Scaled x100 for exact integer arithmetic without diagonal truncation loss
static inline uint32_t astar_heuristic(int ax, int ay, int bx, int by) {
    uint32_t dx = (uint32_t)abs(bx - ax);
    uint32_t dy = (uint32_t)abs(by - ay);
    uint32_t mn = (dx < dy) ? dx : dy;
    uint32_t mx = (dx > dy) ? dx : dy;
    return ASTAR_MIN_TERRAIN_COST * (100u * mx + 41u * mn);
}

static inline bool heap_less(const astar_heap_node_t* a, const astar_heap_node_t* b) {
    return (a->f < b->f) || (a->f == b->f && a->h < b->h);
}

static void heap_sift_up(astar_ctx_t* ctx, int pos) {
    astar_heap_node_t node = ctx->heap[pos];
    while (pos > 0) {
        int parent = (pos - 1) >> 1;
        if (!heap_less(&node, &ctx->heap[parent])) break;
        ctx->heap[pos] = ctx->heap[parent];
        ctx->heap_pos[ctx->heap[pos].cell] = pos;
        pos = parent;
    }
    ctx->heap[pos] = node;
    ctx->heap_pos[node.cell] = pos;
}

static void heap_sift_down(astar_ctx_t* ctx, int pos, int heap_size) {
    astar_heap_node_t node = ctx->heap[pos];
    for (;;) {
        int left = (pos << 1) + 1;
        if (left >= heap_size) break;
        int best = left;
        int right = left + 1;
        if (right < heap_size && heap_less(&ctx->heap[right], &ctx->heap[left])) {
            best = right;
        }
        if (!heap_less(&ctx->heap[best], &node)) break;
        ctx->heap[pos] = ctx->heap[best];
        ctx->heap_pos[ctx->heap[pos].cell] = pos;
        pos = best;
    }
    ctx->heap[pos] = node;
    ctx->heap_pos[node.cell] = pos;
}

bool astar_find_nearest_passable(const map_t* m, int tx, int ty, int max_radius, int* out_tx, int* out_ty) {
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;
    if (tx >= m->w) tx = m->w - 1;
    if (ty >= m->h) ty = m->h - 1;

    if (map_is_passable(m, tx, ty)) {
        if (out_tx) *out_tx = tx;
        if (out_ty) *out_ty = ty;
        return true;
    }
    for (int r = 1; r <= max_radius; r++) {
        int best_d2 = 0x7fffffff;
        int bx = -1, by = -1;
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dy) != r) continue;
                int nx = tx + dx;
                int ny = ty + dy;
                if (!map_is_passable(m, nx, ny)) continue;
                int d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    bx = nx;
                    by = ny;
                }
            }
        }
        if (bx >= 0) {
            if (out_tx) *out_tx = bx;
            if (out_ty) *out_ty = by;
            return true;
        }
    }
    return false;
}

// Exact 2D supercover Amanatides-Woo DDA passability check between arbitrary world coords.
bool astar_segment_clear(const map_t* m, float x0, float y0, float x1, float y1) {
    int x = (int)floorf(x0);
    int y = (int)floorf(y0);
    int bx = (int)floorf(x1);
    int by = (int)floorf(y1);
    if (!map_is_passable(m, x, y) || !map_is_passable(m, bx, by)) return false;
    if (x == bx && y == by) return true;

    float dx = x1 - x0;
    float dy = y1 - y0;
    int step_x = (dx > 0.0f) ? 1 : ((dx < 0.0f) ? -1 : 0);
    int step_y = (dy > 0.0f) ? 1 : ((dy < 0.0f) ? -1 : 0);

    float t_delta_x = (step_x != 0) ? fabsf(1.0f / dx) : 1e30f;
    float t_delta_y = (step_y != 0) ? fabsf(1.0f / dy) : 1e30f;

    float next_x = (step_x > 0) ? ((float)(x + 1) - x0) : (x0 - (float)x);
    float next_y = (step_y > 0) ? ((float)(y + 1) - y0) : (y0 - (float)y);
    float t_max_x = (step_x != 0) ? (next_x * t_delta_x) : 1e30f;
    float t_max_y = (step_y != 0) ? (next_y * t_delta_y) : 1e30f;

    int max_steps = abs(bx - x) + abs(by - y) + 4;
    for (int iter = 0; iter < max_steps; iter++) {
        if (x == bx && y == by) return true;
        int px = x, py = y;
        float diff = t_max_x - t_max_y;
        if (fabsf(diff) < 1e-4f) {
            if (!map_is_passable(m, x + step_x, y) || !map_is_passable(m, x, y + step_y)) {
                return false;
            }
            x += step_x;
            y += step_y;
            t_max_x += t_delta_x;
            t_max_y += t_delta_y;
        } else if (t_max_x < t_max_y) {
            x += step_x;
            t_max_x += t_delta_x;
        } else {
            y += step_y;
            t_max_y += t_delta_y;
        }
        if (!map_is_passable(m, x, y) || !map_step_traversable(m, px, py, x, y)) return false;
    }
    return false;
}

static inline bool tile_sight_clear_ex(const map_t* m, int tx, int ty, int ignore_bldg_a, int ignore_bldg_b) {
    if (!map_in_bounds(m, tx, ty)) return false;
    int idx = ty * m->w + tx;
    if (m->terrain[idx] == TERRAIN_ROCK) return false;
    int b = m->bldg_at[idx];
    if (b >= 0 && b != ignore_bldg_a && b != ignore_bldg_b) return false;
    return true;
}

static inline bool los_ridge_blocked(
    const map_t* m, int tx, int ty,
    float x0, float y0, float dx, float dy, float inv_len2,
    float z0, float z1)
{
    float proj_t = (((float)tx + 0.5f - x0) * dx + ((float)ty + 0.5f - y0) * dy) * inv_len2;
    if (proj_t < 0.0f) proj_t = 0.0f;
    if (proj_t > 1.0f) proj_t = 1.0f;
    float ray_z = z0 + (z1 - z0) * proj_t;
    return (float)map_get_height(m, tx, ty) > ray_z + 0.05f;
}

// 2D supercover Amanatides-Woo DDA sight LOS:
// shoots across water, blocked by rock, active buildings (except ignored garrison endpoints),
// intervening higher terrain ridges, and deep forest (> 2 intermediate standing-tree tiles).
bool astar_los_clear_ex(const map_t* m, float x0, float y0, float x1, float y1, int ignore_bldg_a, int ignore_bldg_b) {
    int sx = (int)floorf(x0);
    int sy = (int)floorf(y0);
    int bx = (int)floorf(x1);
    int by = (int)floorf(y1);
    if (!tile_sight_clear_ex(m, sx, sy, ignore_bldg_a, ignore_bldg_b) ||
        !tile_sight_clear_ex(m, bx, by, ignore_bldg_a, ignore_bldg_b)) return false;
    if (sx == bx && sy == by) return true;

    int x = sx, y = sy;
    float dx = x1 - x0;
    float dy = y1 - y0;
    int step_x = (dx > 0.0f) ? 1 : ((dx < 0.0f) ? -1 : 0);
    int step_y = (dy > 0.0f) ? 1 : ((dy < 0.0f) ? -1 : 0);

    float t_delta_x = (step_x != 0) ? fabsf(1.0f / dx) : 1e30f;
    float t_delta_y = (step_y != 0) ? fabsf(1.0f / dy) : 1e30f;

    float next_x = (step_x > 0) ? ((float)(x + 1) - x0) : (x0 - (float)x);
    float next_y = (step_y > 0) ? ((float)(y + 1) - y0) : (y0 - (float)y);
    float t_max_x = (step_x != 0) ? (next_x * t_delta_x) : 1e30f;
    float t_max_y = (step_y != 0) ? (next_y * t_delta_y) : 1e30f;

    int forest_tiles = 0;
    float z0 = (float)map_get_height(m, sx, sy) + (ignore_bldg_a >= 0 ? 0.65f : 0.35f);
    float z1 = (float)map_get_height(m, bx, by) + (ignore_bldg_b >= 0 ? 0.65f : 0.35f);
    float len2 = dx * dx + dy * dy;
    float inv_len2 = (len2 > 1e-6f) ? (1.0f / len2) : 0.0f;

    int max_steps = abs(bx - x) + abs(by - y) + 4;
    for (int iter = 0; iter < max_steps; iter++) {
        if (x == bx && y == by) return true;
        float diff = t_max_x - t_max_y;
        if (fabsf(diff) < 1e-4f) {
            int cx1 = x + step_x, cy1 = y;
            int cx2 = x, cy2 = y + step_y;
            if (!tile_sight_clear_ex(m, cx1, cy1, ignore_bldg_a, ignore_bldg_b) ||
                !tile_sight_clear_ex(m, cx2, cy2, ignore_bldg_a, ignore_bldg_b)) {
                return false;
            }
            if ((!(cx1 == bx && cy1 == by) && los_ridge_blocked(m, cx1, cy1, x0, y0, dx, dy, inv_len2, z0, z1)) ||
                (!(cx2 == bx && cy2 == by) && los_ridge_blocked(m, cx2, cy2, x0, y0, dx, dy, inv_len2, z0, z1))) {
                return false;
            }
            x += step_x;
            y += step_y;
            t_max_x += t_delta_x;
            t_max_y += t_delta_y;
        } else if (t_max_x < t_max_y) {
            x += step_x;
            t_max_x += t_delta_x;
        } else {
            y += step_y;
            t_max_y += t_delta_y;
        }
        if (!tile_sight_clear_ex(m, x, y, ignore_bldg_a, ignore_bldg_b)) return false;
        if (!(x == bx && y == by)) {
            if (los_ridge_blocked(m, x, y, x0, y0, dx, dy, inv_len2, z0, z1)) return false;

            if (map_get_terrain(m, x, y) == TERRAIN_FOREST && map_tile_has_standing_tree(m, x, y)) {
                forest_tiles++;
                if (forest_tiles > 2) return false;
            }
        }
    }
    return false;
}

bool astar_los_clear(const map_t* m, float x0, float y0, float x1, float y1) {
    return astar_los_clear_ex(m, x0, y0, x1, y1, -1, -1);
}

// 2D Amanatides-Woo DDA with strict supercover corner passability and weighted terrain cost integral.
// max_allowed_cost_x100 is in the same x100 units as ctx->g_score.
static bool los_weighted_clear(const map_t* m, int ax, int ay, int bx, int by, uint32_t max_allowed_cost_x100, bool is_vehicle) {
    if (ax == bx && ay == by) return true;
    float x0 = (float)ax + 0.5f;
    float y0 = (float)ay + 0.5f;
    float x1 = (float)bx + 0.5f;
    float y1 = (float)by + 0.5f;
    float dx = x1 - x0;
    float dy = y1 - y0;
    float dist = sqrtf(dx * dx + dy * dy);

    int x = ax;
    int y = ay;
    int step_x = (dx > 0.0f) ? 1 : ((dx < 0.0f) ? -1 : 0);
    int step_y = (dy > 0.0f) ? 1 : ((dy < 0.0f) ? -1 : 0);

    float t_delta_x = (step_x != 0) ? fabsf(1.0f / dx) : 1e30f;
    float t_delta_y = (step_y != 0) ? fabsf(1.0f / dy) : 1e30f;
    float t_max_x = (step_x != 0) ? (0.5f * t_delta_x) : 1e30f;
    float t_max_y = (step_y != 0) ? (0.5f * t_delta_y) : 1e30f;

    float t = 0.0f;
    float accum_cost = 0.0f;
    const float limit = ((float)max_allowed_cost_x100 * 0.01f) * 1.005f + 0.5f;
    int max_steps = abs(bx - ax) + abs(by - ay) + 4;

    for (int iter = 0; iter < max_steps; iter++) {
        uint32_t c = map_tile_move_cost(m, x, y, is_vehicle);
        if (c == 0u) return false;
        if (x == bx && y == by) {
            accum_cost += (1.0f - t) * dist * (float)c;
            return accum_cost <= limit;
        }

        int px = x, py = y;
        float diff = t_max_x - t_max_y;
        if (fabsf(diff) < 1e-4f) {
            // Exact grid corner crossing: both orthogonal corner neighbors must be passable
            float t_next = (t_max_x < t_max_y) ? t_max_x : t_max_y;
            if (t_next > 1.0f) t_next = 1.0f;
            accum_cost += (t_next - t) * dist * (float)c;
            t = t_next;
            uint32_t cx = map_tile_move_cost(m, x + step_x, y, is_vehicle);
            uint32_t cy = map_tile_move_cost(m, x, y + step_y, is_vehicle);
            if (cx == 0u || cy == 0u) return false;
            x += step_x;
            y += step_y;
            t_max_x += t_delta_x;
            t_max_y += t_delta_y;
        } else if (t_max_x < t_max_y) {
            float t_next = (t_max_x > 1.0f) ? 1.0f : t_max_x;
            accum_cost += (t_next - t) * dist * (float)c;
            t = t_next;
            x += step_x;
            t_max_x += t_delta_x;
        } else {
            float t_next = (t_max_y > 1.0f) ? 1.0f : t_max_y;
            accum_cost += (t_next - t) * dist * (float)c;
            t = t_next;
            y += step_y;
            t_max_y += t_delta_y;
        }

        if (!map_step_traversable(m, px, py, x, y)) return false;
        int dh = (int)map_get_height(m, x, y) - (int)map_get_height(m, px, py);
        if (dh > 0) {
            accum_cost += (float)(is_vehicle ? 75u : 35u);
        }

        if (accum_cost > limit) return false;
    }
    return false;
}

astar_result_t astar_find_path_ex(
    astar_ctx_t* ctx, const map_t* m,
    int sx, int sy, int gx, int gy,
    astar_mode_t mode, bool smooth, bool is_vehicle,
    astar_wp_t* out_wps, uint16_t max_out)
{
    astar_result_t res;
    memset(&res, 0, sizeof(res));
    res.status = ASTAR_NO_PATH;

    int rsx = sx, rsy = sy;
    int rgx = gx, rgy = gy;
    if (!astar_find_nearest_passable(m, sx, sy, 8, &rsx, &rsy)) {
        return res;
    }
    if (!astar_find_nearest_passable(m, gx, gy, 16, &rgx, &rgy)) {
        return res;
    }
    res.resolved_gx = (int16_t)rgx;
    res.resolved_gy = (int16_t)rgy;

    if (rsx == rgx && rsy == rgy) {
        res.status = ASTAR_OK;
        if (out_wps && max_out > 0) {
            out_wps[0].x = (float)rgx + 0.5f;
            out_wps[0].y = (float)rgy + 0.5f;
            res.count = 1;
        }
        return res;
    }

    const int w = m->w;
    const int h = m->h;
    const uint32_t gen = astar_next_gen(ctx);
    const int start_cell = rsy * w + rsx;
    const int goal_cell = rgy * w + rgx;

    uint32_t start_h = astar_heuristic(rsx, rsy, rgx, rgy);
    ctx->stamp[start_cell] = gen;
    ctx->state[start_cell] = 1u;
    ctx->g_score[start_cell] = 0u;
    ctx->parent[start_cell] = -1;

    int heap_size = 1;
    ctx->heap[0] = (astar_heap_node_t){ .f = start_h, .h = start_h, .cell = start_cell };
    ctx->heap_pos[start_cell] = 0;

    int best_cell = start_cell;
    uint32_t best_h = start_h;
    bool found = false;

    static const int8_t k_dx[8] = {  1, -1,  0,  0,  1, -1,  1, -1 };
    static const int8_t k_dy[8] = {  0,  0,  1, -1,  1,  1, -1, -1 };

    while (heap_size > 0) {
        astar_heap_node_t cur = ctx->heap[0];
        heap_size--;
        if (heap_size > 0) {
            ctx->heap[0] = ctx->heap[heap_size];
            ctx->heap_pos[ctx->heap[0].cell] = 0;
            heap_sift_down(ctx, 0, heap_size);
        }

        int c = cur.cell;
        ctx->state[c] = 2u; // closed
        res.expansions++;

        if (c == goal_cell) {
            found = true;
            best_cell = c;
            break;
        }
        if (cur.h < best_h) {
            best_h = cur.h;
            best_cell = c;
        }

        int cx = c % w;
        int cy = c / w;
        uint32_t cg = ctx->g_score[c];

        for (int dir = 0; dir < 8; dir++) {
            int nx = cx + k_dx[dir];
            int ny = cy + k_dy[dir];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;

            int nc = ny * w + nx;
            uint32_t ncost = map_tile_move_cost(m, nx, ny, is_vehicle);
            if (ncost == 0u) continue;
            if (!map_step_traversable(m, cx, cy, nx, ny)) continue;

            // Strict corner-cutting prevention on diagonals
            bool diag = (dir >= 4);
            if (diag) {
                if (map_tile_move_cost(m, nx, cy, is_vehicle) == 0u ||
                    map_tile_move_cost(m, cx, ny, is_vehicle) == 0u) {
                    continue;
                }
            }

            int dh = (int)map_get_height(m, nx, ny) - (int)map_get_height(m, cx, cy);
            uint32_t climb = (dh > 0) ? (is_vehicle ? 75u : 35u) : 0u;
            uint32_t step = (diag ? 141u : 100u) * (ncost + climb);
            uint32_t ng = cg + step;

            if (ctx->stamp[nc] != gen) {
                uint32_t nh = astar_heuristic(nx, ny, rgx, rgy);
                ctx->stamp[nc] = gen;
                ctx->state[nc] = 1u;
                ctx->g_score[nc] = ng;
                ctx->parent[nc] = c;
                ctx->heap[heap_size] = (astar_heap_node_t){ .f = ng + nh, .h = nh, .cell = nc };
                ctx->heap_pos[nc] = heap_size;
                heap_sift_up(ctx, heap_size);
                heap_size++;
            } else if (ctx->state[nc] == 1u && ng < ctx->g_score[nc]) {
                uint32_t nh = astar_heuristic(nx, ny, rgx, rgy);
                ctx->g_score[nc] = ng;
                ctx->parent[nc] = c;
                int hp = ctx->heap_pos[nc];
                ctx->heap[hp].f = ng + nh;
                ctx->heap[hp].h = nh;
                heap_sift_up(ctx, hp);
            }
        }
    }

    if (!found) {
        if (mode == ASTAR_MODE_EXACT || best_cell == start_cell) {
            return res;
        }
        res.status = ASTAR_PARTIAL;
    } else {
        res.status = ASTAR_OK;
    }

    int end_cell = found ? goal_cell : best_cell;
    res.total_cost = ctx->g_score[end_cell] / 100u;
    res.resolved_gx = (int16_t)(end_cell % w);
    res.resolved_gy = (int16_t)(end_cell / w);

    // Reconstruct full path backwards into raw_cells, then reverse to start->goal
    int raw_len = 0;
    for (int cur = end_cell; cur != -1 && raw_len < MAP_MAX_CELLS; cur = ctx->parent[cur]) {
        ctx->raw_cells[raw_len++] = cur;
    }
    for (int i = 0; i < raw_len / 2; i++) {
        int32_t tmp = ctx->raw_cells[i];
        ctx->raw_cells[i] = ctx->raw_cells[raw_len - 1 - i];
        ctx->raw_cells[raw_len - 1 - i] = tmp;
    }
    for (int i = 0; i < raw_len; i++) {
        ctx->raw_g[i] = ctx->g_score[ctx->raw_cells[i]];
    }

    if (!out_wps || max_out == 0) {
        return res;
    }

    if (!smooth) {
        uint16_t out_n = 0;
        for (int i = 0; i < raw_len; i++) {
            if (out_n >= max_out) {
                res.truncated = true;
                break;
            }
            int cell = ctx->raw_cells[i];
            out_wps[out_n].x = (float)(cell % w) + 0.5f;
            out_wps[out_n].y = (float)(cell / w) + 0.5f;
            out_n++;
        }
        res.count = out_n;
        return res;
    }

    // Weighted supercover LOS string-pulling on the full raw path
    uint16_t out_n = 0;
    int anchor = 0;
    out_wps[out_n].x = (float)(ctx->raw_cells[0] % w) + 0.5f;
    out_wps[out_n].y = (float)(ctx->raw_cells[0] / w) + 0.5f;
    out_n++;

    while (anchor < raw_len - 1) {
        int ax = ctx->raw_cells[anchor] % w;
        int ay = ctx->raw_cells[anchor] / w;
        uint32_t g_anchor = ctx->raw_g[anchor];

        // Binary-like / greedy far search: test furthest reachable j using exponential + binary search
        // Note: visibility is not strictly monotonic across bends, so probe bounded lookahead backwards
        // from min(raw_len - 1, anchor + 64) down to anchor + 1, or full remaining if <= 96.
        int max_j = raw_len - 1;
        if (max_j - anchor > 96) max_j = anchor + 96;

        int chosen = anchor + 1;
        for (int j = max_j; j > anchor + 1; j--) {
            int bx = ctx->raw_cells[j] % w;
            int by = ctx->raw_cells[j] / w;
            uint32_t sub_cost = ctx->raw_g[j] - g_anchor;
            if (los_weighted_clear(m, ax, ay, bx, by, sub_cost, is_vehicle)) {
                chosen = j;
                break;
            }
        }

        if (out_n >= max_out) {
            res.truncated = true;
            break;
        }
        int cc = ctx->raw_cells[chosen];
        out_wps[out_n].x = (float)(cc % w) + 0.5f;
        out_wps[out_n].y = (float)(cc / w) + 0.5f;
        out_n++;
        anchor = chosen;
    }

    res.count = out_n;
    return res;
}

astar_result_t astar_find_path(
    astar_ctx_t* ctx, const map_t* m,
    int sx, int sy, int gx, int gy,
    astar_mode_t mode, bool smooth,
    astar_wp_t* out_wps, uint16_t max_out)
{
    return astar_find_path_ex(ctx, m, sx, sy, gx, gy, mode, smooth, false, out_wps, max_out);
}

// --- O(1) Priority + Normal Deduplicating Path Queue ---

void path_queue_init(path_queue_t* q) {
    memset(q, 0, sizeof(*q));
    for (int i = 0; i < PATH_QUEUE_MAX_UNITS; i++) q->unit_slot[i] = -1;
    for (int i = 0; i < PATH_QUEUE_CAP; i++) {
        q->prev[i] = -1;
        q->next[i] = -1;
    }
    q->prio_head = -1;
    q->prio_tail = -1;
    q->norm_head = -1;
    q->norm_tail = -1;
}

static void pq_unlink(path_queue_t* q, int16_t slot) {
    int16_t p = q->prev[slot];
    int16_t n = q->next[slot];
    if (q->slots[slot].priority) {
        if (p >= 0) q->next[p] = n; else q->prio_head = n;
        if (n >= 0) q->prev[n] = p; else q->prio_tail = p;
    } else {
        if (p >= 0) q->next[p] = n; else q->norm_head = n;
        if (n >= 0) q->prev[n] = p; else q->norm_tail = p;
    }
    q->prev[slot] = -1;
    q->next[slot] = -1;
}

static void pq_append(path_queue_t* q, int16_t slot, bool priority) {
    q->slots[slot].priority = priority;
    q->prev[slot] = -1;
    q->next[slot] = -1;
    if (priority) {
        if (q->prio_tail >= 0) {
            q->next[q->prio_tail] = slot;
            q->prev[slot] = q->prio_tail;
            q->prio_tail = slot;
        } else {
            q->prio_head = slot;
            q->prio_tail = slot;
        }
    } else {
        if (q->norm_tail >= 0) {
            q->next[q->norm_tail] = slot;
            q->prev[slot] = q->norm_tail;
            q->norm_tail = slot;
        } else {
            q->norm_head = slot;
            q->norm_tail = slot;
        }
    }
}

void path_queue_enqueue_ex(
    path_queue_t* q, uint16_t unit_id,
    int16_t gx, int16_t gy, float sub_ox, float sub_oy, bool priority, bool is_vehicle)
{
    if (unit_id >= PATH_QUEUE_MAX_UNITS) return;
    int32_t existing = q->unit_slot[unit_id];
    if (existing >= 0) {
        int16_t slot = (int16_t)existing;
        bool was_prio = q->slots[slot].priority;
        q->slots[slot].gx = gx;
        q->slots[slot].gy = gy;
        q->slots[slot].sub_ox = sub_ox;
        q->slots[slot].sub_oy = sub_oy;
        q->slots[slot].is_vehicle = is_vehicle;
        if (was_prio != priority) {
            pq_unlink(q, slot);
            pq_append(q, slot, priority);
        }
        return;
    }

    int16_t slot = (int16_t)unit_id;
    q->slots[slot] = (path_req_t){
        .unit_id = unit_id,
        .gx = gx,
        .gy = gy,
        .sub_ox = sub_ox,
        .sub_oy = sub_oy,
        .priority = priority,
        .is_vehicle = is_vehicle,
        .active = true
    };
    q->unit_slot[unit_id] = slot;
    pq_append(q, slot, priority);
    q->count++;
}

void path_queue_enqueue(
    path_queue_t* q, uint16_t unit_id,
    int16_t gx, int16_t gy, float sub_ox, float sub_oy, bool priority)
{
    path_queue_enqueue_ex(q, unit_id, gx, gy, sub_ox, sub_oy, priority, false);
}

bool path_queue_pop(path_queue_t* q, path_req_t* out_req) {
    int16_t slot = (q->prio_head >= 0) ? q->prio_head : q->norm_head;
    if (slot < 0) return false;
    pq_unlink(q, slot);
    path_req_t req = q->slots[slot];
    q->slots[slot].active = false;
    q->unit_slot[req.unit_id] = -1;
    if (q->count > 0u) q->count--;
    if (out_req) *out_req = req;
    return true;
}

void path_queue_cancel_unit(path_queue_t* q, uint16_t unit_id) {
    if (unit_id >= PATH_QUEUE_MAX_UNITS) return;
    int32_t existing = q->unit_slot[unit_id];
    if (existing < 0) return;
    int16_t slot = (int16_t)existing;
    pq_unlink(q, slot);
    q->slots[slot].active = false;
    q->unit_slot[unit_id] = -1;
    if (q->count > 0u) q->count--;
}

// --- Mixed Vehicle + 2x2 Infantry BFS Goal Slot Assignment ---

int astar_assign_goal_slots(
    astar_ctx_t* ctx, const map_t* m,
    int gx, int gy,
    const bool* is_infantry, int unit_count,
    goal_slot_t* out_slots)
{
    if (unit_count <= 0 || !out_slots) return 0;

    int rgx = gx, rgy = gy;
    if (!astar_find_nearest_passable(m, gx, gy, 16, &rgx, &rgy)) {
        return 0;
    }

    int veh_count = 0;
    int inf_count = 0;
    for (int i = 0; i < unit_count; i++) {
        if (is_infantry && is_infantry[i]) inf_count++;
        else veh_count++;
    }
    int inf_tiles_needed = (inf_count + 3) / 4;
    int tiles_needed = veh_count + inf_tiles_needed;

    const int w = m->w;
    const int h = m->h;
    const uint32_t gen = astar_next_bfs_gen(ctx);

    int qhead = 0, qtail = 0;
    int start_cell = rgy * w + rgx;
    ctx->bfs_stamp[start_cell] = gen;
    ctx->bfs_queue[qtail++] = start_cell;

    static const int8_t k_dx[8] = {  1, -1,  0,  0,  1, -1,  1, -1 };
    static const int8_t k_dy[8] = {  0,  0,  1, -1,  1,  1, -1, -1 };

    while (qhead < qtail && qtail < tiles_needed && qtail < MAP_MAX_CELLS) {
        int c = ctx->bfs_queue[qhead++];
        int cx = c % w;
        int cy = c / w;
        for (int d = 0; d < 8 && qtail < tiles_needed; d++) {
            int nx = cx + k_dx[d];
            int ny = cy + k_dy[d];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
            int nc = ny * w + nx;
            if (ctx->bfs_stamp[nc] == gen) continue;
            if (!map_is_passable(m, nx, ny) || !map_step_traversable(m, cx, cy, nx, ny)) continue;
            if (d >= 4 && (!map_is_passable(m, nx, cy) || !map_is_passable(m, cx, ny))) {
                continue;
            }
            ctx->bfs_stamp[nc] = gen;
            ctx->bfs_queue[qtail++] = nc;
        }
    }

    if (qtail == 0) return 0;

    static const float k_sub[4][2] = {
        { 0.28f, 0.28f },
        { 0.72f, 0.28f },
        { 0.28f, 0.72f },
        { 0.72f, 0.72f }
    };

    // Assign full tiles to vehicles first, then 2x2 sub-slots to infantry on distinct tiles
    int tile_cursor = 0;
    for (int i = 0; i < unit_count; i++) {
        if (!is_infantry || !is_infantry[i]) {
            int cell = ctx->bfs_queue[tile_cursor % qtail];
            tile_cursor++;
            out_slots[i] = (goal_slot_t){
                .tx = (int16_t)(cell % w),
                .ty = (int16_t)(cell / w),
                .sub_ox = 0.5f,
                .sub_oy = 0.5f
            };
        }
    }

    int inf_tile_base = tile_cursor;
    int inf_assigned = 0;
    for (int i = 0; i < unit_count; i++) {
        if (is_infantry && is_infantry[i]) {
            int tidx = inf_tile_base + (inf_assigned / 4);
            int sub = inf_assigned & 3;
            if (tidx >= qtail) {
                tidx = (inf_tile_base < qtail) ? (inf_tile_base + ((tidx - inf_tile_base) % (qtail - inf_tile_base))) : (tidx % qtail);
            }
            int cell = ctx->bfs_queue[tidx];
            out_slots[i] = (goal_slot_t){
                .tx = (int16_t)(cell % w),
                .ty = (int16_t)(cell / w),
                .sub_ox = k_sub[sub][0],
                .sub_oy = k_sub[sub][1]
            };
            inf_assigned++;
        }
    }

    return unit_count;
}

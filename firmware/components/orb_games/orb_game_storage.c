#include "orb_game_runtime.h"
#include "orb_games.h"
#include "orb_fs.h"
#include <stdio.h>
#include <string.h>
static atomic_char s_progress[ORB_GAME_COUNT][48];
static uint32_t decode(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void encode(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i*8));
}

static const char *score_key(orb_game_kind_t kind)
{
    /* Continuous Snake has different rules. Preserve the legacy record but
     * start its new leaderboard cleanly; all new scores remain persistent. */
    return kind == ORB_GAME_SNAKE ? "high-score-v2" : "high-score";
}

void game_refresh_progress(orb_game_kind_t kind)
{
    char text[48] = "";
    if (orb_fs_ready() && kind == ORB_GAME_MARBLE) {
        uint8_t bytes[ORB_KEEPSAKE_RECORD_SIZE];
        orb_keepsake_record_t record;
        size_t size = 0;
        if (orb_fs_read("marble", "keepsakes", bytes, sizeof(bytes), &size) == ESP_OK &&
            orb_keepsake_decode(bytes, size, &record)) {
            /* The save records completed stages, not a resumable current stage. */
            snprintf(text, sizeof(text), "%u/3 stages · %u keepsake%s",
                     record.stages_cleared, record.count, record.count == 1 ? "" : "s");
        }
    } else if (orb_fs_ready() && kind != ORB_GAME_BEADS) {
        uint8_t bytes[12];
        size_t size = 0;
        if (orb_fs_read(orb_game_id(kind), score_key(kind), bytes, sizeof(bytes), &size) == ESP_OK &&
            size == sizeof(bytes) && !memcmp(bytes, "OGS1", 4) &&
            decode(bytes + 8) == (decode(bytes + 4) ^ 0x4f524231u))
            snprintf(text, sizeof(text), "Best %lu", (unsigned long)decode(bytes + 4));
    }
    for (unsigned i = 0; i < sizeof(text); ++i) atomic_store(&s_progress[kind][i], text[i]);
}

void orb_games_progress(orb_game_kind_t kind, char *text, size_t capacity)
{
    if (!text || !capacity) return;
    text[0] = '\0';
    if ((unsigned)kind >= ORB_GAME_COUNT) return;
    size_t count = capacity - 1 < 47 ? capacity - 1 : 47;
    for (size_t i = 0; i < count; ++i) text[i] = atomic_load(&s_progress[kind][i]);
    text[count] = '\0';
}

void game_load_score(game_runtime_t *g)
{
    uint8_t record[12];
    size_t size = 0;
    esp_err_t err = orb_fs_read(orb_game_id(g->model.kind), score_key(g->model.kind), record, sizeof(record), &size);
    if (err == ESP_ERR_NOT_FOUND) return;
    if (err == ESP_OK && size == sizeof(record) && !memcmp(record, "OGS1", 4) &&
        decode(record+8) == (decode(record+4) ^ 0x4f524231u)) {
        g->high_score = g->saved_score = decode(record+4);
    } else g->score_error = true;
}

void game_load_garden(game_runtime_t *g)
{
    if (g->model.kind != ORB_GAME_MARBLE) return;
    uint8_t bytes[ORB_KEEPSAKE_RECORD_SIZE];
    orb_keepsake_record_t record;
    size_t size = 0;
    esp_err_t err = orb_fs_read("marble", "keepsakes", bytes, sizeof(bytes), &size);
    if (err == ESP_ERR_NOT_FOUND) return;
    if (err != ESP_OK || !orb_keepsake_decode(bytes, size, &record)) {
        atomic_store(&g->sync->garden_error, true);
        return;
    }
    g->model.game.marble.keepsake_count = record.count;
    g->model.game.marble.stages_cleared = record.stages_cleared;
    for (unsigned i = 0; i < record.count; ++i) {
        g->model.game.marble.keepsakes[i] = (orb_marble_keepsake_t){
            record.items[i].kind, record.items[i].stage, record.items[i].x, record.items[i].y};
    }
}

static void save_snapshot(game_runtime_t *g, game_save_request_t *request)
{
    *request = (game_save_request_t){.high_score = g->high_score,
        .garden_generation = g->garden_generation};
    if (g->kind != ORB_GAME_MARBLE) return;
    request->garden = (orb_keepsake_record_t){.magic = {'O', 'G', 'K', '1'}, .version = 1,
        .count = g->model.game.marble.keepsake_count,
        .stages_cleared = g->model.game.marble.stages_cleared};
    for (unsigned i = 0; i < request->garden.count; ++i) {
        const orb_marble_keepsake_t *item = &g->model.game.marble.keepsakes[i];
        request->garden.items[i].kind = item->kind;
        request->garden.items[i].stage = item->stage;
        request->garden.items[i].x = item->x;
        request->garden.items[i].y = item->y;
    }
}

void game_save_event(game_runtime_t *g, bool stage_cleared, bool ended)
{
    if (orb_games_is_benchmark_mode()) return;
    if (!stage_cleared && !(ended &&
        (g->high_score > atomic_load(&g->sync->persisted_score) ||
         atomic_load(&g->sync->garden_error)))) return;
    if (stage_cleared) ++g->garden_generation;
    game_save_request_t *request = &g->saves[g->sync->save_exchange.producer];
    save_snapshot(g, request);
    request->sequence = ++g->save_sequence;
    game_exchange_publish(&g->sync->save_exchange);
}

static esp_err_t save_garden(game_runtime_t *g, const game_save_request_t *request)
{
    if (request->garden_generation == g->saved_garden_generation) return ESP_OK;
    uint8_t bytes[ORB_KEEPSAKE_RECORD_SIZE];
    size_t size = orb_keepsake_encode(&request->garden, bytes, sizeof(bytes));
    esp_err_t err = size ? orb_fs_write("marble", "keepsakes", bytes, size) : ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) g->saved_garden_generation = request->garden_generation;
    atomic_store(&g->sync->garden_error, err != ESP_OK);
    return err;
}

static esp_err_t save_score(game_runtime_t *g, const game_save_request_t *request)
{
    if (request->high_score <= g->saved_score) return ESP_OK;
    uint8_t record[12] = {'O', 'G', 'S', '1'};
    encode(record+4, request->high_score);
    encode(record+8, request->high_score ^ 0x4f524231u);
    esp_err_t err = orb_fs_write(orb_game_id(g->kind), score_key(g->kind), record, sizeof(record));
    if (err == ESP_OK) {
        g->saved_score = request->high_score;
        atomic_store(&g->sync->persisted_score, g->saved_score);
    }
    return err;
}

static esp_err_t save_records(game_runtime_t *g, const game_save_request_t *request)
{
    /* Both records get an attempt. A garden failure must not lose a score,
     * and each acknowledgement covers only the immutable generation written. */
    esp_err_t garden = save_garden(g, request);
    esp_err_t score = save_score(g, request);
    return garden != ESP_OK ? garden : score;
}

bool game_save_service(game_runtime_t *g, int64_t now_us, esp_err_t *result)
{
    if (orb_games_is_benchmark_mode()) {
        if (result) *result = ESP_OK;
        return true;
    }
    unsigned slot = game_exchange_read(&g->sync->save_exchange);
    const game_save_request_t *request = &g->saves[slot];
    if (request->sequence != g->seen_save_sequence) {
        g->seen_save_sequence = request->sequence;
        g->pending_save = *request;
        /* Anchor to the first event so repeated requests cannot starve a save. */
        if (!g->save_due_us) g->save_due_us = now_us + 250000;
    }
    if (!g->save_due_us || now_us < g->save_due_us) return false;
    g->save_due_us = 0;
    *result = save_records(g, &g->pending_save);
    /* Failure remains unacknowledged, but only a new event or exit retries it. */
    return true;
}

esp_err_t game_save_exit(game_runtime_t *g)
{
    if (orb_games_is_benchmark_mode()) return ESP_OK;
    /* The worker is stopped; exit can include dirty progress newer than the
     * last queued event, without racing the model or a record publication. */
    game_save_request_t request;
    save_snapshot(g, &request);
    return save_records(g, &request);
}

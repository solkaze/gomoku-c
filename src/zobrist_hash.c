#include "zobrist_hash.h"

// 置換表の大きさ (16バイト × 4 × 2^20 = 64MB)
#define BUCKET_BITS 20
#define BUCKET_COUNT (1U << BUCKET_BITS)
#define BUCKET_SIZE 4

typedef struct {
    uint64_t key;
    int32_t score;       // 評価スコア
    uint8_t depth;       // 探索の深さ
    uint8_t bound;       // BoundType
    uint8_t generation;  // 記録したときの探索番号
    uint8_t bestCell;    // 最善手のマス。次に探索するとき最初に調べる
} TtEntry;

_Static_assert(sizeof(TtEntry) == 16, "TtEntryは16バイト");

// 1つのハッシュ値に対応する記録場所。キャッシュライン1本に収める
typedef struct {
    _Alignas(64) TtEntry entries[BUCKET_SIZE];
} TtBucket;

static TtBucket table[BUCKET_COUNT];
static uint8_t currentGeneration;

static uint64_t zobristTable[BOARD_SIZE][BOARD_SIZE][2];

// 乱数生成 (SplitMix64)
static uint64_t nextRandom(uint64_t* state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z          = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z          = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

void ttInit(void) {
    uint64_t state = 20260430;  // 結果を再現できるように固定する
    for (int y = 0; y < BOARD_SIZE; ++y) {
        for (int x = 0; x < BOARD_SIZE; ++x) {
            for (int s = 0; s < 2; ++s) zobristTable[y][x][s] = nextRandom(&state);
        }
    }
}

void ttNewSearch(void) {
    ++currentGeneration;
}

uint64_t ttToggle(uint64_t key, int stone, int y, int x) {
    return key ^ zobristTable[y][x][stone - 1];
}

uint64_t ttHashBoard(int board[][BOARD_SIZE]) {
    uint64_t key = 0;
    for (int y = 0; y < BOARD_SIZE; ++y) {
        for (int x = 0; x < BOARD_SIZE; ++x) {
            if (board[y][x] != STONE_SPACE) key = ttToggle(key, board[y][x], y, x);
        }
    }
    return key;
}

static TtBucket* findBucket(uint64_t key) {
    return &table[key >> (64 - BUCKET_BITS)];
}

// 残す価値。今回の探索で記録したものを優先し、その中では深いものほど高い
static int entryValue(const TtEntry* entry) {
    if (entry->bound == BOUND_NONE) return -1;
    return entry->depth + (entry->generation == currentGeneration ? 256 : 0);
}

void ttStore(uint64_t key, int depth, int score, BoundType bound, int bestCell) {
    TtBucket* bucket = findBucket(key);
    TtEntry* target  = &bucket->entries[0];

    for (int i = 0; i < BUCKET_SIZE; ++i) {
        TtEntry* entry = &bucket->entries[i];
        if (entry->bound != BOUND_NONE && entry->key == key) {
            target = entry;  // 同じ盤面は上書きする
            break;
        }
        if (entryValue(entry) < entryValue(target)) target = entry;
    }

    *target = (TtEntry){.key        = key,
                        .score      = score,
                        .depth      = (uint8_t)depth,
                        .bound      = (uint8_t)bound,
                        .generation = currentGeneration,
                        .bestCell   = (uint8_t)bestCell};
}

bool ttRetrieve(uint64_t key, int depth, int* alpha, int* beta, int* score, bool isMaximizingPlayer, int* bestCell) {
    *bestCell = NO_CELL;

    const TtBucket* bucket = findBucket(key);

    for (int i = 0; i < BUCKET_SIZE; ++i) {
        const TtEntry* entry = &bucket->entries[i];
        if (entry->bound == BOUND_NONE || entry->key != key) continue;

        *bestCell = entry->bestCell;
        if (entry->depth < depth) return false;

        switch ((BoundType)entry->bound) {
            case BOUND_EXACT:
                // 正確なスコアが保存されている場合、そのまま返す
                *score = entry->score;
                return true;
            case BOUND_LOWER:
                // 下限値が保存されている場合、アルファ値を調整
                if (entry->score > *alpha) *alpha = entry->score;
                break;
            case BOUND_UPPER:
                // 上限値が保存されている場合、ベータ値を調整
                if (entry->score < *beta) *beta = entry->score;
                break;
            case BOUND_NONE:
                break;
        }

        // アルファ値とベータ値が逆転している場合、探索をスキップ
        if (*alpha >= *beta) {
            *score = isMaximizingPlayer ? *alpha : *beta;
            return true;
        }
        return false;
    }
    return false;  // 条件に合致するエントリが見つからない
}

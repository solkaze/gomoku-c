#include "zobrist_hash.h"

#include <stdatomic.h>
#include <stddef.h>

// 置換表の大きさ (16バイト × 4 × 2^20 = 64MB)
#define BUCKET_BITS 20
#define BUCKET_COUNT (1U << BUCKET_BITS)
#define BUCKET_SIZE 4

// 複数のスレッドがロックなしで読み書きする。keyには本来の値とdataの排他的論理和を入れ、
// 別々のスレッドが書いたkeyとdataが混ざったエントリは、読むときにキーの不一致として捨てる
typedef struct {
    _Atomic uint64_t key;
    _Atomic uint64_t data;  // packData()の値。0なら未使用
} TtEntry;

_Static_assert(sizeof(TtEntry) == 16, "TtEntryは16バイト");

// dataの中身
typedef struct {
    int score;           // 評価スコア
    int depth;           // 探索の深さ
    BoundType bound;     // 評価スコアの種類
    uint8_t generation;  // 記録したときの探索番号
    int bestCell;        // 最善手のマス。次に探索するとき最初に調べる
} TtData;

static uint64_t packData(TtData data) {
    return (uint64_t)(uint32_t)data.score << 32 | (uint64_t)data.depth << 24 | (uint64_t)data.bound << 16 |
           (uint64_t)data.generation << 8 | (uint64_t)data.bestCell;
}

static TtData unpackData(uint64_t bits) {
    return (TtData){.score      = (int32_t)(uint32_t)(bits >> 32),
                    .depth      = (int)(bits >> 24 & 0xFF),
                    .bound      = (BoundType)(bits >> 16 & 0xFF),
                    .generation = (uint8_t)(bits >> 8),
                    .bestCell   = (int)(bits & 0xFF)};
}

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
static int dataValue(uint64_t bits) {
    if (bits == 0) return -1;
    const TtData data = unpackData(bits);
    return data.depth + (data.generation == currentGeneration ? 256 : 0);
}

void ttStore(uint64_t key, int depth, int score, BoundType bound, int bestCell) {
    TtBucket* bucket = findBucket(key);
    TtEntry* target  = NULL;
    int lowest       = INF;

    for (int i = 0; i < BUCKET_SIZE; ++i) {
        TtEntry* entry      = &bucket->entries[i];
        const uint64_t bits = atomic_load_explicit(&entry->data, memory_order_relaxed);
        if (bits != 0 && (atomic_load_explicit(&entry->key, memory_order_relaxed) ^ bits) == key) {
            target = entry;  // 同じ盤面は上書きする
            break;
        }
        if (dataValue(bits) < lowest) {
            lowest = dataValue(bits);
            target = entry;
        }
    }

    const uint64_t bits = packData((TtData){score, depth, bound, currentGeneration, bestCell});
    atomic_store_explicit(&target->key, key ^ bits, memory_order_relaxed);
    atomic_store_explicit(&target->data, bits, memory_order_relaxed);
}

bool ttRetrieve(uint64_t key, int depth, int* alpha, int* beta, int* score, bool isMaximizingPlayer, int* bestCell) {
    *bestCell        = NO_CELL;
    TtBucket* bucket = findBucket(key);

    for (int i = 0; i < BUCKET_SIZE; ++i) {
        const uint64_t bits = atomic_load_explicit(&bucket->entries[i].data, memory_order_relaxed);
        if (bits == 0 || (atomic_load_explicit(&bucket->entries[i].key, memory_order_relaxed) ^ bits) != key) continue;

        const TtData data = unpackData(bits);
        *bestCell         = data.bestCell;
        if (data.depth < depth) return false;

        switch (data.bound) {
            case BOUND_EXACT:
                // 正確なスコアが保存されている場合、そのまま返す
                *score = data.score;
                return true;
            case BOUND_LOWER:
                // 下限値が保存されている場合、アルファ値を調整
                if (data.score > *alpha) *alpha = data.score;
                break;
            case BOUND_UPPER:
                // 上限値が保存されている場合、ベータ値を調整
                if (data.score < *beta) *beta = data.score;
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

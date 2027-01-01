#include "threat_win.h"

#include <stdatomic.h>

#include "evaluate.h"
#include "four_win.h"
#include "prohibit.h"
#include "zobrist_hash.h"

// 1局面ごとに、四追いで調べる局面数の上限
#define FOUR_WIN_NODES 500

// 結果の記録。全スレッドで共有し、置換表と同じ方法でロックなしで読み書きする (16バイト × 2^21 = 32MB)
#define RECORD_BITS 21

typedef struct {
    _Atomic uint64_t key;   // 本来の値とdataの排他的論理和
    _Atomic uint64_t data;  // 下位から、深さ+1 (8bit)・勝てるか (8bit)・最初の手のマス。0なら未使用
} Record;

static Record records[1 << RECORD_BITS];

// 同じ盤面でも、手番や禁じ手の設定が違えば別の局面として扱うための値
#define PASS_KEY 0x5BD1E995A7C3F11DULL
#define RULE_KEY 0x9E3779B97F4A7C15ULL

typedef struct {
    BitBoard own;
    BitBoard other;
    bool (*shouldStop)(void);
    bool stopped;  // trueになったら、探索中の値は信用できない
} Search;

static Move cellMove(int cell) {
    return (Move){cell / ROW_STRIDE, cell % ROW_STRIDE};
}

static int popCell(UInt256* cells) {
    for (int i = 0; i < 4; ++i) {
        if (cells->limb[i] == 0) continue;
        const int bit = __builtin_ctzll(cells->limb[i]);
        cells->limb[i] &= cells->limb[i] - 1;
        return i * 64 + bit;
    }
    return -1;
}

static uint64_t readRecord(uint64_t key) {
    Record* record      = &records[key >> (64 - RECORD_BITS)];
    const uint64_t data = atomic_load_explicit(&record->data, memory_order_relaxed);
    return (atomic_load_explicit(&record->key, memory_order_relaxed) ^ data) == key ? data : 0;
}

static void writeRecord(uint64_t key, int depth, bool wins, int cell) {
    Record* record      = &records[key >> (64 - RECORD_BITS)];
    const uint64_t data = (uint64_t)cell << 16 | (uint64_t)wins << 8 | (uint64_t)(depth + 1);
    atomic_store_explicit(&record->key, key ^ data, memory_order_relaxed);
    atomic_store_explicit(&record->data, data, memory_order_relaxed);
}

static bool attack(Search* s, uint64_t key, int depth, Move* first);

// 相手がrepliesのどこに受けても勝てるか
static bool beatsReplies(Search* s, uint64_t key, int depth, UInt256 replies) {
    for (int cell; (cell = popCell(&replies)) >= 0;) {
        const Move reply = cellMove(cell);
        setBit(&s->other, reply.y, reply.x);
        Move next;
        const bool wins = judgePut(&s->other, &s->own, reply.y, reply.x) == PUT_FORBIDDEN ||
                          attack(s, ttToggle(key, s->other.stone, reply.y, reply.x), depth, &next);
        removeBit(&s->other, reply.y, reply.x);
        if (!wins) return false;
    }
    return true;
}

// 自分が置いた直後の局面で、相手がどう受けても勝てるか
static bool beatsAllReplies(Search* s, uint64_t key, int depth) {
    const UInt256 empty = emptyCells(&s->own, &s->other);
    if (!u256IsZero(winningCells(&s->other, empty))) return false;

    // 四なら、受けは五連を止める手だけ
    const UInt256 points = winningCells(&s->own, empty);
    const int count      = u256Count(points);
    if (count >= 2) return true;
    if (count == 1) return beatsReplies(s, key, depth, points);

    // 相手が何もしなければ四追いで勝てる手だけを、攻めとして数える
    Move next;
    if (!findFourWin(&s->own, &s->other, key ^ PASS_KEY, FOUR_WIN_NODES, &next)) return false;

    // その手順を邪魔する受けと、四で反撃する受けから調べる。残りの受けは、ほとんどが四追いですぐ負ける
    const Shape theirs   = analyzeShape(s->other.bits, empty, needsExactFive(s->other.stone));
    const UInt256 likely = u256And(empty, fourWinCells());
    const UInt256 fours  = u256AndNot(theirs.four, likely);
    const UInt256 rest   = u256AndNot(empty, u256Or(likely, fours));
    return beatsReplies(s, key, depth, likely) && beatsReplies(s, key, depth, fours) &&
           beatsReplies(s, key, depth, rest);
}

// 自分の手番で、あとdepth手攻めてから四追いで勝てるか
static bool attack(Search* s, uint64_t key, int depth, Move* first) {
    if (s->stopped || s->shouldStop()) {
        s->stopped = true;
        return false;
    }
    if (findFourWin(&s->own, &s->other, key, FOUR_WIN_NODES, first)) return true;
    if (depth == 0) return false;

    const uint64_t record = readRecord(key);
    if (record >> 8 & 0xFF) {
        *first = cellMove((int)(record >> 16));
        return true;
    }
    if ((int)(record & 0xFF) > depth) return false;

    // 相手の四は止めるしかない。止めた後も攻めが続いていればよい
    const UInt256 empty   = emptyCells(&s->own, &s->other);
    const UInt256 threats = winningCells(&s->other, empty);
    const Shape shape     = analyzeShape(s->own.bits, empty, needsExactFive(s->own.stone));
    UInt256 groups[2]     = {shape.three, u256AndNot(shape.four, shape.three)};
    if (u256Count(threats) >= 2) return false;
    if (!u256IsZero(threats)) {
        groups[0] = threats;
        groups[1] = (UInt256){{0}};
    }

    for (int i = 0; i < 2; ++i) {
        for (int cell; (cell = popCell(&groups[i])) >= 0;) {
            const Move move = cellMove(cell);
            setBit(&s->own, move.y, move.x);
            const bool wins = judgePut(&s->own, &s->other, move.y, move.x) != PUT_FORBIDDEN &&
                              beatsAllReplies(s, ttToggle(key, s->own.stone, move.y, move.x), depth - 1);
            removeBit(&s->own, move.y, move.x);

            if (s->stopped) return false;
            if (wins) {
                writeRecord(key, depth, true, cell);
                *first = move;
                return true;
            }
        }
    }
    writeRecord(key, depth, false, 0);
    return false;
}

ThreatResult findThreatWin(const BitBoard* own, const BitBoard* other, uint64_t key, int depth,
                           bool (*shouldStop)(void), Move* first) {
    Search s = {*own, *other, shouldStop, false};
    if (attack(&s, key ^ (uint64_t)check * RULE_KEY, depth, first)) return THREAT_WIN;
    return s.stopped ? THREAT_STOPPED : THREAT_NONE;
}

#include "four_win.h"

#include <string.h>

#include "evaluate.h"
#include "prohibit.h"
#include "zobrist_hash.h"

// 続けて打つ四の最大数
#define MAX_FOURS 20

// 勝てないと分かった局面の記録
#define FAILED_BITS 16

typedef struct {
    uint64_t key;
    int foursLeft;  // この数まで四を打っても勝てなかった。0なら未使用
} FailedEntry;

// 探索の途中の状態は、スレッドごとに持つ
static _Thread_local FailedEntry failed[1 << FAILED_BITS];

static _Thread_local int nodesLeft;

// 最後に見つけた勝ちの手順で、自分と相手が使うマス
static _Thread_local UInt256 lineCells;

void fourWinReset(void) {
    memset(failed, 0, sizeof failed);
}

// 立っているビットを1つ取り出して消す。空なら-1
static int popCell(UInt256* cells) {
    for (int i = 0; i < 4; ++i) {
        if (cells->limb[i] == 0) continue;
        const int bit = __builtin_ctzll(cells->limb[i]);
        cells->limb[i] &= cells->limb[i] - 1;
        return i * 64 + bit;
    }
    return -1;
}

static Move cellMove(int cell) {
    return (Move){cell / ROW_STRIDE, cell % ROW_STRIDE};
}

static bool search(BitBoard* own, BitBoard* other, uint64_t key, int foursLeft, Move* first);

// moveに四を打って勝てるか。相手がすぐ五連にできる場所は、moveで止まっていること
static bool winsWithFour(BitBoard* own, BitBoard* other, uint64_t key, int foursLeft, Move move) {
    bool wins = false;
    setBit(own, move.y, move.x);

    if (judgePut(own, other, move.y, move.x) != PUT_FORBIDDEN) {
        UInt256 points  = winningCells(own, emptyCells(own, other));
        const int count = u256Count(points);

        const UInt256 pointCells = points;
        if (count >= 2) {
            wins = true;  // 一度に1か所しか止められない
        } else if (count == 1) {
            const Move block = cellMove(popCell(&points));
            setBit(other, block.y, block.x);
            // 止める手が禁じ手なら、相手は止められない
            if (judgePut(other, own, block.y, block.x) == PUT_FORBIDDEN) {
                wins = true;
            } else {
                Move next;
                uint64_t nextKey = ttToggle(key, own->stone, move.y, move.x);
                nextKey          = ttToggle(nextKey, other->stone, block.y, block.x);
                wins             = search(own, other, nextKey, foursLeft - 1, &next);
            }
            removeBit(other, block.y, block.x);
        }

        if (wins) {
            lineCells = u256Or(lineCells, pointCells);
            u256Set(&lineCells, cellIndex(move.y, move.x));
        }
    }

    removeBit(own, move.y, move.x);
    return wins;
}

static bool search(BitBoard* own, BitBoard* other, uint64_t key, int foursLeft, Move* first) {
    if (--nodesLeft < 0) return false;

    const UInt256 empty = emptyCells(own, other);
    Shape shape         = analyzeShape(own->bits, empty, needsExactFive(own->stone));
    if (!u256IsZero(shape.five)) {
        *first = cellMove(popCell(&shape.five));
        u256Set(&lineCells, cellIndex(first->y, first->x));
        return true;
    }
    if (foursLeft == 0 || u256IsZero(shape.four)) return false;

    FailedEntry* entry = &failed[key >> (64 - FAILED_BITS)];
    if (entry->key == key && entry->foursLeft >= foursLeft) return false;

    // 相手がすぐ五連にできるなら、そこを止めながら四を作る手しか打てない
    const UInt256 threats = winningCells(other, empty);
    const int threatCount = u256Count(threats);
    UInt256 candidates    = shape.four;
    if (threatCount >= 2) return false;
    if (threatCount == 1) candidates = u256And(candidates, threats);

    // 両端の空いた四を作れる手から調べる
    UInt256 strong = u256And(candidates, shape.openFour);
    UInt256 others = u256AndNot(candidates, strong);
    for (int cell; (cell = popCell(&strong)) >= 0 || (cell = popCell(&others)) >= 0;) {
        const Move move = cellMove(cell);
        if (winsWithFour(own, other, key, foursLeft, move)) {
            *first = move;
            return true;
        }
        if (nodesLeft < 0) return false;  // 調べ切れていないので記録しない
    }

    *entry = (FailedEntry){key, foursLeft};
    return false;
}

bool findFourWin(const BitBoard* own, const BitBoard* other, uint64_t key, int maxNodes, Move* first) {
    BitBoard ownCopy = *own, otherCopy = *other;
    nodesLeft = maxNodes;
    lineCells = (UInt256){{0}};
    return search(&ownCopy, &otherCopy, key, MAX_FOURS, first);
}

UInt256 fourWinCells(void) {
    return lineCells;
}

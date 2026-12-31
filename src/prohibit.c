#include "prohibit.h"

// 置いた石を中心とする1方向の、前後REACHマスの並びだけで、五・四・長連と三の候補が決まる。
// そこで全ての並びの判定を先に計算しておき、対局中は表を引く。
#define REACH 5
#define LINE_LENGTH (2 * REACH + 1)
#define CENTER (1U << REACH)

// 五を作る空点や、達四を作る空点は、置いた石から4マス以内にある
#define POINT_REACH 4

#define SIDE_BITS (2 * REACH)  // 中心を除いたマスの数
#define SIDE_PATTERNS (1 << SIDE_BITS)
#define LINE_PATTERNS 59049  // 3の10乗 (各マスは自分の石・空き・それ以外)

typedef struct {
    uint16_t threePoints;  // 置けば達四になるマス。並びのビット位置で表す。四がある並びでは0
    uint8_t fours;         // 四の数
    bool five;
    bool overline;  // 6つ以上の連続
} LineInfo;

// 添字は、ちょうど5つの連続だけを五とするか
static LineInfo lineTable[2][LINE_PATTERNS];

// ビット列を、各ビットを3進数の1桁とみなした値に変換する表
static uint16_t ternary[SIDE_PATTERNS];

//*====================
//* 表の作成
//*====================

// 中心の石を含む連続の長さ。前後REACHマスまでを数える
static int runLength(uint32_t own) {
    int low = REACH, high = REACH;
    while (low > 0 && (own >> (low - 1) & 1)) --low;
    while (high < LINE_LENGTH - 1 && (own >> (high + 1) & 1)) ++high;
    return high - low + 1;
}

static bool isFiveLength(int length, bool exactFive) {
    return exactFive ? length == 5 : length >= 5;
}

// 置けば中心の石を含む五ができるマス
static uint32_t fivePoints(uint32_t own, uint32_t empty, bool exactFive) {
    uint32_t points  = 0;
    const int length = runLength(own);
    for (int i = REACH - POINT_REACH; i <= REACH + POINT_REACH; ++i) {
        const uint32_t point = 1U << i;
        if (!(empty & point)) continue;

        // 連続が伸びなければ、中心の石とつながっていない
        const int extended = runLength(own | point);
        if (extended > length && isFiveLength(extended, exactFive)) points |= point;
    }
    return points;
}

// 両端に置いて五になる四(達四)か。五になるマスが2つあり、間がちょうど4マス空く
static bool isStraightFour(uint32_t points) {
    return __builtin_popcount(points) == 2 && (points & (points >> 5)) != 0;
}

static LineInfo analyzeLine(uint32_t own, uint32_t empty, bool exactFive) {
    LineInfo info         = {0};
    const int length      = runLength(own);
    const uint32_t points = fivePoints(own, empty, exactFive);

    info.five     = isFiveLength(length, exactFive);
    info.overline = length >= 6;
    info.fours    = (uint8_t)(isStraightFour(points) ? 1 : __builtin_popcount(points));
    if (info.fours > 0) return info;

    for (int i = REACH - POINT_REACH; i <= REACH + POINT_REACH; ++i) {
        const uint32_t point = 1U << i;
        if (!(empty & point) || runLength(own | point) == length) continue;
        if (isStraightFour(fivePoints(own | point, empty & ~point, exactFive))) info.threePoints |= (uint16_t)point;
    }
    return info;
}

// 中心を除いて詰めたビット列
static uint32_t removeCenter(uint32_t line) {
    return (line & (CENTER - 1)) | (line >> (REACH + 1) << REACH);
}

static uint32_t insertCenter(uint32_t side) {
    return (side & (CENTER - 1)) | (side >> REACH << (REACH + 1));
}

static int lineIndex(uint32_t ownSide, uint32_t emptySide) {
    return ternary[ownSide] + 2 * ternary[emptySide];
}

void prohibitInit(void) {
    for (int bits = 1; bits < SIDE_PATTERNS; ++bits) {
        ternary[bits] = (uint16_t)(ternary[bits >> 1] * 3 + (bits & 1));
    }

    for (uint32_t own = 0; own < SIDE_PATTERNS; ++own) {
        for (uint32_t empty = 0; empty < SIDE_PATTERNS; ++empty) {
            if (own & empty) continue;
            for (int exact = 0; exact < 2; ++exact) {
                lineTable[exact][lineIndex(own, empty)] =
                    analyzeLine(insertCenter(own) | CENTER, insertCenter(empty), exact);
            }
        }
    }
}

//*====================
//* 判定
//*====================

static PutResult judgeBlack(const UInt256* own, const UInt256* empty, int y, int x);

// 達四を作れるマスのうち、禁じ手にならないものがあるか。なければ偽の三
static bool isRealThree(const UInt256* own, const UInt256* empty, int y, int x, int d, uint32_t points) {
    for (; points != 0; points &= points - 1) {
        const int step  = __builtin_ctz(points) - REACH;
        const int nextY = y + step * DIRECTIONS[d][0];
        const int nextX = x + step * DIRECTIONS[d][1];

        UInt256 nextOwn = *own, nextEmpty = *empty;
        u256Set(&nextOwn, cellIndex(nextY, nextX));
        u256Reset(&nextEmpty, cellIndex(nextY, nextX));
        if (judgeBlack(&nextOwn, &nextEmpty, nextY, nextX) != PUT_FORBIDDEN) return true;
    }
    return false;
}

static PutResult judgeBlack(const UInt256* own, const UInt256* empty, int y, int x) {
    const LineInfo* table = lineTable[needsExactFive(STONE_BLACK)];
    const LineInfo* lines[DIRECTION_COUNT];
    int fours = 0, threes = 0;
    bool five = false, overline = false;

    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        const int dy = DIRECTIONS[d][0], dx = DIRECTIONS[d][1];
        const uint32_t ownLine   = extractLine(own, y, x, dy, dx, -REACH, REACH + 1);
        const uint32_t emptyLine = extractLine(empty, y, x, dy, dx, -REACH, REACH + 1);

        lines[d] = &table[lineIndex(removeCenter(ownLine), removeCenter(emptyLine))];
        five     = five || lines[d]->five;
        overline = overline || lines[d]->overline;
        fours += lines[d]->fours;
        threes += lines[d]->threePoints != 0;
    }

    if (five) return PUT_FIVE;  // 五は禁じ手より優先
    if ((check & CHOLEN) && overline) return PUT_FORBIDDEN;
    if ((check & SHISHI) && fours >= 2) return PUT_FORBIDDEN;
    if (!(check & SANSAN) || threes < 2) return PUT_NORMAL;

    // 三の形が2つ以上あるときだけ、偽の三を除いて数え直す
    int realThrees = 0;
    for (int d = 0; d < DIRECTION_COUNT && realThrees < 2; ++d) {
        if (isRealThree(own, empty, y, x, d, lines[d]->threePoints)) ++realThrees;
    }
    return realThrees >= 2 ? PUT_FORBIDDEN : PUT_NORMAL;
}

PutResult judgePut(const BitBoard* own, const BitBoard* other, int y, int x) {
    if (own->stone == STONE_BLACK && check != NOKINJITE) {
        const UInt256 empty = emptyCells(own, other);
        return judgeBlack(&own->bits, &empty, y, x);
    }

    // 禁じ手がなければ、5つ以上の連続だけを調べればよい
    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        const uint32_t line = extractLine(&own->bits, y, x, DIRECTIONS[d][0], DIRECTIONS[d][1], -REACH, REACH + 1);
        if (runLength(line) >= 5) return PUT_FIVE;
    }
    return PUT_NORMAL;
}

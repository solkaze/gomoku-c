#include "prohibit.h"

#include "csv_data.h"

static MaskTable threeProhibitMasks;  // 33禁判定
static MaskTable fourProhibitMasks;   // 44禁判定

bool prohibitInit(void) {
    return loadMasks("data/three_prohibit_mask.csv", &threeProhibitMasks) &&
           loadMasks("data/four_prohibit_mask.csv", &fourProhibitMasks);
}

// (y, x)を中心に前後reachマスを調べ、2つ以上のパターンに一致するか
static bool matchesTwice(const MaskTable* table, const BitBoard* own, const UInt256* emptyBits, int y, int x,
                         int reach) {
    int count = 0;

    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        const int dy = DIRECTIONS[d][0], dx = DIRECTIONS[d][1];
        const uint32_t line  = extractLine(&own->bits, y, x, dy, dx, -reach, reach + 1);
        const uint32_t empty = extractLine(emptyBits, y, x, dy, dx, -reach, reach + 1);

        for (int i = 0; i < table->count; ++i) {
            const Mask* mask = &table->masks[i];
            if ((line & mask->range) == mask->stones && (empty & mask->range) == mask->empty) ++count;
        }
    }
    return count >= 2;
}

bool isProhibitedLongLens(const BitBoard* own, int y, int x) {
    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        const int dy = DIRECTIONS[d][0], dx = DIRECTIONS[d][1];
        int longCount = 1;

        // 正方向 (盤外はcheckBitがfalseを返す)
        for (int step = 1; step < 6 && checkBit(own, y + step * dy, x + step * dx); ++step) ++longCount;

        // 負方向
        for (int step = 1; step < 6 && checkBit(own, y - step * dy, x - step * dx); ++step) ++longCount;

        if (longCount >= 6) return true;
    }
    return false;
}

bool isProhibited(const BitBoard* own, const BitBoard* other, int y, int x) {
    const UInt256 emptyBits = emptyCells(own, other);

    if (PROHIBITED_THREE_THREE && matchesTwice(&threeProhibitMasks, own, &emptyBits, y, x, 4)) return true;
    if (PROHIBITED_FOUR_FOUR && matchesTwice(&fourProhibitMasks, own, &emptyBits, y, x, 5)) return true;
    if (PROHIBITED_LONG_LENS && isProhibitedLongLens(own, y, x)) return true;

    return false;
}

#ifndef PROHIBIT_H
#define PROHIBIT_H

#include "bit_board.h"

// 石を置いた結果
typedef enum {
    PUT_NORMAL,     // 勝敗はつかない
    PUT_FIVE,       // 五ができて勝ち
    PUT_FORBIDDEN,  // 禁じ手で負け
} PutResult;

// 判定に使う表を作る
void prohibitInit(void);

// stoneの色は、ちょうど5つの連続だけが五になるか (黒で長連禁が有効な場合)
static inline bool needsExactFive(int stone) {
    return stone == STONE_BLACK && (check & CHOLEN);
}

// ownが(y, x)に置いた石の判定。.libgomoku.cと同じルールで、有効な禁じ手は大域変数checkに従う
PutResult judgePut(const BitBoard* own, const BitBoard* other, int y, int x);

#endif

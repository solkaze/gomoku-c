#ifndef PROHIBIT_H
#define PROHIBIT_H

#include "bit_board.h"

// 禁じ手
#define PROHIBITED_THREE_THREE true
#define PROHIBITED_FOUR_FOUR true
#define PROHIBITED_LONG_LENS false

bool prohibitInit(void);

// 長連禁判定
bool isProhibitedLongLens(const BitBoard* own, int y, int x);

// 禁じ手判定 (ownが(y, x)に置いた側)
bool isProhibited(const BitBoard* own, const BitBoard* other, int y, int x);

#endif

#ifndef ALPHA_BETA_H
#define ALPHA_BETA_H

#include "gomoku_ai.h"

typedef struct {
    Move move;
    int score;
} SearchResult;

// 反復深化探索。maxDepth手まで読むか、timeLimitMsミリ秒が過ぎたら終える (0なら時間無制限)
SearchResult iterativeDeepening(int board[][BOARD_SIZE], int comStone, int oppStone, int maxDepth, int timeLimitMs);

#endif

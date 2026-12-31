#ifndef ZOBRIST_HASH_H
#define ZOBRIST_HASH_H

#include <stdbool.h>
#include <stdint.h>

#include "gomoku_ai.h"

// BOUND_NONEは未使用のエントリを表す
typedef enum { BOUND_NONE, BOUND_EXACT, BOUND_LOWER, BOUND_UPPER } BoundType;

void ttInit(void);

// 新しい手の探索を始める。以前の手で記録したエントリから順に上書きされるようになる
void ttNewSearch(void);

// 盤面全体のハッシュキー
uint64_t ttHashBoard(int board[][BOARD_SIZE]);

// 石を置く、または取り除いた後のハッシュキー
uint64_t ttToggle(uint64_t key, int stone, int y, int x);

// 最善手が分からないことを表すマスの番号
#define NO_CELL 255

void ttStore(uint64_t key, int depth, int score, BoundType bound, int bestCell);

// 記録された評価値で探索を省略できるならtrue。できない場合もalphaとbetaを狭めることがある。
// bestCellには、記録があれば深さによらず以前の最善手を入れる
bool ttRetrieve(uint64_t key, int depth, int* alpha, int* beta, int* score, bool isMaximizingPlayer, int* bestCell);

#endif

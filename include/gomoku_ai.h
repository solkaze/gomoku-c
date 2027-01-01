#ifndef GOMOKU_AI_H
#define GOMOKU_AI_H

#include <limits.h>
#include <stdbool.h>

#include "gomoku.h"

// 無限点(INT型の最大値)
#define INF INT_MAX

// 反復深化の最大深度。通常はその前に制限時間で打ち切る
#define MAX_DEPTH 20

// 1手の制限時間(ミリ秒)
#define TIME_LIMIT_MS 3000

// 最善手が悪いと分かって代わりを探すとき、制限時間の何%まで延ばすか。100なら延ばさない
#define EXTENDED_TIME_PERCENT 150

// 探索に使うスレッド数。0ならCPUの数に合わせ、1なら並列化しない
#define SEARCH_THREADS 0

// 盤面のマスの数
#define CELL_COUNT (BOARD_SIZE * BOARD_SIZE)

// 評価関数用方向
#define DIRECTION_COUNT 4
static const int DIRECTIONS[DIRECTION_COUNT][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};

// 盤面の位置
typedef struct {
    int y;
    int x;
} Move;

// AIの初期化。対局前に1度だけ呼ぶ。パターンファイルを読み込めなければfalse
bool aiInit(void);

#endif

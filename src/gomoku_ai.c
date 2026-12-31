#include "gomoku_ai.h"

#include <stdio.h>
#include <time.h>

#include "alpha_beta.h"
#include "evaluate.h"
#include "prohibit.h"
#include "zobrist_hash.h"

bool aiInit(void) {
    ttInit();
    prohibitInit();
    return evaluateInit();
}

// 最適解探索
static Move findBestMove(int board[][BOARD_SIZE], int comStone, int oppStone) {
    // 反復深化探索を呼び出して最適手を取得
    const SearchResult best = iterativeDeepening(board, comStone, oppStone, MAX_DEPTH, TIME_LIMIT_MS);
    printf("----------\n");
    printf("最終的な最適手: %d, %d\n", best.move.x, best.move.y);
    printf("評価値: %d\n", best.score);
    printf("----------\n");
    return best.move;
}

static void printPutPos(int x, int y) {
    printf("==========\n");
    printf("置いた位置:( %d, %d )\n", x, y);
    printf("==========\n");
}

int calcPutPos(int board[][BOARD_SIZE], int com, int* pos_x, int* pos_y) {
    static bool first = true;

    // 序盤処理の設定
    if (first) {
        first = false;
        if (com == STONE_BLACK) {
            // 初手として中央を指定
            *pos_y = BOARD_SIZE / 2;
            *pos_x = BOARD_SIZE / 2;
            printPutPos(*pos_x, *pos_y);
            return 0;
        }
    }

    struct timespec start, end;
    timespec_get(&start, TIME_UTC);

    // 配置処理
    const int oppStone  = com == STONE_BLACK ? STONE_WHITE : STONE_BLACK;
    const Move bestMove = findBestMove(board, com, oppStone);

    timespec_get(&end, TIME_UTC);
    const long long duration = (end.tv_sec - start.tv_sec) * 1000LL + (end.tv_nsec - start.tv_nsec) / 1000000;
    printf("----------\n");
    printf("処理時間: %lldミリ秒\n", duration);
    printf("----------\n");

    *pos_y = bestMove.y;
    *pos_x = bestMove.x;
    printPutPos(*pos_x, *pos_y);
    return 0;
}

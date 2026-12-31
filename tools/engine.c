// 対局ツール(match.py)から呼ばれる、標準入出力で操作するAI
//   入力 "m y x stone" : 石を置く                 → 出力 0:置いた側の勝ち 1:禁じ手で負け 2:続行
//   入力 "g stone"     : stoneの手番として考える   → 出力 "y x 思考時間(ミリ秒)"
// 引数は1手の制限時間(ミリ秒)、有効にする禁じ手(gomoku.cのcheckと同じ値)、スレッド数
// 勝敗は、対局プログラムと同じ.libgomoku.cで判定する
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "alpha_beta.h"

int check;

// 並列化する前の版にはないので、なければ呼ばない
__attribute__((weak)) void setSearchThreads(int count);

int checkOutPos(int x, int y) {
    return x >= 0 && x < BOARD_SIZE && y >= 0 && y < BOARD_SIZE;
}

// .libgomoku.cの判定
int lenCheck(int board[][BOARD_SIZE], int x, int y);
int isForbidden(int board[][BOARD_SIZE], int x, int y);

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "使い方: engine 制限時間(ミリ秒) 禁じ手 スレッド数\n");
        return 1;
    }
    const int timeLimitMs = atoi(argv[1]);
    check                 = atoi(argv[2]);
    if (setSearchThreads) setSearchThreads(atoi(argv[3]));

    // AIが標準出力に書く探索の記録は捨て、応答だけを元の標準出力に書く
    FILE* reply = fdopen(dup(STDOUT_FILENO), "w");
    if (reply == NULL || freopen("/dev/null", "w", stdout) == NULL || !aiInit()) return 1;

    int board[BOARD_SIZE][BOARD_SIZE] = {0};
    char line[64];
    while (fgets(line, sizeof line, stdin) != NULL) {
        int y, x, stone;
        if (sscanf(line, "m %d %d %d", &y, &x, &stone) == 3) {
            const int forbidden = stone == STONE_BLACK && isForbidden(board, x, y) != NOKINJITE;
            board[y][x]         = stone;
            fprintf(reply, "%d\n", lenCheck(board, x, y) ? 0 : forbidden ? 1 : 2);
        } else if (sscanf(line, "g %d", &stone) == 1) {
            struct timespec start, end;
            clock_gettime(CLOCK_MONOTONIC, &start);
            const SearchResult best = iterativeDeepening(board, stone, 3 - stone, MAX_DEPTH, timeLimitMs);
            clock_gettime(CLOCK_MONOTONIC, &end);
            fprintf(reply, "%d %d %.0f\n", best.move.y, best.move.x,
                    (end.tv_sec - start.tv_sec) * 1e3 + (end.tv_nsec - start.tv_nsec) / 1e6);
        }
        fflush(reply);
    }
    return 0;
}

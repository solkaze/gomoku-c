// 対局ツール(match.py)から呼ばれる、標準入出力で操作するAI
//   入力 "m y x stone" : 石を置く                 → 出力 GameSet (置いた側から見た結果)
//   入力 "g stone"     : stoneの手番として考える   → 出力 "y x 思考時間(ミリ秒)"
// 引数は1手の制限時間(ミリ秒)
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

#include "alpha_beta.h"
#include "evaluate.h"

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "使い方: engine 制限時間(ミリ秒)\n");
        return 1;
    }
    const int timeLimitMs = atoi(argv[1]);

    // AIが標準出力に書く探索の記録は捨て、応答だけを元の標準出力に書く
    FILE* reply = fdopen(dup(STDOUT_FILENO), "w");
    if (reply == NULL || freopen("/dev/null", "w", stdout) == NULL || !aiInit()) return 1;

    int board[BOARD_SIZE][BOARD_SIZE] = {0};
    char line[64];
    while (fgets(line, sizeof line, stdin) != NULL) {
        int y, x, stone;
        if (sscanf(line, "m %d %d %d", &y, &x, &stone) == 3) {
            board[y][x]        = stone;
            const BitBoard own = makeBitBoard(stone, board), other = makeBitBoard(3 - stone, board);
            fprintf(reply, "%d\n", (int)isWin(&own, &other, (Move){y, x}));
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

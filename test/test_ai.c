// AI本体(src/)をリンクして検証するテスト。リポジトリの直下で make test を実行する
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "alpha_beta.h"
#include "evaluate.h"
#include "prohibit.h"

static int failures = 0;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            ++failures;                                                        \
            fprintf(stderr, "NG %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        }                                                                      \
    } while (0)

typedef int Board[BOARD_SIZE][BOARD_SIZE];

static uint32_t randomState = 12345;

static int randomInt(int limit) {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 17;
    randomState ^= randomState << 5;
    return (int)(randomState % (uint32_t)limit);
}

// (y, x)から(dy, dx)方向にcount個並べる
static void putLine(Board board, int stone, int y, int x, int dy, int dx, int count) {
    for (int i = 0; i < count; ++i) board[y + i * dy][x + i * dx] = stone;
}

// 黒から見た評価値
static int evaluateBoard(Board board, bool isBlackTurn) {
    const BitBoard black = makeBitBoard(STONE_BLACK, board), white = makeBitBoard(STONE_WHITE, board);
    return evaluate(&black, &white, isBlackTurn);
}

// ランダムな盤面。四や三が現れやすいように、すき間のある列も足す
static void randomBoard(Board board) {
    memset(board, 0, sizeof(Board));
    for (int i = randomInt(40); i > 0; --i) {
        board[randomInt(BOARD_SIZE)][randomInt(BOARD_SIZE)] = 1 + randomInt(2);
    }
    for (int i = randomInt(5); i > 0; --i) {
        const int y = randomInt(BOARD_SIZE), x = randomInt(BOARD_SIZE), d = randomInt(4), stone = 1 + randomInt(2);
        for (int step = 0; step < 6; ++step) {
            const int ny = y + step * DIRECTIONS[d][0], nx = x + step * DIRECTIONS[d][1];
            if (isInBounds(ny, nx) && randomInt(4)) board[ny][nx] = stone;
        }
    }
}

static GameSet judge(Board board, int comStone, int y, int x) {
    const BitBoard com = makeBitBoard(comStone, board), opp = makeBitBoard(3 - comStone, board);
    return isWin(&com, &opp, (Move){y, x});
}

//--- 256bit演算を1ビットずつの計算と比べる
static void testUInt256(void) {
    static const int shifts[] = {1, 15, 16, 17, 63};

    for (int t = 0; t < 2000; ++t) {
        UInt256 a = {{0}}, b = {{0}};
        for (int i = 0; i < 256; ++i) {
            if (randomInt(2)) u256Set(&a, i);
            if (randomInt(2)) u256Set(&b, i);
        }
        const int n        = shifts[t % 5];
        const UInt256 left = u256ShiftLeft(a, n), right = u256ShiftRight(a, n);
        const UInt256 and = u256And(a, b), or = u256Or(a, b), andNot = u256AndNot(a, b);
        int count = 0;
        bool ok   = true;
        for (int i = 0; i < 256; ++i) {
            const bool x = u256Test(&a, i), y = u256Test(&b, i);
            count += x;
            ok = ok && u256Test(&and, i) == (x && y) && u256Test(&or, i) == (x || y);
            ok = ok && u256Test(&andNot, i) == (x && !y);
            ok = ok && u256Test(&left, i) == (i >= n && u256Test(&a, i - n));
            ok = ok && u256Test(&right, i) == (i + n < 256 && u256Test(&a, i + n));
        }
        CHECK(ok);
        CHECK(u256Count(a) == count);
    }
}

//--- 石の形の分析を、1マスずつ調べる単純な実装と比べる

// (y, x)からd方向のlengthマスにある自分の石の数。相手の石や盤外があれば-1
static int countWindow(Board board, int stone, int y, int x, int d, int length) {
    int count = 0;
    for (int i = 0; i < length; ++i) {
        const int ny = y + i * DIRECTIONS[d][0], nx = x + i * DIRECTIONS[d][1];
        if (!isInBounds(ny, nx) || board[ny][nx] == 3 - stone) return -1;
        count += board[ny][nx] == stone;
    }
    return count;
}

// (y, x)から始まる6マスの両端が空き、中の4マスに自分の石がcount個あるか
static bool isOpenWindow(Board board, int stone, int y, int x, int d, int count) {
    const int endY = y + 5 * DIRECTIONS[d][0], endX = x + 5 * DIRECTIONS[d][1];
    return countWindow(board, stone, y, x, d, 6) == count && board[y][x] == STONE_SPACE &&
           board[endY][endX] == STONE_SPACE;
}

static Shape referenceShape(Board board, int stone) {
    static const int windowScores[6] = {0, 1, 10, 60, 200, 0};
    Shape shape                      = {0};

    for (int y = 0; y < BOARD_SIZE; ++y) {
        for (int x = 0; x < BOARD_SIZE; ++x) {
            const int cell = cellIndex(y, x);
            int fours = 0, threes = 0, both = 0;

            for (int d = 0; d < DIRECTION_COUNT; ++d) {
                const int dy = DIRECTIONS[d][0], dx = DIRECTIONS[d][1];
                const int count = countWindow(board, stone, y, x, d, 5);
                if (count > 0) shape.potential += windowScores[count];
                shape.openThrees += isOpenWindow(board, stone, y, x, d, 3) &&
                                    !(isInBounds(y - dy, x - dx) && isOpenWindow(board, stone, y - dy, x - dx, d, 3));
                if (board[y][x] != STONE_SPACE) continue;

                bool four = false, three = false;
                for (int k = 0; k < 5; ++k) {
                    const int around = countWindow(board, stone, y - k * dy, x - k * dx, d, 5);
                    if (around == 4) u256Set(&shape.five, cell);
                    if (around == 3) four = true;
                }
                for (int k = 1; k <= 4; ++k) {
                    const int startY = y - k * dy, startX = x - k * dx;
                    if (!isInBounds(startY, startX)) continue;
                    if (isOpenWindow(board, stone, startY, startX, d, 3)) u256Set(&shape.openFour, cell);
                    if (isOpenWindow(board, stone, startY, startX, d, 2)) three = true;
                }
                fours += four;
                threes += three;
                both += four && three;
            }

            if (fours >= 1) u256Set(&shape.four, cell);
            if (fours >= 2) u256Set(&shape.fourFour, cell);
            if (threes >= 2) u256Set(&shape.threeThree, cell);
            // 同じ方向だけで四と三を兼ねるものは四三に含めない
            if (fours >= 1 && threes >= 1 && !(fours == 1 && threes == 1 && both == 1)) {
                u256Set(&shape.fourThree, cell);
            }
        }
    }
    return shape;
}

static bool sameCells(UInt256 a, UInt256 b) {
    return u256IsZero(u256Or(u256AndNot(a, b), u256AndNot(b, a)));
}

static void testAnalyzeShape(void) {
    int mismatches = 0;
    for (int t = 0; t < 30000; ++t) {
        Board board;
        randomBoard(board);
        const BitBoard own = makeBitBoard(STONE_BLACK, board), other = makeBitBoard(STONE_WHITE, board);
        const Shape a = analyzeShape(own.bits, emptyCells(&own, &other));
        const Shape b = referenceShape(board, STONE_BLACK);
        if (!sameCells(a.five, b.five) || !sameCells(a.openFour, b.openFour) || !sameCells(a.four, b.four) ||
            !sameCells(a.fourFour, b.fourFour) || !sameCells(a.fourThree, b.fourThree) ||
            !sameCells(a.threeThree, b.threeThree) || a.openThrees != b.openThrees || a.potential != b.potential) {
            ++mismatches;
        }
    }
    CHECK(mismatches == 0);
}

//--- 盤を回転・反転しても、立場を入れ替えても、同じ評価になる
static void testEvaluateSymmetry(void) {
    int mismatches = 0;
    for (int t = 0; t < 30000; ++t) {
        Board board, rotated, mirrored;
        randomBoard(board);
        for (int y = 0; y < BOARD_SIZE; ++y) {
            for (int x = 0; x < BOARD_SIZE; ++x) {
                rotated[x][BOARD_SIZE - 1 - y]  = board[y][x];
                mirrored[y][BOARD_SIZE - 1 - x] = board[y][x];
            }
        }
        const bool isBlackTurn = t % 2;
        const int score        = evaluateBoard(board, isBlackTurn);
        const BitBoard black = makeBitBoard(STONE_BLACK, board), white = makeBitBoard(STONE_WHITE, board);
        if (evaluateBoard(rotated, isBlackTurn) != score || evaluateBoard(mirrored, isBlackTurn) != score ||
            evaluate(&white, &black, !isBlackTurn) != -score) {
            ++mismatches;
        }
    }
    CHECK(mismatches == 0);
}

//--- 次に打つ側を考慮した評価
static void testEvaluateTurn(void) {
    // 端でも、両端の空いた四はどちらの手番でも勝ち
    for (int i = 0; i < BOARD_SIZE; ++i) {
        Board column = {0};
        putLine(column, STONE_WHITE, 5, i, 1, 0, 4);
        CHECK(evaluateBoard(column, true) == -SCORE_FIVE);
        CHECK(evaluateBoard(column, false) == -SCORE_FIVE);
    }

    // 互いに三があれば、次に打つ側が有利
    Board threes = {0};
    putLine(threes, STONE_BLACK, 4, 5, 0, 1, 3);
    putLine(threes, STONE_WHITE, 10, 5, 0, 1, 3);
    CHECK(evaluateBoard(threes, true) > 100000);
    CHECK(evaluateBoard(threes, false) < -100000);

    // 黒に片側の空いた四、白に三が2つ。黒番なら黒の勝ち、白番なら黒に攻めは残らない
    Board race = {0};
    putLine(race, STONE_BLACK, 7, 5, 0, 1, 4);
    race[7][4] = STONE_WHITE;
    putLine(race, STONE_WHITE, 11, 3, 0, 1, 3);
    putLine(race, STONE_WHITE, 2, 11, 1, 0, 3);
    CHECK(evaluateBoard(race, true) == SCORE_FIVE);
    CHECK(evaluateBoard(race, false) < SCORE_FIVE);

    // 2つ空きの二も評価する
    Board split = {0}, alone = {0};
    split[7][6] = split[7][9] = STONE_BLACK;
    alone[7][6] = alone[2][1] = STONE_BLACK;
    CHECK(evaluateBoard(split, true) > evaluateBoard(alone, true));

    // 四四を狙えるのは白だけ (黒は禁じ手)
    for (int stone = STONE_BLACK; stone <= STONE_WHITE; ++stone) {
        Board fork = {0};
        putLine(fork, stone, 7, 8, 0, 1, 3);
        putLine(fork, stone, 8, 7, 1, 0, 3);
        fork[7][11] = fork[11][7] = 3 - stone;
        const int score           = evaluateBoard(fork, stone == STONE_BLACK) * (stone == STONE_BLACK ? 1 : -1);
        CHECK((score > 100000) == (stone == STONE_WHITE));
    }
}

//--- 勝敗と禁じ手
static void testJudge(void) {
    // 三三は黒だけの禁じ手
    for (int stone = STONE_BLACK; stone <= STONE_WHITE; ++stone) {
        Board board = {0};
        putLine(board, stone, 6, 7, 1, 0, 3);
        putLine(board, stone, 6, 6, 1, 1, 3);
        CHECK(judge(board, stone, 7, 7) == (stone == STONE_BLACK ? GAME_LOSE : GAME_CONTINUE));
        CHECK(judge(board, 3 - stone, 7, 7) == (stone == STONE_BLACK ? GAME_WIN : GAME_CONTINUE));

        // 五連が同時にできれば勝ち
        putLine(board, stone, 7, 5, 0, 1, 5);
        CHECK(judge(board, stone, 7, 7) == GAME_WIN);
        CHECK(judge(board, 3 - stone, 7, 7) == GAME_LOSE);
    }

    // 四四
    Board fours = {0};
    putLine(fours, STONE_BLACK, 7, 7, 0, 1, 4);
    putLine(fours, STONE_BLACK, 7, 7, 1, 0, 4);
    CHECK(judge(fours, STONE_BLACK, 7, 7) == GAME_LOSE);

    // 長連
    Board lines = {0};
    putLine(lines, STONE_BLACK, 0, 9, 0, 1, 6);
    putLine(lines, STONE_BLACK, 14, 0, 0, 1, 5);
    const BitBoard black = makeBitBoard(STONE_BLACK, lines);
    CHECK(isProhibitedLongLens(&black, 0, 14));
    CHECK(!isProhibitedLongLens(&black, 14, 0));

    // 行をまたいだ並びは五連ではない
    Board wrapped = {0};
    putLine(wrapped, STONE_WHITE, 3, 12, 0, 1, 3);
    putLine(wrapped, STONE_WHITE, 4, 0, 0, 1, 2);
    CHECK(judge(wrapped, STONE_WHITE, 3, 14) == GAME_CONTINUE);
}

//--- 五連になるマスを、1マスずつ置いて調べた結果と比べる
static void testWinningCells(void) {
    int mismatches = 0;
    for (int t = 0; t < 5000; ++t) {
        Board board = {0};
        for (int i = 0; i < 110; ++i) board[randomInt(BOARD_SIZE)][randomInt(BOARD_SIZE)] = 1 + (randomInt(4) == 0);

        const BitBoard own = makeBitBoard(STONE_BLACK, board), other = makeBitBoard(STONE_WHITE, board);
        const UInt256 wins = winningCells(&own, emptyCells(&own, &other));
        for (int y = 0; y < BOARD_SIZE; ++y) {
            for (int x = 0; x < BOARD_SIZE; ++x) {
                bool expected = false;
                if (board[y][x] == STONE_SPACE) {
                    board[y][x] = STONE_BLACK;
                    expected    = judge(board, STONE_BLACK, y, x) == GAME_WIN;
                    board[y][x] = STONE_SPACE;
                }
                if (u256Test(&wins, cellIndex(y, x)) != expected) ++mismatches;
            }
        }
    }
    CHECK(mismatches == 0);
}

//--- 制限時間を守る
static void testTimeLimit(void) {
    Board board = {0};
    putLine(board, STONE_BLACK, 7, 7, 1, 1, 2);
    putLine(board, STONE_WHITE, 7, 8, 1, -1, 2);

    struct timespec start, end;
    timespec_get(&start, TIME_UTC);
    const SearchResult result = iterativeDeepening(board, STONE_BLACK, STONE_WHITE, MAX_DEPTH, 200);
    timespec_get(&end, TIME_UTC);

    const long long elapsed = (end.tv_sec - start.tv_sec) * 1000LL + (end.tv_nsec - start.tv_nsec) / 1000000;
    CHECK(elapsed < 400);
    CHECK(isInBounds(result.move.y, result.move.x) && board[result.move.y][result.move.x] == STONE_SPACE);
}

//--- 探索
static void testSearch(void) {
    // 自分の四は五連にする
    Board attack = {0};
    putLine(attack, STONE_BLACK, 7, 4, 0, 1, 4);
    putLine(attack, STONE_WHITE, 8, 4, 0, 1, 4);
    const SearchResult win = iterativeDeepening(attack, STONE_BLACK, STONE_WHITE, 3, 0);
    CHECK(win.score == SCORE_FIVE);
    CHECK(win.move.y == 7 && (win.move.x == 3 || win.move.x == 8));

    // 盤の端で相手の四を止める
    Board defend = {0};
    putLine(defend, STONE_BLACK, 5, 14, 1, 0, 4);
    putLine(defend, STONE_WHITE, 7, 7, 1, 1, 2);
    defend[4][14]              = STONE_WHITE;
    const SearchResult blocked = iterativeDeepening(defend, STONE_WHITE, STONE_BLACK, 3, 0);
    CHECK(blocked.move.y == 9 && blocked.move.x == 14);

    // 石のない盤や満局でも、盤内の手か「手なし」を返す
    Board blank = {0}, full = {0};
    const SearchResult opening = iterativeDeepening(blank, STONE_BLACK, STONE_WHITE, 1, 0);
    CHECK(isInBounds(opening.move.y, opening.move.x));
    for (int i = 0; i < CELL_COUNT; ++i) full[i / BOARD_SIZE][i % BOARD_SIZE] = (i / 2 + i / BOARD_SIZE) % 2 + 1;
    CHECK(iterativeDeepening(full, STONE_BLACK, STONE_WHITE, 1, 0).move.y == -1);
}

int main(void) {
    if (!aiInit()) return 1;

    testUInt256();
    testAnalyzeShape();
    testEvaluateSymmetry();
    testEvaluateTurn();
    testJudge();
    testWinningCells();
    testSearch();
    testTimeLimit();

    if (failures > 0) {
        fprintf(stderr, "%d件失敗\n", failures);
        return 1;
    }
    printf("すべて成功\n");
    return 0;
}

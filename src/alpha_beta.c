// 経過時間の測定に、時刻合わせの影響を受けないclock_gettimeを使う
#define _POSIX_C_SOURCE 199309L

#include "alpha_beta.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "evaluate.h"
#include "zobrist_hash.h"

typedef struct {
    BitBoard computer;
    BitBoard opponent;
    uint64_t hashKey;
} Position;

// 調べる手の一覧
typedef struct {
    int count;
    Move moves[CELL_COUNT];
} MoveList;

// 全マスを、前回の着手点から近い順に並べたもの
static Move searchOrder[CELL_COUNT];
static bool searchOrderReady = false;

//*====================
//* 制限時間
//*====================

// 時刻を確認する間隔(局面数)
#define TIME_CHECK_INTERVAL 1024

static long long deadlineMs;  // 0なら無制限
static bool timeUp;           // trueになったら、探索中の値は信用できない
static int nodesUntilTimeCheck;

static long long nowMs(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static bool checkTimeUp(void) {
    if (!timeUp && deadlineMs != 0 && --nodesUntilTimeCheck <= 0) {
        nodesUntilTimeCheck = TIME_CHECK_INTERVAL;
        timeUp              = nowMs() >= deadlineMs;
    }
    return timeUp;
}

//*====================
//* 手の並べ替え
//*====================
// 枝刈りを起こした手は別の局面でも有効なことが多いので、先に調べる

#define BOARD_BITS 256
#define KILLER_COUNT 2
#define HISTORY_LIMIT 1000000

static int history[2][BOARD_BITS];                // 手番とマスごとの、枝刈りを起こした実績
static int killers[MAX_DEPTH + 1][KILLER_COUNT];  // 残り深さごとの、最近枝刈りを起こしたマス

static void resetMoveOrdering(void) {
    memset(history, 0, sizeof history);
    for (int depth = 0; depth <= MAX_DEPTH; ++depth) {
        for (int i = 0; i < KILLER_COUNT; ++i) killers[depth][i] = NO_CELL;
    }
}

static void recordCutoff(int side, int depth, int cell) {
    history[side][cell] += depth * depth;
    if (history[side][cell] > HISTORY_LIMIT) {
        for (int i = 0; i < BOARD_BITS; ++i) history[side][i] /= 2;
    }

    if (killers[depth][0] != cell) {
        killers[depth][1] = killers[depth][0];
        killers[depth][0] = cell;
    }
}

// 置換表の最善手、最近枝刈りを起こした手、実績の多い手の順に並べる。同点なら元の順序を保つ
static void sortMoves(MoveList* list, int side, int depth, int bestCell) {
    int scores[CELL_COUNT];

    for (int i = 0; i < list->count; ++i) {
        const Move move = list->moves[i];
        const int cell  = cellIndex(move.y, move.x);
        const int score = cell == bestCell            ? INF
                          : cell == killers[depth][0] ? INF - 1
                          : cell == killers[depth][1] ? INF - 2
                                                      : history[side][cell];

        int j = i;
        for (; j > 0 && scores[j - 1] < score; --j) {
            scores[j]      = scores[j - 1];
            list->moves[j] = list->moves[j - 1];
        }
        scores[j]      = score;
        list->moves[j] = move;
    }
}

//*====================
//* 候補手
//*====================

// centerから渦巻き状に、盤内のマスを並べる
static void generateSearchOrder(Move center) {
    static const int directions[4][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}};

    int cy = center.y, cx = center.x;
    int steps = 1, index = 0;
    if (isInBounds(cy, cx)) searchOrder[index++] = center;

    while (index < CELL_COUNT) {
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < steps && index < CELL_COUNT; ++j) {
                cy += directions[i][0];
                cx += directions[i][1];
                if (isInBounds(cy, cx)) searchOrder[index++] = (Move){cy, cx};
            }
            if (i % 2 == 1) ++steps;
        }
    }
    searchOrderReady = true;
}

static void listCells(UInt256 cells, MoveList* list) {
    list->count = 0;
    for (int i = 0; i < CELL_COUNT; ++i) {
        const Move move = searchOrder[i];
        if (u256Test(&cells, cellIndex(move.y, move.x))) list->moves[list->count++] = move;
    }
}

// sideの候補手を並べる。すぐ五連にできるなら、その手だけを入れてtrueを返す
static bool listCandidates(const BitBoard* side, const BitBoard* other, MoveList* list) {
    const UInt256 empty = emptyCells(side, other);

    const UInt256 wins = winningCells(side, empty);
    if (!u256IsZero(wins)) {
        listCells(wins, list);
        return true;
    }

    // 相手が次に五連にできるなら、そこを止める以外の手は負けになる
    const UInt256 threats = winningCells(other, empty);
    if (!u256IsZero(threats)) {
        listCells(threats, list);
        return false;
    }

    // 石の近くだけを調べる。近くに空きがなければ全体から選ぶ
    const UInt256 nearby = u256And(empty, nearbyCells(u256Or(side->bits, other->bits)));
    listCells(u256IsZero(nearby) ? empty : nearby, list);
    return false;
}

//*====================
//* 探索
//*====================

static void putStone(Position* pos, BitBoard* side, Move move) {
    setBit(side, move.y, move.x);
    pos->hashKey = ttToggle(pos->hashKey, side->stone, move.y, move.x);
}

static void takeStone(Position* pos, BitBoard* side, Move move) {
    removeBit(side, move.y, move.x);
    pos->hashKey = ttToggle(pos->hashKey, side->stone, move.y, move.x);
}

// 時間切れになったら0を返す。呼び出し側はtimeUpを確認し、その値を使わないこと
static int alphaBeta(Position* pos, int depth, int alpha, int beta, bool isMaximizingPlayer, Move put) {
    if (checkTimeUp()) return 0;

    // 禁じ手かどうかは最後の1手で決まるので、置換表より先に調べる
    switch (isWin(&pos->computer, &pos->opponent, put)) {
        case GAME_WIN:
            return SCORE_FIVE;
        case GAME_LOSE:
            return -SCORE_FIVE;
        case GAME_CONTINUE:
            break;
    }

    int cachedEval, bestCell;
    if (ttRetrieve(pos->hashKey, depth, &alpha, &beta, &cachedEval, isMaximizingPlayer, &bestCell)) return cachedEval;

    if (depth == 0) {
        const int eval = evaluate(&pos->computer, &pos->opponent, isMaximizingPlayer);
        ttStore(pos->hashKey, 0, eval, BOUND_EXACT, NO_CELL);
        return eval;
    }

    BitBoard* side  = isMaximizingPlayer ? &pos->computer : &pos->opponent;
    BitBoard* other = isMaximizingPlayer ? &pos->opponent : &pos->computer;

    MoveList list;
    if (listCandidates(side, other, &list)) return isMaximizingPlayer ? SCORE_FIVE : -SCORE_FIVE;
    if (list.count == 0) return evaluate(&pos->computer, &pos->opponent, isMaximizingPlayer);  // 満局
    sortMoves(&list, isMaximizingPlayer, depth, bestCell);

    const int initialAlpha = alpha, initialBeta = beta;
    int bestEval = isMaximizingPlayer ? -INF : INF;

    for (int i = 0; i < list.count; ++i) {
        const Move move = list.moves[i];
        const int cell  = cellIndex(move.y, move.x);

        putStone(pos, side, move);
        const int eval = alphaBeta(pos, depth - 1, alpha, beta, !isMaximizingPlayer, move);
        takeStone(pos, side, move);
        if (timeUp) return 0;

        if (isMaximizingPlayer ? eval > bestEval : eval < bestEval) {
            bestEval = eval;
            bestCell = cell;
        }
        if (isMaximizingPlayer) {
            if (eval > alpha) alpha = eval;
        } else {
            if (eval < beta) beta = eval;
        }

        if (beta <= alpha) {  // ベータカット・アルファカット
            recordCutoff(isMaximizingPlayer, depth, cell);
            break;
        }
    }

    // 探索窓の外に出た値は、正確な値ではなく上限か下限にすぎない
    const BoundType bound = bestEval <= initialAlpha  ? BOUND_UPPER
                            : bestEval >= initialBeta ? BOUND_LOWER
                                                      : BOUND_EXACT;
    ttStore(pos->hashKey, depth, bestEval, bound, bestCell);
    return bestEval;
}

// 時間切れなら、それまでに調べ終えた手の中の最善を返す。1手も終わっていなければscoreは-INF
static SearchResult searchBestMoveAtDepth(Position* pos, const MoveList* list, int depth) {
    SearchResult best = {list->moves[0], -INF};

    for (int i = 0; i < list->count; ++i) {
        const Move move = list->moves[i];

        putStone(pos, &pos->computer, move);
        const int score = alphaBeta(pos, depth, best.score, INF, false, move);
        takeStone(pos, &pos->computer, move);
        if (timeUp) break;

        if (score > best.score) best = (SearchResult){move, score};
    }
    return best;
}

// moveを先頭に移し、残りの順序は保つ
static void moveToFront(MoveList* list, Move move) {
    for (int i = 0; i < list->count; ++i) {
        if (list->moves[i].y != move.y || list->moves[i].x != move.x) continue;
        memmove(&list->moves[1], &list->moves[0], (size_t)i * sizeof list->moves[0]);
        list->moves[0] = move;
        return;
    }
}

SearchResult iterativeDeepening(int board[][BOARD_SIZE], int comStone, int oppStone, int maxDepth, int timeLimitMs) {
    if (maxDepth > MAX_DEPTH) maxDepth = MAX_DEPTH;
    deadlineMs          = timeLimitMs > 0 ? nowMs() + timeLimitMs : 0;
    timeUp              = false;
    nodesUntilTimeCheck = TIME_CHECK_INTERVAL;

    ttNewSearch();
    resetMoveOrdering();
    if (!searchOrderReady) generateSearchOrder((Move){BOARD_SIZE / 2, BOARD_SIZE / 2});

    // 脅威を検出したら、その近くから順に調べる
    Move priority;
    switch (checkAdvantage(board, comStone, oppStone, &priority)) {
        case ADVANTAGE_COM:
            printf("==攻撃重視==\n");
            generateSearchOrder(priority);
            break;
        case ADVANTAGE_OPP:
            printf("==防衛重視==\n");
            generateSearchOrder(priority);
            break;
        case ADVANTAGE_DRAW:
            break;
    }

    Position pos = {makeBitBoard(comStone, board), makeBitBoard(oppStone, board), ttHashBoard(board)};
    MoveList list;
    const bool canWin = listCandidates(&pos.computer, &pos.opponent, &list);
    if (list.count == 0) return (SearchResult){{-1, -1}, 0};  // 満局

    SearchResult best = {list.moves[0], canWin ? SCORE_FIVE : -INF};
    if (canWin) {
        maxDepth = 0;  // 五連にするだけなので読む必要がない
    } else if (list.count == 1 && maxDepth > 1) {
        maxDepth = 1;  // 選ぶ余地がない
    }

    for (int depth = 0; depth < maxDepth; ++depth) {
        // 深さごとの最適手を、前回の最適手から順に探索
        moveToFront(&list, best.move);
        const SearchResult result = searchBestMoveAtDepth(&pos, &list, depth);
        if (result.score != -INF) best = result;

        // 深さごとの結果を表示（デバッグ用）
        printf("----------\n");
        printf("探索深度: %d%s\n", depth + 1, timeUp ? " (時間切れ)" : "");
        printf("深度 %d の最適手: %d, %d\n", depth + 1, best.move.x, best.move.y);
        printf("評価値: %d\n", best.score);
        printf("----------\n");
        fflush(stdout);

        // 時間切れか、勝敗が確定したら処理を止める
        if (timeUp || best.score >= SCORE_FIVE || best.score <= -SCORE_FIVE) break;
    }

    // 次の手は、今回の着手点の近くから順に調べる
    generateSearchOrder(best.move);

    return best;
}

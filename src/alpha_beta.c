// 経過時間の測定に、時刻合わせの影響を受けないclock_gettimeを使う
#define _POSIX_C_SOURCE 199309L

#include "alpha_beta.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "evaluate.h"
#include "four_win.h"
#include "prohibit.h"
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
#define TIME_CHECK_INTERVAL 64

static long long deadlineMs;       // 0なら無制限
static atomic_bool stopRequested;  // 全スレッドへの中断の合図。trueになったら、探索中の値は信用できない
static _Thread_local int nodesUntilTimeCheck;

static long long nowMs(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static bool isStopped(void) {
    return atomic_load_explicit(&stopRequested, memory_order_relaxed);
}

static void requestStop(void) {
    atomic_store_explicit(&stopRequested, true, memory_order_relaxed);
}

static bool checkStop(void) {
    if (deadlineMs != 0 && --nodesUntilTimeCheck <= 0) {
        nodesUntilTimeCheck = TIME_CHECK_INTERVAL;
        if (nowMs() >= deadlineMs) requestStop();
    }
    return isStopped();
}

//*====================
//* 手の並べ替え
//*====================
// 枝刈りを起こした手は別の局面でも有効なことが多いので、先に調べる。記録はスレッドごとに持つ

#define BOARD_BITS 256
#define KILLER_COUNT 2
#define HISTORY_LIMIT 1000000

static _Thread_local int history[2][BOARD_BITS];                // 手番とマスごとの、枝刈りを起こした実績
static _Thread_local int killers[MAX_DEPTH + 1][KILLER_COUNT];  // 残り深さごとの、最近枝刈りを起こしたマス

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
//* 見込みの薄い手を浅く読む (LMR)
//*====================
// 並べ替えで後ろになった手は、まず浅く読む。今の最善より良さそうなら本来の深さで読み直す

#define REDUCTION_MIN_DEPTH 3  // 残りがこれより浅ければ、減らさずに読む

// 四や三を作る手と、それを防ぐ手。局面を大きく動かすので、後ろにあっても浅くしない
static UInt256 findTacticalCells(const BitBoard* own, const BitBoard* other) {
    const UInt256 empty = emptyCells(own, other);
    const Shape mine    = analyzeShape(own->bits, empty, needsExactFive(own->stone));
    const Shape theirs  = analyzeShape(other->bits, empty, needsExactFive(other->stone));

    const UInt256 attack = u256Or(u256Or(mine.openFour, mine.four), mine.three);
    const UInt256 defend = u256Or(u256Or(theirs.openFour, theirs.fourThree), theirs.fourFour);
    return u256Or(attack, defend);
}

// 何手浅く読むか。indexは並べ替え後の順番
static int reductionFor(int depth, int index) {
    if (depth < REDUCTION_MIN_DEPTH || index < 4) return 0;
    if (depth >= 6 && index >= 40) return 3;
    if (depth >= 4 && index >= 16) return 2;
    return 1;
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

// 四追いで調べる局面数の上限。最初に1度だけ深く調べ、探索の途中では短く済ませる
#define FOUR_WIN_NODES_ROOT 100000
#define FOUR_WIN_NODES_INNER 200

static int alphaBeta(Position* pos, int depth, int alpha, int beta, bool isMaximizingPlayer, Move put);

// 手番の側がmoveに置いた後の評価値。depthは置いた後に読む深さ
// 最初の手以外は(PVS)、今の最善より良いかだけを狭い範囲で確かめ、良さそうなときだけ読み直す
static int searchMove(Position* pos, BitBoard* side, Move move, int depth, int alpha, int beta, bool isMaximizingPlayer,
                      bool isFirst, int reduction) {
    putStone(pos, side, move);
    int eval;
    if (isFirst) {
        eval = alphaBeta(pos, depth, alpha, beta, !isMaximizingPlayer, move);
    } else {
        const int low = isMaximizingPlayer ? alpha : beta - 1, high = low + 1;
        eval = alphaBeta(pos, depth - reduction, low, high, !isMaximizingPlayer, move);
        if (reduction > 0 && !isStopped() && (isMaximizingPlayer ? eval > alpha : eval < beta)) {
            eval = alphaBeta(pos, depth, low, high, !isMaximizingPlayer, move);
        }
        if (!isStopped() && eval > alpha && eval < beta) {
            eval = alphaBeta(pos, depth, alpha, beta, !isMaximizingPlayer, move);
        }
    }
    takeStone(pos, side, move);
    return eval;
}

// 中断の合図があれば0を返す。呼び出し側はisStopped()を確認し、その値を使わないこと
static int alphaBeta(Position* pos, int depth, int alpha, int beta, bool isMaximizingPlayer, Move put) {
    if (checkStop()) return 0;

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

    // 四を打ち続けて勝てる局面なら、読む深さによらず勝ちが確定する
    Move fourWin;
    if (findFourWin(side, other, pos->hashKey, FOUR_WIN_NODES_INNER, &fourWin)) {
        const int score = isMaximizingPlayer ? SCORE_FIVE : -SCORE_FIVE;
        ttStore(pos->hashKey, MAX_DEPTH, score, BOUND_EXACT, cellIndex(fourWin.y, fourWin.x));
        return score;
    }

    sortMoves(&list, isMaximizingPlayer, depth, bestCell);

    UInt256 tactical = {{0}};
    if (depth >= REDUCTION_MIN_DEPTH) tactical = findTacticalCells(side, other);

    const int initialAlpha = alpha, initialBeta = beta;
    int bestEval = isMaximizingPlayer ? -INF : INF;

    for (int i = 0; i < list.count; ++i) {
        const Move move = list.moves[i];
        const int cell  = cellIndex(move.y, move.x);

        const int reduction = u256Test(&tactical, cell) ? 0 : reductionFor(depth, i);
        const int eval = searchMove(pos, side, move, depth - 1, alpha, beta, isMaximizingPlayer, i == 0, reduction);
        if (isStopped()) return 0;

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

// 中断されたら、それまでに調べ終えた手の中の最善を返す。1手も終わっていなければscoreは-INF
static SearchResult searchBestMoveAtDepth(Position* pos, const MoveList* list, int depth) {
    SearchResult best = {list->moves[0], -INF};

    for (int i = 0; i < list->count; ++i) {
        const Move move = list->moves[i];

        const int score = searchMove(pos, &pos->computer, move, depth, best.score, INF, true, i == 0, 0);
        if (isStopped()) break;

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

//*====================
//* 並列化
//*====================
// 全スレッドが同じ局面を、置換表を共有しながら別々に読む。あるスレッドが調べた結果を他のスレッドが
// 使えるので、全体として速く深く読める。同じ所ばかり調べないように、読む深さと手の順序をずらす

#define MAX_THREADS 64

typedef struct {
    int id;  // 0は呼び出し元のスレッド
    int maxDepth;
    int completedDepth;  // 最後まで読み終えた深さ
    Position pos;
    MoveList list;
    SearchResult best;
} Worker;

static Worker workers[MAX_THREADS];
static int requestedThreads = SEARCH_THREADS;

void setSearchThreads(int count) {
    requestedThreads = count;
}

static int threadCount(void) {
    const long count = requestedThreads > 0 ? requestedThreads : sysconf(_SC_NPROCESSORS_ONLN);
    return count < 1 ? 1 : count > MAX_THREADS ? MAX_THREADS : (int)count;
}

// 先頭以外の手をoffset個ずらす
static void rotateMoves(MoveList* list, int offset) {
    MoveList original = *list;
    const int others  = list->count - 1;
    for (int i = 0; i < others; ++i) list->moves[1 + i] = original.moves[1 + (i + offset) % others];
}

static void printDepthResult(const Worker* worker, int depth) {
    printf("----------\n");
    printf("探索深度: %d%s\n", depth + 1, isStopped() ? " (中断)" : "");
    printf("深度 %d の最適手: %d, %d\n", depth + 1, worker->best.move.x, worker->best.move.y);
    printf("評価値: %d\n", worker->best.score);
    printf("----------\n");
    fflush(stdout);
}

static void* runWorker(void* argument) {
    Worker* worker      = argument;
    const bool isMain   = worker->id == 0;
    nodesUntilTimeCheck = TIME_CHECK_INTERVAL;
    resetMoveOrdering();
    fourWinReset();
    if (!isMain) rotateMoves(&worker->list, worker->id);

    // 半分のスレッドは1手深い所から始める
    for (int depth = worker->id % 2; depth < worker->maxDepth; ++depth) {
        // 深さごとの最適手を、前回の最適手から順に探索
        moveToFront(&worker->list, worker->best.move);
        const SearchResult result = searchBestMoveAtDepth(&worker->pos, &worker->list, depth);
        if (result.score != -INF) worker->best = result;
        if (!isStopped()) worker->completedDepth = depth + 1;

        // 深さごとの結果を表示（デバッグ用）
        if (isMain) printDepthResult(worker, depth);

        // 勝ちが見つかれば全スレッドを止める。負けが確定したときも、それ以上読まない
        if (worker->best.score >= SCORE_FIVE) requestStop();
        if (isStopped() || worker->best.score <= -SCORE_FIVE) break;
    }

    if (isMain) requestStop();
    return NULL;
}

// 全スレッドで探索し、最も信頼できる結果を返す
static SearchResult searchInParallel(const Position* pos, const MoveList* list, int maxDepth) {
    pthread_t threads[MAX_THREADS];
    const int wanted = maxDepth > 1 ? threadCount() : 1;
    int started      = 1;

    for (int i = 0; i < wanted; ++i) {
        workers[i] = (Worker){i, maxDepth, 0, *pos, *list, {list->moves[0], -INF}};
    }
    // スレッドを作れなければ、作れた数だけで続ける
    while (started < wanted && pthread_create(&threads[started], NULL, runWorker, &workers[started]) == 0) ++started;
    runWorker(&workers[0]);
    for (int i = 1; i < started; ++i) pthread_join(threads[i], NULL);

    // 勝ちを見つけたスレッドを優先し、なければ最も深く読み終えたスレッドに従う
    const Worker* chosen = &workers[0];
    for (int i = 1; i < started; ++i) {
        const bool wins = workers[i].best.score >= SCORE_FIVE, chosenWins = chosen->best.score >= SCORE_FIVE;
        if (wins != chosenWins ? wins : workers[i].completedDepth > chosen->completedDepth) chosen = &workers[i];
    }
    return chosen->best;
}

SearchResult iterativeDeepening(int board[][BOARD_SIZE], int comStone, int oppStone, int maxDepth, int timeLimitMs) {
    if (maxDepth > MAX_DEPTH) maxDepth = MAX_DEPTH;
    atomic_store(&stopRequested, false);
    deadlineMs = timeLimitMs > 0 ? nowMs() + timeLimitMs : 0;

    ttNewSearch();
    fourWinReset();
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

    // 四を打ち続けて勝てるなら、それ以上読む必要がない
    Move fourWin;
    if (!canWin && findFourWin(&pos.computer, &pos.opponent, pos.hashKey, FOUR_WIN_NODES_ROOT, &fourWin)) {
        printf("==四追いで勝ち==\n");
        best     = (SearchResult){fourWin, SCORE_FIVE};
        maxDepth = 0;
    }

    if (maxDepth > 0) best = searchInParallel(&pos, &list, maxDepth);

    // 次の手は、今回の着手点の近くから順に調べる
    generateSearchOrder(best.move);

    return best;
}

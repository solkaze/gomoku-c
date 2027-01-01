// 経過時間の測定に、時刻合わせの影響を受けないclock_gettimeを使う
#define _POSIX_C_SOURCE 199309L

#include "alpha_beta.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "evaluate.h"
#include "four_win.h"
#include "prohibit.h"
#include "threat_win.h"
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

#define BOARD_BITS 256

// 時刻を確認する間隔(局面数)
#define TIME_CHECK_INTERVAL 64

static long long startMs;
static long long deadlineMs;        // 通常の期限。0なら無制限
static long long hardDeadlineMs;    // 延長したときの期限
static atomic_bool needsMoreTime;   // 最善手が悪いと分かり、代わりの手を探している間だけtrue
static atomic_bool stopRequested;   // 全スレッドへの中断の合図。trueになったら、探索中の値は信用できない
static _Thread_local int nodesUntilTimeCheck;

// 打つと相手に必勝手順がある最初の手。追い詰め探索が見つけて記録する
static atomic_bool refuted[BOARD_BITS];
static atomic_int refutedCount;
static atomic_int lastRefuted;  // 最後に見つけた(負かすのが最も難しかった)手のマス

// このスレッドが調べている最初の手。途中で負けと分かれば、その手の探索だけをやめる
static _Thread_local int watchedCell = NO_CELL;
static _Thread_local bool abandoned;

static long long nowMs(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static bool isRefuted(Move move) {
    return atomic_load_explicit(&refuted[cellIndex(move.y, move.x)], memory_order_relaxed);
}

static bool isStopRequested(void) {
    return atomic_load_explicit(&stopRequested, memory_order_relaxed);
}

static bool isStopped(void) {
    return abandoned || isStopRequested();
}

static void requestStop(void) {
    atomic_store_explicit(&stopRequested, true, memory_order_relaxed);
}

static bool checkStop(void) {
    if (--nodesUntilTimeCheck <= 0) {
        nodesUntilTimeCheck = TIME_CHECK_INTERVAL;
        if (deadlineMs != 0) {
            const long long now = nowMs();
            if (now >= hardDeadlineMs || (now >= deadlineMs && !atomic_load(&needsMoreTime))) requestStop();
        }
        if (watchedCell != NO_CELL && atomic_load_explicit(&refuted[watchedCell], memory_order_relaxed)) {
            abandoned = true;
        }
    }
    return isStopped();
}

//*====================
//* 手の並べ替え
//*====================
// 枝刈りを起こした手は別の局面でも有効なことが多いので、先に調べる。記録はスレッドごとに持つ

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

// 最善手の評価値がこれより大きく下がったら、代わりの手を探すために時間を延ばす
#define SCORE_DROP 400

// 中断されたら、それまでに調べ終えた手の中の最善を返す。1手も終わっていなければscoreは-INF
// watchesDropがtrueなら、最善の評価値がexpectedより大きく下がっている間は制限時間を延ばす
static SearchResult searchBestMoveAtDepth(Position* pos, const MoveList* list, int depth, bool watchesDrop,
                                          int expected) {
    SearchResult best = {list->moves[0], -INF};
    bool isFirst      = true;

    for (int i = 0; i < list->count && !isStopRequested(); ++i) {
        const Move move = list->moves[i];
        if (isRefuted(move)) continue;

        watchedCell     = cellIndex(move.y, move.x);
        const int score = searchMove(pos, &pos->computer, move, depth, best.score, INF, true, isFirst, 0);
        watchedCell     = NO_CELL;
        const bool lost = abandoned;
        abandoned       = false;
        if (isStopRequested()) break;
        if (lost) {
            if (watchesDrop) atomic_store(&needsMoreTime, true);
            continue;
        }

        isFirst = false;
        if (score > best.score) best = (SearchResult){move, score};

        // 調べている間に最善手が負けと分かったら、初めからやり直す。同じ局面は置換表ですぐ終わる
        if (isRefuted(best.move)) {
            best    = (SearchResult){list->moves[0], -INF};
            isFirst = true;
            i       = -1;
            if (watchesDrop) atomic_store(&needsMoreTime, true);
            continue;
        }
        if (watchesDrop) atomic_store(&needsMoreTime, (long long)best.score < (long long)expected - SCORE_DROP);
    }
    if (watchesDrop && !isStopRequested()) atomic_store(&needsMoreTime, false);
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
    bool verifies;       // 追い詰めの確認も自分で行うか
    Position pos;
    MoveList list;
    SearchResult best;
} Worker;

static Worker workers[MAX_THREADS];
static atomic_int focusCell;     // 今の最善手のマス。追い詰め探索が優先して確かめる
static long long focusSinceMs;   // focusCellが今のマスになった時刻。メインのスレッドだけが使う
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

//*====================
//* 追い詰めの確認
//*====================
// 自分に追い詰めの勝ちがあるかと、打とうとする手が相手の追い詰めを許さないかを、通常の探索と並行して調べる

#define THREAT_MAX_DEPTH 16

// 専用のスレッドがないとき、この深さから最善手を確かめる
#define VERIFY_FROM_DEPTH 3

// 追い詰め探索だけを行うスレッドの割合と、それに必要なスレッド数
#define THREAT_THREAD_DIVISOR 4
#define THREAT_THREADS_FROM 4

// 制限時間のうち、自分の勝ちを探す時間と、専用のスレッドがないときに最善手を確かめる時間の上限(%)
#define OWN_THREAT_PERCENT 40
#define OWN_THREAT_PERCENT_SINGLE 8
#define VERIFY_PERCENT_SINGLE 6

// 最後に選んだ手を、打つ前に確かめる時間の上限(%)
#define VERIFY_PERCENT_FINAL 10

typedef struct {
    bool findsOwnWin;  // 最初に自分の勝ちを探すか
    bool followsBest;  // 常に今の最善手を優先して確かめるか
    Position pos;
    MoveList list;
} ThreatWorker;

static ThreatWorker threatWorkers[MAX_THREADS];
static atomic_int nextTask;            // 候補手を浅い順に分担するための番号
static atomic_int ownThreatWin;        // 自分の追い詰めの最初の手。なければNO_CELL
static _Thread_local long long sliceEndMs;  // このスレッドが今の確認をやめる時刻
static _Thread_local bool sliceFollows;     // 最善手がsliceFocusから変わったらやめるか
static _Thread_local int sliceFocus;

static bool sliceEnded(void) {
    return isStopRequested() || (sliceFollows && atomic_load(&focusCell) != sliceFocus) ||
           nowMs() >= sliceEndMs;
}

static void findOwnThreatWin(const Position* pos, long long endMs) {
    sliceEndMs   = endMs;
    sliceFollows = false;
    for (int depth = 1; depth <= THREAT_MAX_DEPTH; ++depth) {
        Move first;
        const ThreatResult result =
            findThreatWin(&pos->computer, &pos->opponent, pos->hashKey, depth, sliceEnded, &first);
        if (result == THREAT_WIN) {
            atomic_store(&ownThreatWin, cellIndex(first.y, first.x));
            requestStop();
        }
        if (result != THREAT_NONE) return;
    }
}

// moveに打つと相手が追い詰めで勝てるなら、その手を候補から外す
static ThreatResult verifyMove(const Position* pos, Move move, int depth) {
    if (isRefuted(move)) return THREAT_WIN;

    Position after = *pos;
    putStone(&after, &after.computer, move);
    Move first;
    const bool isForbidden    = judgePut(&after.computer, &after.opponent, move.y, move.x) == PUT_FORBIDDEN;
    const ThreatResult result = isForbidden ? THREAT_WIN
                                            : findThreatWin(&after.opponent, &after.computer, after.hashKey, depth,
                                                            sliceEnded, &first);
    if (result == THREAT_WIN) {
        const int cell = cellIndex(move.y, move.x);
        if (!isForbidden) {
            atomic_store(&lastRefuted, cell);
            ttStore(after.hashKey, MAX_DEPTH, -SCORE_FIVE, BOUND_EXACT, cellIndex(first.y, first.x));
        }
        if (!atomic_exchange(&refuted[cell], true)) atomic_fetch_add(&refutedCount, 1);
    }
    return result;
}

static void verifyDeeper(const Position* pos, Move move, int depth) {
    while (depth <= THREAT_MAX_DEPTH && verifyMove(pos, move, depth) == THREAT_NONE) ++depth;
}

static void* runThreatWorker(void* argument) {
    const ThreatWorker* worker = argument;
    const int count            = worker->list.count;
    fourWinReset();

    if (worker->findsOwnWin) {
        findOwnThreatWin(&worker->pos, startMs + (deadlineMs - startMs) * OWN_THREAT_PERCENT / 100);
    }

    sliceEndMs    = hardDeadlineMs;
    sliceFollows  = worker->followsBest;
    int lastFocus = NO_CELL;
    while (!isStopRequested()) {
        sliceFocus = atomic_load(&focusCell);
        if (worker->followsBest && sliceFocus != lastFocus) {
            const int focus = lastFocus = sliceFocus;
            verifyDeeper(&worker->pos, (Move){focus / ROW_STRIDE, focus % ROW_STRIDE}, 1);
            continue;
        }

        // 残りは、すべての候補手を浅い方から順に確かめる
        const int task = atomic_fetch_add(&nextTask, 1), depth = task / count + 1;
        if (depth > THREAT_MAX_DEPTH) {
            if (!worker->followsBest) break;
            nanosleep(&(struct timespec){0, 1000000}, NULL);
            continue;
        }
        verifyMove(&worker->pos, worker->list.moves[task % count], depth);
    }
    return NULL;
}

// 専用のスレッドがないときに、決まった時間だけ最善手を確かめる
static void verifyInSlice(const Position* pos, Move move, int percent) {
    sliceEndMs = nowMs() + (deadlineMs - startMs) * percent / 100;
    if (sliceEndMs > hardDeadlineMs) sliceEndMs = hardDeadlineMs;
    sliceFollows = false;
    verifyDeeper(pos, move, 1);
}

static void printDepthResult(const Worker* worker, int depth) {
    printf("----------\n");
    printf("探索深度: %d%s\n", depth + 1, isStopRequested() ? " (中断)" : "");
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

    if (worker->verifies) {
        findOwnThreatWin(&worker->pos, startMs + (deadlineMs - startMs) * OWN_THREAT_PERCENT_SINGLE / 100);
    }

    // 評価値は読む深さの偶奇で大きく変わるので、下がったかどうかは2つ前の深さと比べる
    int scores[2] = {-INF, -INF};

    bool verified[BOARD_BITS] = {false};  // 自分で確かめ終えた手。同じ手に何度も時間を使わない

    // 半分のスレッドは1手深い所から始める
    for (int depth = worker->id % 2; depth < worker->maxDepth && !isStopRequested(); ++depth) {
        // 深さごとの最適手を、前回の最適手から順に探索
        moveToFront(&worker->list, worker->best.move);
        const SearchResult result =
            searchBestMoveAtDepth(&worker->pos, &worker->list, depth, isMain && deadlineMs != 0, scores[depth % 2]);
        if (result.score != -INF) worker->best = result;
        if (!isStopRequested()) {
            worker->completedDepth = depth + 1;
            scores[depth % 2]      = worker->best.score;
        }
        if (isMain) {
            const int cell = cellIndex(worker->best.move.y, worker->best.move.x);
            if (atomic_exchange(&focusCell, cell) != cell) focusSinceMs = nowMs();
        }

        // 深さごとの結果を表示（デバッグ用）
        if (isMain) printDepthResult(worker, depth);

        // どう打っても負けるなら、それ以上読まない
        if (atomic_load(&refutedCount) >= worker->list.count) break;

        // 時間切れのときも、最後に選んだ手だけは確かめる
        const int bestCell = cellIndex(worker->best.move.y, worker->best.move.x);
        if (worker->verifies && depth >= VERIFY_FROM_DEPTH && abs(worker->best.score) < SCORE_FIVE &&
            !verified[bestCell]) {
            verified[bestCell]    = true;
            const bool wasStopped = isStopRequested();
            atomic_store(&stopRequested, false);
            verifyInSlice(&worker->pos, worker->best.move, VERIFY_PERCENT_SINGLE);
            if (wasStopped && !isRefuted(worker->best.move)) requestStop();
        }

        // 最善手が負けと分かったら、その手を外して同じ深さを読み直す
        if (isRefuted(worker->best.move) && !isStopRequested()) {
            if (isMain && deadlineMs != 0) atomic_store(&needsMoreTime, true);
            --depth;
            continue;
        }

        // 勝ちが見つかれば全スレッドを止める。負けが確定したときも、それ以上読まない
        if (worker->best.score >= SCORE_FIVE) requestStop();
        if (worker->best.score <= -SCORE_FIVE) break;
    }

    if (isMain) requestStop();
    return NULL;
}

// 追い詰め探索が、moveを十分な時間をかけて確かめ終えているか
static bool isVerified(Move move) {
    return atomic_load(&focusCell) == cellIndex(move.y, move.x) &&
           nowMs() - focusSinceMs >= (deadlineMs - startMs) * VERIFY_PERCENT_FINAL / 100;
}

// 最も信頼できる結果を持つスレッドを選ぶ。どのスレッドの手も負けと分かっていればNULL
static const Worker* chooseWorker(int count) {
    // 勝ちを見つけたスレッドを優先し、なければ最も深く読み終えたスレッドに従う。負けと分かった手は選ばない
    const Worker* chosen = NULL;
    for (int i = 0; i < count; ++i) {
        if (isRefuted(workers[i].best.move)) continue;
        if (chosen == NULL) {
            chosen = &workers[i];
            continue;
        }
        const bool wins = workers[i].best.score >= SCORE_FIVE, chosenWins = chosen->best.score >= SCORE_FIVE;
        if (wins != chosenWins ? wins : workers[i].completedDepth > chosen->completedDepth) chosen = &workers[i];
    }
    return chosen;
}

// 全スレッドで探索し、最も信頼できる結果を返す
static SearchResult searchInParallel(const Position* pos, const MoveList* list, int maxDepth) {
    pthread_t threads[MAX_THREADS], threatThreads[MAX_THREADS];
    const int total = maxDepth > 1 ? threadCount() : 1;
    int started = 1, threatStarted = 0;

    // 追い詰めの確認は終わる時刻が決まっていないので、制限時間があるときだけ行う
    const bool usesThreats = maxDepth > 1 && deadlineMs != 0;
    const int threatWanted = usesThreats && total >= THREAT_THREADS_FROM ? total / THREAT_THREAD_DIVISOR : 0;
    const int wanted       = total - threatWanted;

    for (int i = 0; i < threatWanted; ++i) {
        threatWorkers[i] = (ThreatWorker){i == 0, i == threatWanted - 1, *pos, *list};
        if (pthread_create(&threatThreads[i], NULL, runThreatWorker, &threatWorkers[i]) != 0) break;
        ++threatStarted;
    }

    for (int i = 0; i < wanted; ++i) {
        workers[i] = (Worker){.id       = i,
                              .maxDepth = maxDepth,
                              .verifies = i == 0 && usesThreats && threatStarted == 0,
                              .pos      = *pos,
                              .list     = *list,
                              .best     = {list->moves[0], -INF}};
    }
    // スレッドを作れなければ、作れた数だけで続ける
    while (started < wanted && pthread_create(&threads[started], NULL, runWorker, &workers[started]) == 0) ++started;
    runWorker(&workers[0]);
    for (int i = 1; i < started; ++i) pthread_join(threads[i], NULL);
    for (int i = 0; i < threatStarted; ++i) pthread_join(threatThreads[i], NULL);

    const int winCell = atomic_load(&ownThreatWin);
    if (winCell != NO_CELL) {
        printf("==追い詰めで勝ち==\n");
        return (SearchResult){{winCell / ROW_STRIDE, winCell % ROW_STRIDE}, SCORE_FIVE};
    }

    const Worker* chosen = chooseWorker(started);
    while (chosen != NULL && threatStarted > 0 && abs(chosen->best.score) < SCORE_FIVE && !isVerified(chosen->best.move)) {
        atomic_store(&stopRequested, false);
        verifyInSlice(pos, chosen->best.move, VERIFY_PERCENT_FINAL);
        requestStop();
        if (!isRefuted(chosen->best.move)) break;
        chosen = chooseWorker(started);
    }
    if (chosen != NULL) return chosen->best;

    // どのスレッドの手も負けなら、まだ負けと分かっていない手を選ぶ
    for (int i = 0; i < list->count; ++i) {
        if (!isRefuted(workers[0].list.moves[i])) return (SearchResult){workers[0].list.moves[i], -SCORE_FIVE + 1};
    }
    // すべて負けなら、負かすのが最も難しかった手で粘る
    const int cell = atomic_load(&lastRefuted);
    if (cell == NO_CELL) return workers[0].best;
    return (SearchResult){{cell / ROW_STRIDE, cell % ROW_STRIDE}, -SCORE_FIVE};
}

SearchResult iterativeDeepening(int board[][BOARD_SIZE], int comStone, int oppStone, int maxDepth, int timeLimitMs) {
    if (maxDepth > MAX_DEPTH) maxDepth = MAX_DEPTH;
    atomic_store(&stopRequested, false);
    startMs        = nowMs();
    deadlineMs     = timeLimitMs > 0 ? startMs + timeLimitMs : 0;
    hardDeadlineMs = startMs + timeLimitMs * (long long)EXTENDED_TIME_PERCENT / 100;
    atomic_store(&needsMoreTime, false);
    for (int i = 0; i < BOARD_BITS; ++i) atomic_store(&refuted[i], false);
    atomic_store(&refutedCount, 0);
    atomic_store(&lastRefuted, NO_CELL);
    atomic_store(&focusCell, NO_CELL);
    atomic_store(&nextTask, 0);
    atomic_store(&ownThreatWin, NO_CELL);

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

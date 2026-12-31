#include "evaluate.h"

#include "csv_data.h"
#include "prohibit.h"

//*====================
//* 定数
//*====================

// 四・三を探すパターンのビット数。ビットiは起点の石から(i - PATTERN_ORIGIN)マス先を表す
#define PATTERN_BITS 8
#define PATTERN_ORIGIN 2

// 連続5マスの中にある自分の石の数ごとの点数 (相手の石や盤外を含む5マスは数えない)
#define SCORE_WINDOW_ONE 1
#define SCORE_WINDOW_TWO 10
#define SCORE_WINDOW_THREE 60
#define SCORE_WINDOW_FOUR 200

// 次に打つ側は、並びの点数を1/TEMPO_DIVISORだけ割り増しする
#define TEMPO_DIVISOR 4

#define SCORE_OPEN_FOUR 500000    // 次の手で両端の空いた四ができる
#define SCORE_FORK 300000         // 次の手で四四か四三ができる。または三が2つあって止めきれない
#define SCORE_DOUBLE_THREE 20000  // 次の手で三三ができる。または2つの三に四で対抗できる
#define SCORE_THREAT 1500         // 相手の三や、四四・四三の狙いを防ぐ必要がある

//*====================
//* 読み込んだパターン
//*====================

static MaskTable fourOpenMasks;
static MaskTable fourJumpMasks;
static MaskTable fourCloseMasks;
static MaskTable threeOpenMasks;
static MaskTable threeJumpMasks;

bool evaluateInit(void) {
    return loadMasks("data/four_open_mask.csv", &fourOpenMasks) &&
           loadMasks("data/four_jump_mask.csv", &fourJumpMasks) &&
           loadMasks("data/four_close_mask.csv", &fourCloseMasks) &&
           loadMasks("data/three_open_mask.csv", &threeOpenMasks) &&
           loadMasks("data/three_jump_mask.csv", &threeJumpMasks);
}

//*====================
//* 勝敗判定
//*====================

GameSet isWin(const BitBoard* computer, const BitBoard* opponent, Move put) {
    const bool isComputerPut = checkBit(computer, put.y, put.x);
    if (!isComputerPut && !checkBit(opponent, put.y, put.x)) return GAME_CONTINUE;

    const PutResult result =
        isComputerPut ? judgePut(computer, opponent, put.y, put.x) : judgePut(opponent, computer, put.y, put.x);
    if (result == PUT_NORMAL) return GAME_CONTINUE;
    return (result == PUT_FIVE) == isComputerPut ? GAME_WIN : GAME_LOSE;
}

UInt256 winningCells(const BitBoard* own, UInt256 empty) {
    const bool exactFive = needsExactFive(own->stone);
    UInt256 result       = {{0}};

    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        // line[5 + k]は、各マスからkマス先に自分の石があるか
        UInt256 line[11];
        line[5] = own->bits;
        for (int k = 1; k <= 5; ++k) {
            line[5 + k] = pullNext(line[4 + k], STRIDES[d]);
            line[5 - k] = pullPrevious(line[6 - k], STRIDES[d]);
        }

        // 自分を含む5マスのうち、残りの4マスがすべて自分の石ならよい
        for (int start = 1; start <= 5; ++start) {
            UInt256 matched = empty;
            for (int k = start; k < start + 5; ++k) {
                if (k != 5) matched = u256And(matched, line[k]);
            }
            // 両隣にも石があれば長連になる
            if (exactFive) matched = u256AndNot(matched, u256Or(line[start - 1], line[start + 5]));
            result = u256Or(result, matched);
        }
    }
    return result;
}

//*====================
//* 攻撃防御判定
//*====================

// 見つけた四・三と、優先して探索する位置
typedef struct {
    bool four;
    bool three;
    Move put;
} Chance;

// (y, x)の石を起点とする四・三を探す。四は三より優先し、同じ種類では先に見つけたものを残す
static void updateChance(int board[][BOARD_SIZE], int y, int x, Chance* chance) {
    const int stone = board[y][x];

    for (int d = 0; d < DIRECTION_COUNT && !chance->four; ++d) {
        const int dy = DIRECTIONS[d][0], dx = DIRECTIONS[d][1];
        uint32_t line = 0, empty = 0;
        for (int i = 0; i < PATTERN_BITS; ++i) {
            const int ny = y + (i - PATTERN_ORIGIN) * dy;
            const int nx = x + (i - PATTERN_ORIGIN) * dx;
            if (!isInBounds(ny, nx)) continue;

            if (board[ny][nx] == stone) {
                line |= 1U << i;
            } else if (board[ny][nx] == STONE_SPACE) {
                empty |= 1U << i;
            }
        }

        if (matchesAnyMask(&fourOpenMasks, line, empty) || matchesAnyMask(&fourJumpMasks, line, empty) ||
            matchesAnyMask(&fourCloseMasks, line, empty)) {
            chance->four = true;
        } else if (!chance->three &&
                   (matchesAnyMask(&threeOpenMasks, line, empty) || matchesAnyMask(&threeJumpMasks, line, empty))) {
            chance->three = true;
        } else {
            continue;
        }
        chance->put = (Move){y + dy, x + dx};
        return;
    }
}

Advantage checkAdvantage(int board[][BOARD_SIZE], int comStone, int oppStone, Move* put) {
    Chance com = {0}, opp = {0};

    for (int y = 0; y < BOARD_SIZE; ++y) {
        for (int x = 0; x < BOARD_SIZE; ++x) {
            if (board[y][x] == comStone) {
                updateChance(board, y, x, &com);
            } else if (board[y][x] == oppStone) {
                updateChance(board, y, x, &opp);
            }
        }
    }

    if (com.four || (com.three && !opp.four)) {
        *put = com.put;
        return ADVANTAGE_COM;
    }
    if (opp.four || opp.three) {
        *put = opp.put;
        return ADVANTAGE_OPP;
    }
    return ADVANTAGE_DRAW;
}

//*====================
//* 評価関数
//*====================
// 盤面全体をシフトして重ね、全マスを起点とする連続5マス・6マスを同時に調べる

// 起点からの距離ごとに集めたマスの集合を、実際のマスの位置に戻して合わせる
// windowsは起点の集合、emptyAt[k]は起点からkマス先が空きか
static inline UInt256 emptyCellsIn(UInt256 windows, const UInt256* emptyAt, int first, int last, int stride) {
    UInt256 cells = u256And(windows, emptyAt[last]);
    for (int k = last - 1; k >= first; --k) cells = u256Or(pullPrevious(cells, stride), u256And(windows, emptyAt[k]));
    for (int k = 0; k < first; ++k) cells = pullPrevious(cells, stride);
    return cells;
}

static inline void fullAdder(UInt256 a, UInt256 b, UInt256 c, UInt256* sum, UInt256* carry) {
    const UInt256 ab = u256Xor(a, b);
    *sum             = u256Xor(ab, c);
    *carry           = u256Or(u256And(a, b), u256And(ab, c));
}

Shape analyzeShape(UInt256 own, UInt256 empty, bool exactFive) {
    Shape shape     = {0};
    UInt256 anyFour = {{0}}, anyThree = {{0}};

    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        const int stride = STRIDES[d];

        // 起点からkマス先が、自分の石か・空きか・そのどちらかか
        UInt256 ownAt[6], emptyAt[6], freeAt[6];
        ownAt[0]   = own;
        emptyAt[0] = empty;
        for (int k = 1; k < 6; ++k) {
            ownAt[k]   = pullNext(ownAt[k - 1], stride);
            emptyAt[k] = pullNext(emptyAt[k - 1], stride);
        }
        for (int k = 0; k < 6; ++k) freeAt[k] = u256Or(ownAt[k], emptyAt[k]);

        // 長連が五にならないときは、隣に自分の石がある5マス・6マスを除く
        UInt256 allowed5 = BOARD_MASK, allowed6 = BOARD_MASK;
        if (exactFive) {
            const UInt256 before = pullPrevious(own, stride);
            allowed5             = u256AndNot(BOARD_MASK, u256Or(before, ownAt[5]));
            allowed6             = u256AndNot(BOARD_MASK, u256Or(before, pullNext(ownAt[5], stride)));
        }

        // 中の4マス(1～4)の石を数える
        UInt256 sum, carry1, ones, carry2;
        fullAdder(ownAt[1], ownAt[2], ownAt[3], &sum, &carry1);
        ones                    = u256Xor(sum, ownAt[4]);
        carry2                  = u256And(sum, ownAt[4]);
        const UInt256 innerTwos = u256Xor(carry1, carry2);
        const UInt256 innerFree = u256And(u256And(freeAt[1], freeAt[2]), u256And(freeAt[3], freeAt[4]));

        // 両端が空いた6マスの中に石が3つあれば三、2つあれば三の手前
        const UInt256 open       = u256And(u256And(innerFree, allowed6), u256And(emptyAt[0], emptyAt[5]));
        const UInt256 openThrees = u256And(open, u256And(innerTwos, ones));
        const UInt256 openTwos   = u256And(open, u256AndNot(innerTwos, ones));

        // 0マス目を加えて、連続5マスの石を数える
        const UInt256 innerFours = u256And(carry1, carry2);
        const UInt256 ones5      = u256Xor(ones, ownAt[0]);
        const UInt256 carry3     = u256And(ones, ownAt[0]);
        const UInt256 twos5      = u256Xor(innerTwos, carry3);
        const UInt256 fours5     = u256Or(innerFours, u256And(innerTwos, carry3));
        const UInt256 free5      = u256And(u256And(innerFree, allowed5), freeAt[0]);
        const UInt256 count4     = u256And(free5, u256AndNot(fours5, ones5));
        const UInt256 count3     = u256And(free5, u256And(twos5, ones5));
        const UInt256 count2     = u256And(free5, u256AndNot(twos5, ones5));
        const UInt256 count1     = u256AndNot(u256And(free5, ones5), u256Or(twos5, fours5));

        shape.potential += u256Count(count1) * SCORE_WINDOW_ONE + u256Count(count2) * SCORE_WINDOW_TWO +
                           u256Count(count3) * SCORE_WINDOW_THREE + u256Count(count4) * SCORE_WINDOW_FOUR;

        // 1つの三は隣り合う起点で重ねて見つかるので、連続の先頭だけを数える
        shape.openThrees += u256Count(u256AndNot(openThrees, pullPrevious(openThrees, stride)));

        const UInt256 four  = emptyCellsIn(count3, emptyAt, 0, 4, stride);
        const UInt256 three = emptyCellsIn(openTwos, emptyAt, 1, 4, stride);
        shape.five          = u256Or(shape.five, emptyCellsIn(count4, emptyAt, 0, 4, stride));
        shape.openFour      = u256Or(shape.openFour, emptyCellsIn(openThrees, emptyAt, 1, 4, stride));
        shape.fourFour      = u256Or(shape.fourFour, u256And(four, anyFour));
        shape.threeThree    = u256Or(shape.threeThree, u256And(three, anyThree));
        shape.fourThree     = u256Or(shape.fourThree, u256Or(u256And(four, anyThree), u256And(three, anyFour)));
        anyFour             = u256Or(anyFour, four);
        anyThree            = u256Or(anyThree, three);
    }
    shape.four  = anyFour;
    shape.three = anyThree;
    return shape;
}

static bool isBannedFor(int stone, int rule) {
    return stone == STONE_BLACK && (check & rule);
}

// 次に打つ側(own)から見た点数
static int evaluateTurn(const BitBoard* own, const BitBoard* other) {
    const UInt256 empty = emptyCells(own, other);

    const Shape mine = analyzeShape(own->bits, empty, needsExactFive(own->stone));
    if (!u256IsZero(mine.five)) return SCORE_FIVE;

    const Shape theirs    = analyzeShape(other->bits, empty, needsExactFive(other->stone));
    const int mustDefends = u256Count(theirs.five);
    if (mustDefends >= 2) return -SCORE_FIVE;  // 一度に1か所しか止められない

    // 黒は、禁じ手になっている四四や三三を狙えない
    const bool canFourFour   = !isBannedFor(own->stone, SHISHI);
    const bool canThreeThree = !isBannedFor(own->stone, SANSAN);
    const UInt256 myFork     = canFourFour ? u256Or(mine.fourThree, mine.fourFour) : mine.fourThree;
    const UInt256 theirFork =
        isBannedFor(other->stone, SHISHI) ? theirs.fourThree : u256Or(theirs.fourThree, theirs.fourFour);

    const int potential = mine.potential - theirs.potential;

    if (mustDefends == 1) {
        // 相手の四を止める手しか打てない。その手が自分の攻めを兼ねるかで決まる
        const UInt256 defend = theirs.five;
        if (!u256IsZero(u256And(defend, mine.openFour))) return potential + SCORE_OPEN_FOUR;
        if (!u256IsZero(u256And(defend, mine.four))) return potential;
        if (!u256IsZero(u256AndNot(theirs.openFour, defend))) return potential - SCORE_OPEN_FOUR;
        if (!u256IsZero(u256AndNot(theirFork, defend))) return potential - SCORE_FORK;
        return potential - theirs.potential / TEMPO_DIVISOR;  // 止めた後は相手の手番
    }

    const int score = potential + mine.potential / TEMPO_DIVISOR;
    if (!u256IsZero(mine.openFour)) return score + SCORE_OPEN_FOUR;
    if (!u256IsZero(myFork)) return score + SCORE_FORK;
    if (theirs.openThrees >= 2) return score - (u256IsZero(mine.four) ? SCORE_FORK : SCORE_DOUBLE_THREE);
    if (theirs.openThrees == 1) return score - SCORE_THREAT;
    if (canThreeThree && !u256IsZero(mine.threeThree)) return score + SCORE_DOUBLE_THREE;
    if (!u256IsZero(theirFork)) return score - SCORE_THREAT;
    return score;
}

int evaluate(const BitBoard* computer, const BitBoard* opponent, bool isComputerTurn) {
    return isComputerTurn ? evaluateTurn(computer, opponent) : -evaluateTurn(opponent, computer);
}

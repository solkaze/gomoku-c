#ifndef EVALUATE_H
#define EVALUATE_H

#include "bit_board.h"

typedef enum { GAME_WIN, GAME_LOSE, GAME_CONTINUE } GameSet;

typedef enum { ADVANTAGE_COM, ADVANTAGE_OPP, ADVANTAGE_DRAW } Advantage;

// 5連。勝敗が確定していることを表す
#define SCORE_FIVE 1000000000

bool evaluateInit(void);

// putに置いた結果の勝敗 (computerから見た結果)
GameSet isWin(const BitBoard* computer, const BitBoard* opponent, Move put);

// 空きマスのうち、ownが置けば五連になるマス
UInt256 winningCells(const BitBoard* own, UInt256 empty);

// 片方の石の形。マスの集合は、すべて空きマス
typedef struct {
    UInt256 five;        // 置けば五連になる
    UInt256 openFour;    // 置けば両端の空いた四になる
    UInt256 four;        // 置けば四になる
    UInt256 fourFour;    // 置けば2方向で四になる
    UInt256 fourThree;   // 置けば四と三が別の方向にできる
    UInt256 three;       // 置けば三になる
    UInt256 threeThree;  // 置けば2方向で三になる
    int openThrees;      // 放置すると両端の空いた四になる三の数
    int potential;       // 将来五連になりうる並びの点数
} Shape;

// exactFiveがtrueなら、ちょうど5つの連続だけを五とする
Shape analyzeShape(UInt256 own, UInt256 empty, bool exactFive);

// 次に打つ側を考慮した、computerから見た点数
int evaluate(const BitBoard* computer, const BitBoard* opponent, bool isComputerTurn);

// 四や三を探し、見つかれば優先して探索する位置をputに入れる
Advantage checkAdvantage(int board[][BOARD_SIZE], int comStone, int oppStone, Move* put);

#endif

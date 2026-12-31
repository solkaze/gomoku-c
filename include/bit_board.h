#ifndef BIT_BOARD_H
#define BIT_BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include "gomoku_ai.h"
#include "uint256.h"

// 1行を16bit(15マス + 番兵1bit)で表し、盤面全体を1つの256bit整数に収める。
// 番兵は常に0なので、盤面全体をシフトしても隣の行の石とつながらない。
#define ROW_STRIDE 16

// 盤内のマスだけが立ったビット列
_Static_assert(BOARD_SIZE == 15, "BOARD_MASKは15路盤専用");
static const UInt256 BOARD_MASK = {
    {0x7FFF7FFF7FFF7FFFULL, 0x7FFF7FFF7FFF7FFFULL, 0x7FFF7FFF7FFF7FFFULL, 0x00007FFF7FFF7FFFULL}};

// 片方の色の石だけを持つビットボード
typedef struct {
    UInt256 bits;
    int stone;  // 石の色
} BitBoard;

// マスのビット位置
static inline int cellIndex(int y, int x) {
    return y * ROW_STRIDE + x;
}

// 範囲外確認
static inline bool isInBounds(int y, int x) {
    return y >= 0 && y < BOARD_SIZE && x >= 0 && x < BOARD_SIZE;
}

// コマを置く
static inline void setBit(BitBoard* board, int y, int x) {
    if (isInBounds(y, x)) u256Set(&board->bits, cellIndex(y, x));
}

// コマを取る
static inline void removeBit(BitBoard* board, int y, int x) {
    if (isInBounds(y, x)) u256Reset(&board->bits, cellIndex(y, x));
}

// コマを調べる
static inline bool checkBit(const BitBoard* board, int y, int x) {
    return isInBounds(y, x) && u256Test(&board->bits, cellIndex(y, x));
}

// 空きマスは両者の石から求める
static inline UInt256 emptyCells(const BitBoard* a, const BitBoard* b) {
    return u256AndNot(BOARD_MASK, u256Or(a->bits, b->bits));
}

// 各方向(DIRECTIONSと同じ順)の隣のマスまでのビット差
static const int STRIDES[DIRECTION_COUNT] = {1, ROW_STRIDE, ROW_STRIDE + 1, ROW_STRIDE - 1};

// 各マスに、方向の1マス先の状態を集める。番兵は消すので盤外は0になる
static inline UInt256 pullNext(UInt256 bits, int stride) {
    return u256And(u256ShiftRight(bits, stride), BOARD_MASK);
}

// 各マスに、方向の1マス手前の状態を集める
static inline UInt256 pullPrevious(UInt256 bits, int stride) {
    return u256And(u256ShiftLeft(bits, stride), BOARD_MASK);
}

// 石から縦・横・斜めに2マス以内のマス
UInt256 nearbyCells(UInt256 stones);

// ２次元配列からビットボードへ
BitBoard makeBitBoard(int stone, int board[][BOARD_SIZE]);

// (y, x)を基準に、startからendの手前までのマスを下位ビットから順に抜き出す(盤外は0)
uint32_t extractLine(const UInt256* bits, int y, int x, int dy, int dx, int start, int end);

#endif

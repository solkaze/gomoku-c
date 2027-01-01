#ifndef FOUR_WIN_H
#define FOUR_WIN_H

#include "bit_board.h"

// 新しい手の探索を始める前に、以前の記録を消す。記録はスレッドごとに別なので、各スレッドで呼ぶ
void fourWinReset(void);

// 次に打つownが、四を打ち続けて勝てるかを調べる(四追い)。勝てるなら最初の手をfirstに入れてtrueを返す
// 相手は四を止める手しか打てないので、少ない計算で深くまで読める。
// keyは盤面のハッシュキー。maxNodes局面を調べても見つからなければ、あきらめてfalseを返す
bool findFourWin(const BitBoard* own, const BitBoard* other, uint64_t key, int maxNodes, Move* first);

// 同じスレッドで最後にfindFourWinが見つけた手順で、自分と相手が使うマス
UInt256 fourWinCells(void);

#endif

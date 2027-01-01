#ifndef THREAT_WIN_H
#define THREAT_WIN_H

#include "bit_board.h"

typedef enum {
    THREAT_NONE,     // この深さでは勝てない
    THREAT_WIN,      // 勝てる
    THREAT_STOPPED,  // 中断したので分からない
} ThreatResult;

// 次に打つownが、四と三を打ち続けて勝てるかを調べる(追い詰め)。勝てるなら最初の手をfirstに入れる
// 相手の受けはすべて調べるので、THREAT_WINなら相手がどう打っても勝てる。
// keyは盤面のハッシュキー。depthは、四追いで決まる前に打つ手の最大数。shouldStopがtrueを返したら中断する
ThreatResult findThreatWin(const BitBoard* own, const BitBoard* other, uint64_t key, int depth,
                           bool (*shouldStop)(void), Move* first);

#endif

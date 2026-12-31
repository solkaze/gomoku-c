#include "bit_board.h"

BitBoard makeBitBoard(int stone, int board[][BOARD_SIZE]) {
    BitBoard result = {.stone = stone};
    for (int y = 0; y < BOARD_SIZE; ++y) {
        for (int x = 0; x < BOARD_SIZE; ++x) {
            if (board[y][x] == stone) setBit(&result, y, x);
        }
    }
    return result;
}

UInt256 nearbyCells(UInt256 stones) {
    UInt256 result = stones;
    for (int d = 0; d < DIRECTION_COUNT; ++d) {
        UInt256 next = stones, previous = stones;
        for (int step = 0; step < 2; ++step) {
            next     = pullNext(next, STRIDES[d]);
            previous = pullPrevious(previous, STRIDES[d]);
            result   = u256Or(result, u256Or(next, previous));
        }
    }
    return result;
}

uint32_t extractLine(const UInt256* bits, int y, int x, int dy, int dx, int start, int end) {
    uint32_t line = 0;

    for (int step = start; step < end; ++step) {
        const int ny = y + dy * step;
        const int nx = x + dx * step;

        if (isInBounds(ny, nx) && u256Test(bits, cellIndex(ny, nx))) line |= 1U << (step - start);
    }

    return line;
}

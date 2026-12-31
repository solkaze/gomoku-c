#ifndef CSV_DATA_H
#define CSV_DATA_H

#include <stdbool.h>
#include <stdint.h>

// 1ファイルに書けるパターンの最大数
#define MAX_MASKS 64

typedef struct {
    uint32_t stones;  // 自分の石があるマス
    uint32_t empty;   // 空きマス
    uint32_t range;   // 判定するマス
} Mask;

typedef struct {
    int count;
    Mask masks[MAX_MASKS];
} MaskTable;

// CSVファイルからパターンを読み込む
bool loadMasks(const char* filename, MaskTable* table);

// 石と空きマスの並びが、いずれかのパターンに一致するか
bool matchesAnyMask(const MaskTable* table, uint32_t line, uint32_t empty);

#endif

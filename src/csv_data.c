#include "csv_data.h"

#include <stdio.h>
#include <string.h>

// 0と1だけの文字列を2進数として読む
static bool parseBinary(const char* text, uint32_t* value) {
    const size_t length = strlen(text);
    if (length == 0 || length > 32 || strspn(text, "01") != length) return false;

    *value = 0;
    for (size_t i = 0; i < length; ++i) *value = (*value << 1) | (uint32_t)(text[i] - '0');
    return true;
}

// "石,空白,範囲" の1行を読む
static bool parseRow(const char* line, Mask* mask) {
    char stones[40], empty[40], range[40], extra;
    if (sscanf(line, "%39[^,],%39[^,],%39[^,]%c", stones, empty, range, &extra) != 3) return false;

    return parseBinary(stones, &mask->stones) && parseBinary(empty, &mask->empty) && parseBinary(range, &mask->range);
}

bool loadMasks(const char* filename, MaskTable* table) {
    table->count = 0;

    FILE* file = fopen(filename, "r");
    if (file == NULL) {
        fprintf(stderr, "ファイルを開けませんでした:\t%s\n", filename);
        return false;
    }

    bool ok = true;
    char line[256];
    while (fgets(line, sizeof line, file) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0') continue;

        if (table->count >= MAX_MASKS) {
            fprintf(stderr, "パターンが多すぎます(最大%d):\t%s\n", MAX_MASKS, filename);
            ok = false;
            break;
        }
        if (!parseRow(line, &table->masks[table->count])) {
            fprintf(stderr, "行が不正です:\t%s: %s\n", filename, line);
            ok = false;
            break;
        }
        ++table->count;
    }
    if (ferror(file)) {
        fprintf(stderr, "読み込みに失敗しました:\t%s\n", filename);
        ok = false;
    }
    fclose(file);

    if (ok) printf("読み込み完了:\t%s\n", filename);
    return ok;
}

bool matchesAnyMask(const MaskTable* table, uint32_t line, uint32_t empty) {
    for (int i = 0; i < table->count; ++i) {
        const Mask* mask = &table->masks[i];
        if ((line & mask->range) == mask->stones && (empty & mask->range) == mask->empty) return true;
    }
    return false;
}

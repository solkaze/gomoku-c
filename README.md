# gomoku-c

C言語(C17)で書いた、ターミナルで遊べる五目並べ(連珠)のAIです。15路盤で人間とAIが対戦します。

## 必要なもの

- Linux
- Cコンパイラ (GCC または Clang)
- `make`、または `cmake` (3.14以上)

Ubuntuなら、次のコマンドでそろいます。

```sh
sudo apt install build-essential cmake
```

## ビルドと実行

**Makefile と CMake のどちらでもビルドできます。** できあがるプログラムは同じなので、使いやすい方を選んでください。
コマンドはすべて、このREADMEがあるフォルダで実行します。

### 方法1: Makefile

```sh
make            # ビルド
./bin/gomoku    # 実行
```

`make run` なら、ビルドと実行を続けて行います。

| コマンド | 内容 |
|---|---|
| `make` | 通常のビルド (`bin/gomoku`) |
| `make run` | ビルドして実行 |
| `make debug` | デバッグ用のビルド (`bin/gomoku_debug`) |
| `make test` | テスト |
| `make clean` | ビルドしたものを削除 |

### 方法2: CMake

```sh
cmake -B build          # 準備 (最初の1回)
cmake --build build     # ビルド
./build/gomoku          # 実行
```

テストは `ctest --test-dir build` で実行します (CMake 3.20以上)。

### うまく動かないとき

- **「ファイルを開けませんでした: data/...」と出る**: AIは、実行したフォルダの中の `data/` を読み込みます。
  このREADMEがあるフォルダに移動してから実行してください。
- **別のPCにコピーしたら動かない**: 標準では、ビルドしたPCのCPUに合わせた命令(AVX2など)を使います。
  動かすPCでビルドし直すか、次のように無効にしてビルドしてください。
  - Makefile: `make clean && make ARCH_FLAGS=`
  - CMake: `cmake -B build -DGOMOKU_NATIVE=OFF && cmake --build build`

## 遊び方

1. 「先手を選びますか？」に、先手(黒)なら `1`、後手(白)なら `0` を入力します。
2. 自分の番になったら、置く場所を `x y` の順に入力します。例: `7 7` で中央
3. 先に5つ並べた方の勝ちです。黒が禁じ手を打つと負けになります。

何も入力せずにEnterを押すと終了します。

## 設定

値を書き換えてから、ビルドし直してください。

### 禁じ手

`src/gomoku.c` の `check` で選びます。AIも同じルールに従います。

| 値 | 三三 | 四四 | 長連 |
|---|---|---|---|
| 0 | | | |
| 1 | 禁止 | | |
| 2 | | 禁止 | |
| **3 (標準)** | 禁止 | 禁止 | |
| 4 | | | 禁止 |
| 5 | 禁止 | | 禁止 |
| 6 | | 禁止 | 禁止 |
| 7 | 禁止 | 禁止 | 禁止 |

### AI

`include/gomoku_ai.h` にあります。

| 名前 | 標準 | 内容 |
|---|---|---|
| `TIME_LIMIT_MS` | 3000 | AIが1手に使う通常の時間 (ミリ秒) |
| `EXTENDED_TIME_PERCENT` | 150 | 最善手が悪いと分かったとき、代わりを探すために制限時間の何%まで延ばすか。100なら延ばさない |
| `SEARCH_THREADS` | 0 | 使うスレッド数。0ならCPUの数に合わせ、1なら並列化しない |

## AIどうしの対局

`tools/match.py` で、2つの版のAIを多数対局させて勝率を比べられます (Python 3とGCCが必要)。

```sh
# 作業中の版と直前のコミットを、60局対局させる
python3 tools/match.py . HEAD --openings 30 --time 1000
```

ほかの指定は `python3 tools/match.py --help` で確認できます。

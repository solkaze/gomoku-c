#!/usr/bin/env python3
"""2つの版のAIを多数対局させ、勝率を比べる。

A・Bには、ソースのあるディレクトリか、gitのコミット・ブランチ名を指定する。
同じ開始局面を先手・後手を入れ替えて1局ずつ打つ。

  例) 作業中の版を直前のコミットと比べる: python3 tools/match.py . HEAD
"""
import argparse
import math
import os
import random
import subprocess
import sys
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOARD_SIZE = 15
BLACK, WHITE = 1, 2
WIN, LOSE, CONTINUE = 0, 1, 2  # engine.c の応答
OPENING_STONES = 4


def build(source, target, cflags):
    """sourceをtargetにコピーしてエンジンをビルドする。"""
    target.mkdir()
    if Path(source).is_dir():
        for name in ("src", "include", "data"):
            subprocess.run(["cp", "-r", str(Path(source) / name), str(target)], check=True)
    else:
        archive = subprocess.run(["git", "-C", str(ROOT), "archive", source, "src", "include", "data"],
                                 check=True, stdout=subprocess.PIPE).stdout
        subprocess.run(["tar", "-x", "-C", str(target)], input=archive, check=True)

    # 対局画面の部分(mainなど)は使わない。審判は公平になるよう、両方とも作業中の.libgomoku.cを使う
    sources = [str(p) for p in (target / "src").glob("*.c") if p.name not in ("gomoku.c", ".libgomoku.c")]
    if not sources:
        sys.exit(f"{source} にCのソースがありません")
    subprocess.run(["gcc", "-std=gnu17", "-O3", "-march=native", "-pthread", *cflags, "-I", str(target / "include"),
                    str(ROOT / "tools" / "engine.c"),
                    str(ROOT / "src" / ".libgomoku.c"), *sources, "-o", str(target / "engine")], check=True)


class Engine:
    def __init__(self, directory, threads, time_limit, check):
        self.process = subprocess.Popen(["./engine", str(time_limit), str(check), str(threads)], cwd=directory, text=True,
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)

    def ask(self, command):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        reply = self.process.stdout.readline().split()
        if not reply:
            raise RuntimeError("エンジンが異常終了しました")
        return reply

    def close(self):
        self.process.kill()
        self.process.communicate()


def opening(seed):
    """中央5×5マスに、ランダムに石を置いた開始局面。"""
    cells = [(y, x) for y in range(5, 10) for x in range(5, 10)]
    return random.Random(seed).sample(cells, OPENING_STONES)


def play(black, white, seed, time_limit, check):
    """1局打ち、blackとwhiteは(ディレクトリ, スレッド数)。(勝った石の色か0, 色ごとの思考時間)を返す。"""
    engines = {BLACK: Engine(*black, time_limit, check), WHITE: Engine(*white, time_limit, check)}
    times = {BLACK: [], WHITE: []}
    first_moves, used = opening(seed), set()
    try:
        for turn in range(BOARD_SIZE * BOARD_SIZE):
            stone = BLACK if turn % 2 == 0 else WHITE
            if turn < OPENING_STONES:
                y, x = first_moves[turn]
            else:
                y, x, elapsed = map(int, engines[stone].ask(f"g {stone}"))
                times[stone].append(elapsed)
            if (y, x) in used or not (0 <= y < BOARD_SIZE and 0 <= x < BOARD_SIZE):
                raise RuntimeError(f"置けない場所を選びました: ({x}, {y})")
            used.add((y, x))

            result = [int(engine.ask(f"m {y} {x} {stone}")[0]) for engine in engines.values()][0]
            if result == WIN:
                return stone, times
            if result == LOSE:  # 禁じ手
                return BLACK + WHITE - stone, times
        return 0, times
    finally:
        for engine in engines.values():
            engine.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("a")
    parser.add_argument("b")
    parser.add_argument("--openings", type=int, default=30, help="開始局面の数。対局数はこの2倍 (既定: 30)")
    parser.add_argument("--time", type=int, default=1000, help="1手の制限時間(ミリ秒) (既定: 1000)")
    parser.add_argument("--threads-a", type=int, default=1, help="Aが探索に使うスレッド数 (既定: 1)")
    parser.add_argument("--threads-b", type=int, default=1, help="Bが探索に使うスレッド数 (既定: 1)")
    parser.add_argument("--jobs", type=int, help="同時に打つ対局数 (既定: CPUの3分の2を使い切る数)")
    parser.add_argument("--seed", type=int, default=1, help="開始局面を選ぶ乱数の種")
    parser.add_argument("--check", type=int, default=3, choices=range(8), help="有効にする禁じ手 (既定: 3)")
    parser.add_argument("--cflags-a", default="", help="Aだけに付けるコンパイルオプション")
    parser.add_argument("--cflags-b", default="", help="Bだけに付けるコンパイルオプション")
    args = parser.parse_args()
    if args.threads_a < 1 or args.threads_b < 1:
        parser.error("スレッド数は1以上にしてください")
    jobs = args.jobs or max(1, (os.cpu_count() or 1) * 2 // 3 // max(args.threads_a, args.threads_b))

    with tempfile.TemporaryDirectory(prefix="gomoku-match-") as work:
        dirs = {"A": Path(work) / "a", "B": Path(work) / "b"}
        build(args.a, dirs["A"], args.cflags_a.split())
        build(args.b, dirs["B"], args.cflags_b.split())

        players_of = {"A": (dirs["A"], args.threads_a), "B": (dirs["B"], args.threads_b)}
        wins, times, errors = Counter(), {"A": [], "B": []}, 0
        with ThreadPoolExecutor(jobs) as executor:
            games = {}
            for i in range(args.openings):
                for black, white in (("A", "B"), ("B", "A")):
                    future = executor.submit(play, players_of[black], players_of[white], args.seed * 100000 + i, args.time,
                                             args.check)
                    games[future] = {BLACK: black, WHITE: white}
            for future in as_completed(games):
                players = games[future]
                try:
                    winner, elapsed = future.result()
                except RuntimeError as error:
                    errors += 1
                    print(f"対局を中断: {error}", file=sys.stderr)
                    continue
                wins[(players[winner], winner) if winner else "draw"] += 1
                for stone, name in players.items():
                    times[name] += elapsed[stone]

    total = sum(wins.values())
    if total == 0:
        sys.exit("終了した対局がありません")
    for name, source in (("A", args.a), ("B", args.b)):
        black, white = wins[(name, BLACK)], wins[(name, WHITE)]
        average = sum(times[name]) / max(1, len(times[name]))
        print(f"{name} ({source}): {black + white}勝 (黒番{black} 白番{white})  "
              f"1手平均{average:.0f}ms 最長{max(times[name], default=0)}ms")
    rate = (wins[("A", BLACK)] + wins[("A", WHITE)] + wins["draw"] / 2) / total
    margin = 1.96 * math.sqrt(rate * (1 - rate) / total)
    print(f"{total}局 引き分け{wins['draw']}  Aの勝率 {rate:.1%} (95%の範囲でおよそ±{margin:.1%})")
    if errors:
        sys.exit(f"中断した対局: {errors}")


if __name__ == "__main__":
    main()

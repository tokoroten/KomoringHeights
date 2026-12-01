# 無駄合の扱い（FutileInterposition）のベンチマーク

`FutileInterposition` の 3 つの値と、オプションの無い upstream（この枝の merge-base `f1627f48`）とで、
探索局面数・時間・最大常駐メモリ（peak RSS）を比べるためのスクリプトです。

| 名前 | エンジン | 無駄合の扱い |
| --- | --- | --- |
| `base` | merge-base `f1627f48` | 判定しない（オプションが無い） |
| `off` | この枝 | `FutileInterposition=None`（既定。`base` と同じ答えになるはず） |
| `f2` | この枝 | `FutileInterposition=AllDrops`（応手がすべて合駒の局面の無駄合だけを除く） |
| `f1f2` | この枝 | `FutileInterposition=Classical`（AllDrops に加えて、ほかの応手もある局面の無駄合を除いて手数と手順を決め直す） |

## 局面

局面のファイルはこの枝には入れていません。ファイルのパスか URL を `--positions` に渡します。

- 公開した局面の一覧: `<GIST_URL>`
  - 出典は Hugging Face のデータセット `tokoroten-jp/generated-tsume-shogi`（v5、CC BY 4.0）です。
    https://huggingface.co/datasets/tokoroten-jp/generated-tsume-shogi
  - 選び方: `label = sound`、作者のモデルが一から作った局面（`method = model_sampled`、第三者の棋譜や問題集に
    由来しないもの）、主線に玉方の合駒（打つ手）があるもの、11 手詰以下のもの。詰み手数（3・5・7・9・11 手）ごとに
    64 局面（`has_futile_interposition` が真と偽を 32 局面ずつ）、計 320 局面です。ファイルの先頭の `#` の行に
    出典・ライセンス・選び方を書いてあります。
- 形式: `#` で始まる行は注釈。ほかの行はタブ区切りの `id  mate_ply  futile(0/1)  sfen`、または SFEN だけの行。
  `mate_ply` はデータセットの手数（無駄合を古典的に扱った、つまり Classical と同じ規則の手数）です。

## 作り方

```bash
tests/bench_futile/build.sh            # tests/bench_futile/bin/kh-new と kh-base を作る（sha256 も表示）
```

- macOS（Apple clang）と Linux で動きます。`COMPILER`（既定 `clang++`）、`TARGET_CPU`（arm64 は `OTHER`、
  x86_64 は `AVX2`）、`JOBS`、`BASE_COMMIT`（既定 `f1627f48`）を環境変数で変えられます。
- merge-base は一時的な `git worktree` で作り、終わったら消します。

## 測り方

```bash
python3 tests/bench_futile/bench_futile.py --positions <GIST_URL> \
  --engine base=tests/bench_futile/bin/kh-base \
  --engine off=tests/bench_futile/bin/kh-new,FutileInterposition=None \
  --engine f2=tests/bench_futile/bin/kh-new,FutileInterposition=AllDrops \
  --engine f1f2=tests/bench_futile/bin/kh-new,FutileInterposition=Classical \
  --hash 256 --nodes 100000000 --time-ms 120000 --runs 3 --out-dir results
```

- 1 局面ごとにエンジンを起動し直します（RSS を局面ごとに測るため）。並列には走らせません。`Threads=1`。
- 各局面・各エンジンを 2 通りに走らせます。
  - `search`: `PostSearchLevel=None`（詰みを見つけるところまで）。`Classical` はここだけ `AllDrops` で走らせます。
    Classical の df-pn は AllDrops と同じで、違いは詰みのあとの後処理だけだからです。
  - `full`: `PostSearchLevel=MinLength`（最短手数まで。Classical は後処理も）。
- それぞれ `--runs` 回（既定 3）走らせ、中央値をとります。途中で止めても、同じ `--out-dir` で走らせ直せば続きから
  走ります（`runs.jsonl` に 1 回ずつ追記）。
- 最大常駐メモリは macOS では `/usr/bin/time -l`、Linux では `/usr/bin/time -v` で測ります。どちらも無い環境
  （Windows での動作確認）では、psutil があればそれで、無ければ空欄です。
- `--limit N` で先頭の N 局面だけを走らせます（動作確認用）。

## 出力

`--out-dir` に次の 3 つを書きます。

- `runs.jsonl`: 1 回の実行ごとの記録（結果、手数、手順、各段階の局面数と時間、RSS）。
- `summary.jsonl`: 局面・エンジン・走らせ方ごとの中央値。`consistent` は 3 回の答え（結果・手数・手順）が同じか。
- `report.md`: 詰み手数ごとの表（Markdown）。列の意味は次のとおりです。

| 列 | 意味 |
| --- | --- |
| `solved` | `full` で詰みを返した局面の数 |
| `len=ply` | `full` の手数がデータセットの `mate_ply` と同じだった局面の数（`f1f2` では全部になるはず） |
| `search nodes` / `search s` | `full` の最初の詰み（`# 1st result` の行）までの局面数と時間 |
| `minlen nodes` / `minlen s` | 最初の詰みから、最後の `# Nth result` の行まで（最短手数の探索） |
| `classical nodes` / `classical s` | Classical の後処理（`info string classical ...` の行） |
| `total s` | `full` の `go mate` から `checkmate` までの時間 |
| `RSS search MB` | `search` の最大常駐メモリ（局面ごとの中央値の、中央値と最大） |
| `RSS full MB` | `full` の最大常駐メモリ |

局面数と時間は、局面ごとの中央値の合計です。局面数は `NodesLimit` と同じ数え方（`do_move` の回数）で、無駄合の判定で
手を進めた分も入ります。Classical は「無駄合だけで詰んでいるか」を局面ごとに覚えるので、df-pn が AllDrops と同じでも
`search nodes` が AllDrops より少し少なくなることがあります。

## Classical の後処理が出す行

`FutileInterposition=Classical` では、詰みが見つかったあとに次の 1 行を出します（`Threads=1` のときだけ。
2 以上では後処理をせず、その旨を `info string` で出して AllDrops の答えを返します）。

```
info string classical mate 11 alldrops 15 nodes 3550405 time 3533
```

- `mate 11`: 無駄合を古典的に扱った詰み手数（`unsettled` なら予算内に決まらず、答えは AllDrops のまま）。
- `alldrops 15`: AllDrops の手順の長さ（後処理の上限）。
- `nodes` / `time`: 後処理の局面数と時間（ms）。予算は `NodesLimit` と `go mate` の時間の残りです。

# toki-batch: Toki を JSON 行で使う窓口

[NyaanNyaan/Toki](https://github.com/NyaanNyaan/Toki) v0.2.0（6bce903、CC0）の非公式の fork。改造は枝 `tsume/batch` にあり、上流とは関係なく [Tsume.Quest](https://tsume.quest) の作問と判定（TSUME）のために作った。この枝で足した分も CC0。コードと文書は Claude Code（AI）が書いた。
規約は `none`・`toki`・`tsume` の 3 つ。`tsume` では、主線の周りと解の木も返す。
不具合は、上流ではなくこの fork に知らせてほしい。

## ビルド

- CMake: 上流の手順のまま `toki-batch` もできる（`src/tsume/batch.cmake`）。
- CMake が無い Windows: `bash src/tsume/build-win.sh NAME`（llvm-mingw）。`-UNDEBUG` を足すと、上流の assert が全部有効になる。

上流のファイルの差分は、`solver.hpp` の friend 1 行、`CMakeLists.txt` の include、それと `board.hpp`・`engine.hpp`・`analysis.cpp` の `switches`（規約の旗）。
旗が全部切れているとき（`rulef` が `none`・`toki`）の答えとノード数は、旗を入れる前と同じ。

## 使い方

```
toki-batch hash=256 nodes=20000000 rulef=none in=q.jsonl out=a.jsonl
```

引数は `hash`（MB、1〜2048、既定 256）、`nodes`（既定 0 = 無制限）、`rulef`、`in`、`out`、`threads=1`。知らない引数は標準エラーに書いて終了コード 2。
KH の呼び方 `EXE "tsume-batch hash=…" , quit` でも動くので、判定ドライバの `engine.py` は実行ファイルを替えるだけでよい。
1 行 1 問、答えは問いの順に 1 行ずつ。空行は飛ばし、`end` か入力の終わりで終わる。

| 問いの欄 | 意味 |
| --- | --- |
| `id` | そのまま返す |
| `sfen`, `moves` | 局面。`moves` は合法手だけ（打歩詰・二歩・行き所のない駒は誤り） |
| `nodes` | 予算。詰みの探索と、手順・手数の計算に、それぞれこの数 |
| `maxlen` | この手数以内に詰むか。手数は根からで、`multipv` では王手も数える |
| `post` | `None`（既定）か `MinLength`（最短まで） |
| `multipv` | `"all"` だけ。根の王手を USI のバイト順に 1 手ずつ、それぞれ 1 問として解く |
| `rulef` | `"none"`（`0` も同じ。応手を全部数える。KH の `rulef=0`）か `"toki"`（上流の標準の規約） |
| `rulef: "tsume"` | TSUME の規約 F（0.21.0）。Toki の無駄合との違いは、移動合がいつも有効なことと、手数だけを比べて駒余りを見ないこと |
| `shortRecapture` | `toki` と `tsume`。玉がすぐ取り返す短い変化の例外を使うか（既定 true = Toki のまま。TSUME の規約では使わないので false で呼ぶ） |
| `replies` | 玉方の根で、無駄合 `futile` と最長の有効な応手 `longest` を返す（`post=MinLength`、`multipv` なし） |
| `region` | 攻方の根で、主線 `line`、最終手の局面の詰む手の全部とその後の攻方の持駒 `finalMates`、主線の周りの局面 `region` を返す（`post=MinLength`、`multipv` なし） |
| `listMoves` | `rootMoves` に合法手（攻方は王手）の一覧 |
| `keepTable` | 前の問いの表を使う。`none` が続くときだけ効き、`tableKept` に実際に使ったかを返す |
| `graph` | `tsume` で、攻方の根の解の木 `solution` を返す（`post=MinLength`、`multipv` なし）。下を参照 |
| `ufz` | `"forbid"`（または false）だけ |

ほかの欄や値（`rulef` の 1・2、`ufz=allow`、`pv` など）は `error`。黙って無視することはない。

答えの欄は KH と同じ（`verdict`、`state`、`nodes`、`rootOr`、`rootSfen`、`mateLen`、`mateLenMinimal`、`pv`、`pvComplete`、`mates` / `refuted` / `notWithin` / `unknown` / `errors` …）。足した欄は次のとおり。

- `engine`、`engineId`（commit）、`ruleF`（当てた規約）: 必ず付く。
- `reason`: `unknown` の理由。`nodes`、`depth`（4,096 手）、`memory`、`proof size`、`proof memory`。
- `lineReason`: 詰みは証明できたが、手順か最短の手数が出せなかった理由。このとき `mateLenMinimal` は false。`pvComplete` も false なら `mateLen` は無い。

`verdict` の `mate` / `nomate` / `notWithin` は証明できたものだけ。エンジンの内部の矛盾は `error` にして理由を付け、エンジンを作り直して次の問いに進む。
`mateLen` は載せた手順の長さで、`mateLenMinimal` が false のときは最短の手数の上限でも下限でもない（玉方が最長に逃げた手順とは限らない。KH の `post=None` も同じ）。手数が要るときは `MinLength` か `maxlen` で聞く。
手順は返す前に 1 手ずつ並べ直し、終わりが詰みであることを確かめる。

## 主線の周り（`region`）

`region` は局面の配列で、先頭が根。根から、攻方は最短の王手の全部、玉方は最長の有効な応手の全部をたどって着く局面が、1 つずつ入る。

| 欄 | 意味 |
| --- | --- |
| `pos` | 局面（手数の欄なし） |
| `or`, `plies` | 攻方の番か、詰みまでの手数 |
| `moves` | `[手, 行き先の番号]` |
| `amari` | 同じ手数のまま、攻方が駒を余らせられるか |
| `clean` | ここから先が規約 C を満たすか |
| `main` | 主線の範囲に入るか（玉方の応手のうち、駒が余る変化を除いて着く局面） |
| `hand` | 詰んだ局面だけ。攻方の持駒（無ければ `-`） |
| `futile` | `replies` も付けたとき、玉方の局面の無駄合 |

主線は、自分と `clean` が同じ子のうち、USI の順で最小の手（末尾の `+` を外して比べ、同じなら成りが先）をたどる。出せないときは `regionReason` に理由が付く。局面の数の上限は `regionMax`（既定 20 万）で、越えると理由は `wide region`。手数は、主線が出せなくても返る。

## 解の木（`graph`）

`solution` は、TSUME のカタログに入れる解の木と、木全体の数え上げ。形は KH の fork の `graph=true` の答えと同じ（説明は KH の fork の `docs/tsume/graph.md`）。

- 合法な王手の全部と、無駄合を除く合法な応手の全部が入る。最長でない応手も詰みまでたどる。正解でない王手には、逃れる応手（長く詰む手なら最長の応手）が 1 つ付く。
- 節は「残りの手数の上限と局面」の組で 1 つ。`id` は作った順。
- `defenseCoverageVerified` は、玉方の局面ごとに、合法な応手の一覧を別の作り方でもう 1 度作り、木の手と同じだったときだけ true。
- `nodesKind` は `"toki"`。`nodes`・`totalSearchNodes` は木を作るのに使った探索ノードで、KH の値とは比べられない。
- 予算は `nodes` で、詰みの探索・手順とは別に、木にも同じ数を使える。`graphNodes` が使った数、`graphSize` が木の局面の数。
- `line` は主線。`region` も付けたときは、2 つの主線が同じことを確かめる。
- 出せないときは `graphError`: `budget`、`nodeCap`（20 万局面）、`noMate`、`noLength`、`defenceRoot`、`mainLineMismatch`、`whiteAttacks`（後手が攻める図は未対応）。

## 決定性

時間では切らない。問いごとにエンジンを作り直すので、答えとノード数は前の問いに依らない（`keepTable` のときだけ依る）。表は小さく始めて伸ばすので、作り直しは軽い。

## KH と違う所

| 項目 | toki-batch | KH |
| --- | --- | --- |
| ノード数 | 数え方が違う。予算の値も難易度の式も流用しない | — |
| `mateLenMinimal` | いつも付く。1 手詰は `post` によらず true | `MinLength` のときだけ |
| 同じ手数の手順の選び方 | 最短の中では、攻方は駒が余る順、玉方は余らない順を選ぶ。**駒余りの判定（規約 C）にこの手順を使わない** | 別の選び方（主線は `pv=canonical`） |
| 二歩や行き所のない駒のある図、手番の側がもう王手をかけている図 | `error` | そのまま解く |
| 1 局面の手の数の上限 | 640 | 110（越えると `error`） |
| 深さの上限 | 4,096 手。越えたら `unknown` | 4,000 手 |

同じだと確かめた所:

- **`none` は KH の `rulef=0` と同じ。** 無駄合も手数に数える。Toki の値は「手数の 2 倍 − 駒余りなら 1」なので、手数だけ見れば最短は同じになる。
- **根の読み方**: 手番の側に玉が無ければ攻方。相手に玉が無いか、手番の側が王手されていれば玉方。双玉で先手が王手されている図は、先手を玉方として読む（Toki の USI は攻方として読む）。後手が攻める図は、盤を回して解き、手を戻して返す。
- **履歴**: `moves` より前の局面に戻る順も詰みと認める（Toki の USI は連続王手の履歴を引き継いで、戻りを除く）。
- **手の生成**: 打歩詰・二歩・行き所のない駒は除き、歩・角・飛・香の不成は全部入れる。
- **千日手**: 連続王手の千日手は、攻方の失敗。

## 試験

- `python tests/tsume/test_batch.py EXE [JOBS]`: 固定の図 105 と異常な入力。1 分以内。CMake があれば `ctest` でも走る。
- `python tests/tsume/test_batch.py EXE JOBS FIGURES.jsonl [NODES]`: 同じ性質（反転、逆順、`maxlen`、小さい予算、`multipv` と単独の問い、`keepTable`）を多くの図で。
- `python tests/tsume/compare_kh.py TOKI KH FIGURES.jsonl OUTDIR [JOBS [NODES]]`: KH との突き合わせ。
- 上流の `tests/usi.py` は変えていない。

`tests/tsume/cases.jsonl` の図 105 は、TSUME の生成モデルと逆算で作った図が大半で、一部は [やねうら王の詰将棋局面集（2020）](https://yaneuraou.yaneu.com/2020/12/25/christmas-present/) と floodgate の棋譜の局面から作った。人間が創作した詰将棋は入れていない。

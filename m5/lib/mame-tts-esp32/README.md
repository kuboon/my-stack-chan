# mame-tts-esp32 — 端末の中の日本語音声合成

[kyoro/mame-tts-esp32](https://github.com/kyoro/mame-tts-esp32) 1.0.0
(Apache-2.0、commit `08dce038b72e5d3292ea416d2163c75e8aec4b59`)
から、合成に要るファイルだけを持ってきたもの。帰属は `NOTICE`、ライセンスは
`LICENSE` と `LICENSES/`、モデルの出所は `docs/DATA.md`。使うコードは
`m5/src/tts.*`。

mame-tts の非公式の移植で、mame-tts や chibi-tts の作者が作ったり認めたりした
ものではない。

## 持ってきたもの

- `src/mame_tts.*`、`src/mame_models.c`、`src/models/*.inc` (モデル 3 つ、562KB)
- `src/internal/` (P4 用の `simd_esp32p4.S` を除く)
- `LICENSE`、`NOTICE`、`LICENSES/`、`docs/DATA*.md`

Arduino のクラス (`MameTTS.h`) と裏で再生する部分 (`mame_tts_player.*`)
は使わないので入れていない。`library.json` はこのリポジトリ用に書いたもの。

## 変えたところ

どれもファイルの先頭に書いてある。作られる音は変わらない。

- `src/internal/port.cpp`: 作業領域の置き場所。上流は内部 RAM
  が空いているだけ使うが、ここでは 48KB を必ず残し、1 つのバッファには残りの 4
  分の 1 までしか使わず、ほかは PSRAM に置く。PSRAM
  も無ければ失敗を返す。Wi-Fi、画面、スピーカーと同居させるため。
- `src/internal/port.h`、`src/internal/simd_esp32s3.S`: 速さの要る関数を IRAM
  に置かず、フラッシュ (命令キャッシュ) から動かす。S3 では IRAM の分だけ内部
  RAM が減るため。

新しい版にするときは、同じファイルを取り直して上の変更を入れ直し、
`m5/test/host/run.sh` を通す。

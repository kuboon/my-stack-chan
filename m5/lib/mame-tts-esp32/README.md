# mame-tts-esp32 — 端末の中の日本語音声合成

[kyoro/mame-tts-esp32](https://github.com/kyoro/mame-tts-esp32) 1.0.0
(Apache-2.0、commit `08dce038b72e5d3292ea416d2163c75e8aec4b59`)
から、合成に要るファイルだけを持ってきたもの。帰属は `NOTICE`、ライセンスは
`LICENSE` と `LICENSES/`、モデルの出所は `docs/DATA.md`。使うコードは
`m5/src/tts.*`。

mame-tts の非公式の移植で、mame-tts や chibi-tts の作者が作ったり認めたりした
ものではない。

## 持ってきたもの

- `src/mame_tts.*`、`src/mame_models.c`、`src/models/*.inc` (読みのモデル 2
  つ、360KB。声のモデルは下の kome-tts のもの)
- `src/internal/` (P4 用の `simd_esp32p4.S` を除く)
- `LICENSE`、`NOTICE`、`LICENSES/`、`docs/DATA*.md`

Arduino のクラス (`MameTTS.h`) と裏で再生する部分 (`mame_tts_player.*`)
は使わないので入れていない。`library.json` はこのリポジトリ用に書いたもの。

## 変えたところ

どれもファイルの先頭に書いてある。

- `src/internal/port.cpp`: 作業領域の置き場所。上流は内部 RAM
  が空いているだけ使うが、ここでは 48KB を必ず残し、1 つのバッファには残りの 4
  分の 1 までしか使わず、ほかは PSRAM に置く。PSRAM
  も無ければ失敗を返す。Wi-Fi、画面、スピーカーと同居させるため。
- `src/internal/port.h`、`src/internal/simd_esp32s3.S`: 速さの要る関数を IRAM
  に置かず、フラッシュ (命令キャッシュ) から動かす。S3 では IRAM の分だけ内部
  RAM が減るため。
- `src/internal/voice.*`: 幅が 135 より狭い声と、0
  で埋めた列のある声を読めるようにした。上流の声で作られる音は変わらない。
- `src/mame_models.c`: 声のモデルを kome-tts のものに替えた。

## 声のモデル (kome-tts)

`src/models/kome-voice-30kb.inc` は
[kome-tts](https://github.com/satoru-net/kome-tts) (Apache-2.0、試作版、commit
`69fe82de1f8bbc23db186588e25ec52c576cafe0`) の `voice/micro/voice-30kb.lzma`。
上流の声 (202KB、4 つの声、英語も話す) の代わりに使う。44KB で、声は mio
だけ、日本語だけ。英語は `english_as_kana` でカタカナ読みにする。

`m5/tools/convert_kome_voice.py` で、値はそのままに詰め方だけを変えてある (3
ビットの重みを 4 ビットに、幅を 76 から 80 に)。15.8KB と 58.9KB
の声も同じスクリプトで変換でき、`src/mame_models.c` の 2 行を直せば替えられる。

新しい版にするときは、同じファイルを取り直して上の変更を入れ直し、
`m5/test/host/run.sh` を通す。

# koyori-cmd — 端末の中で決まった言葉を聞き取る

[yossy79/Koyori-CMD](https://github.com/yossy79/Koyori-CMD) 0.1.0
(Apache-2.0、commit `80f233e45f7182abd0335010635e3fecbc86729e`)
から、認識に要るファイルだけを持ってきたもの。かなで登録した読みに近い発話を、ESP32-S3
の中だけで見つける。「スタックちゃん」という呼びかけに使う
(`m5/src/wake_detector.*`)。

- 持ってきたもの: `src/` のすべて、`LICENSE`、`NOTICE`。中身は変えていない。
- `library.json` はこのリポジトリ用に書いたもの。上流のビルドと同じ
  `-O3 -ffp-contract=off` を付ける。
- 音響モデル (約 170KB) は `src/detail/stream_generated.h`
  にあり、ファームウェアに入る。学習データの出所は `NOTICE`。

新しい版にするときは、同じファイルを取り直して `m5/test/host/run.sh` を通す。

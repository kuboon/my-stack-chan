---
title: M5 ファームウェア — Wasm ランタイム、API、単独モード
order: 2
date: "2026-10-15"
summary: スタックちゃん (M5) 側の設計案。ハードウェア、Wi-Fi の状態遷移、認証、HTTP / WebSocket API、単独モード、Wasm のホスト関数 (ABI)。
---

`m5/` に置くファームウェアの設計案。まだ案なので、作りながら直す。

## 土台

- 機種: M5Stack 公式 **StackChan (SKU: K151)**。本体は CoreS3 (ESP32-S3)
  - 顔: 2.0 インチのタッチ画面
  - 耳・口: マイク 2 つ、1 W スピーカー
  - 首: SCS0009 シリアルサーボ 2 つ (左右 yaw は 360° 連続回転、上下 pitch は
    90°)。位置のフィードバックあり。UART1 (GPIO6 TX / GPIO7 RX、1 Mbps 半二重)
    につながっているとされる
    ([Zephyr のボード資料](https://docs.zephyrproject.org/latest/boards/m5stack/m5stack_stackchan/doc/index.html)。
    M5Stack 公式資料で要確認)
  - ほか: カメラ、9 軸 IMU、近接・照度、RGB LED、赤外線、3 ゾーンのタッチ、NFC、
    microSD、バッテリー
  - 出荷時のファームウェアは使わず焼き替える
- フレームワーク: ESP-IDF (+ Arduino as component)、PlatformIO でビルド
- 顔: [m5stack-avatar](https://github.com/stack-chan/m5stack-avatar)
- Wasm ランタイム:
  [WAMR (WebAssembly Micro Runtime)](https://github.com/bytecodealliance/wasm-micro-runtime)。
  ESP-IDF を公式にサポートし、メンテナンスも続いている。インタプリタ
  (fast-interp) で動かす。

  > WAMR と wasm3 の違い: どちらも小さなマイコンで Wasm を動かすランタイム。
  > wasm3 はより小さく速いインタプリタだが、2022 年ごろから開発がほぼ
  > 止まっている。WAMR は少し大きいが、Bytecode Alliance (Wasmtime と同じ団体)
  > が開発を続けていて、ESP-IDF 向けのサンプルや資料もある。長く使うので WAMR
  > にする。

- 保存先: Wasm・画像・設定は LittleFS (大きいものは microSD)、Wi-Fi の認証情報・
  共有鍵・各種トークンは NVS (暗号化パーティション)

## Wi-Fi の状態

```
       起動
        │
保存済み Wi-Fi あり? ──no──▶ [AP]  stackchan-XXXX / 192.168.4.1
        │yes                    │ POST /wifi/connect
        ▼                       ▼
     [STA 接続中] ──失敗──▶ [AP] (失敗理由を iPad に返す)
        │成功
        ▼
     [STA]  単独モード。mDNS: stackchan.local / _stackchan._tcp
        │ 本体操作 or POST /wifi/forget
        ▼
       [AP]
```

- AP 中もスキャンできるよう、スキャンと接続試行は AP+STA モードで行う。
- いまの実装では、Wi-Fi の設定は下の HTTP API ではなく、認証した WebSocket の
  `wifi.scan` / `wifi.connect` / `wifi.forget` で行う
  ([プロトコル](./protocol))。STA 中も頭は同じ Wi-Fi の iPad で、Worker
  (単独モード) はまだない。
- AP のパスワードは端末ごとに生成して NVS に保存し、画面に表示 (QR も)。
- AP のときは iPad が頭 (直結モード)、STA のときは Cloudflare Worker が頭
  (単独モード)。

## API の認証

M5 の API を使えるのは、**最初にハンドシェイクしたアプリだけ**。

### ペアリング

1. M5 がペアリング済みでないときだけ `POST /pair` を受け付ける。
2. アプリと M5 が X25519 の公開鍵を交換し、ECDH で共有の秘密を作る。
3. 両方の画面に、両者の公開鍵から作った 6 桁の確認コードを表示する。ユーザーが
   一致を確かめ、M5 の画面をタッチして承認する。一致しなければ中止する
   (間に入られた場合はコードが食い違う)。
4. HKDF で共有の秘密から鍵 (署名用と暗号化用) を作り、M5 は NVS に、iPad は
   Keychain に保存する。
5. 以降 `POST /pair` は 403 を返す。

ペアリングを消すのは本体操作だけ (例: 胴体のタッチを長押ししながら起動)。API
からは消せない。

### リクエストの署名と暗号化

- すべての HTTP リクエストに、署名用の鍵による HMAC-SHA256 を付ける。署名する
  のは メソッド・パス・時刻・ノンス・ボディのハッシュ。M5 は時刻のずれと
  ノンスの再利用を拒否する (M5 は起動時に時刻を知らないことがあるので、
  `GET /pair/challenge` で M5 が出すチャレンジを使う方式も用意する)。
- WebSocket は接続時に同じ方式で認証する。
- Wi-Fi のパスワード、Worker の鍵、Home Assistant のトークンなど秘密を含む
  ボディは、暗号化用の鍵で AES-GCM 暗号化する。
- 平文の HTTP なので、盗聴されても困らない内容 (音声を除く) 以外は暗号化する
  ことを基本にする。音声も将来は暗号化を検討する。

## HTTP API (案)

ベース: AP 中は `http://192.168.4.1`、STA 中は `http://stackchan.local`

| メソッド | パス             | 内容                                              |
| -------- | ---------------- | ------------------------------------------------- |
| `GET`    | `/info`          | 機種、ファームウェアのバージョン、空き容量、状態  |
| `POST`   | `/pair`          | ペアリング (未ペアリングのときだけ)               |
| `PUT`    | `/config/worker` | Cloudflare Worker の URL とデバイス用の鍵         |
| `PUT`    | `/config/ha`     | Home Assistant の URL、トークン、使うエンティティ |
| `GET`    | `/wifi/scan`     | 周りの SSID 一覧 (RSSI、暗号化の有無)             |
| `POST`   | `/wifi/connect`  | `{ ssid, password }` で接続を試み、結果を返す     |
| `POST`   | `/wifi/forget`   | 保存した Wi-Fi を消して AP に戻る                 |
| `PUT`    | `/wasm`          | `behavior.wasm` を差し替える (本体はバイナリ)     |
| `POST`   | `/wasm/rollback` | ひとつ前の Wasm に戻す                            |
| `GET`    | `/images`        | 保存している画像の一覧                            |
| `PUT`    | `/images/{name}` | 画像 (PNG / JPEG) を保存                          |
| `DELETE` | `/images/{name}` | 画像を消す                                        |
| `GET`    | `/ws`            | WebSocket。音声と制御メッセージ (下記)            |

- `/info` (公開してよい項目だけ) と `/pair` 以外は、[認証](#api-の認証) の署名が
  必須。

## WebSocket `/ws`

直結モードで iPad が頭になるときに使う。単独モードで M5 が Worker に張る
WebSocket も、向きが逆なだけで同じメッセージを使う。

- **バイナリフレーム**: 音声。M5 → 頭はマイク、頭 → M5 は TTS の音声。16 kHz /
  16 bit / モノラル PCM。
- **テキストフレーム**: JSON の制御メッセージ。

```json
{ "type": "listen.start" }
{ "type": "listen.end" }
{ "type": "speak.start", "text": "こんにちは" }
{ "type": "speak.end" }
{ "type": "face", "expression": "happy" }
{ "type": "event", "name": "touch", "x": 120, "y": 80 }
{ "type": "tool.call", "id": "c1", "name": "ha.call_service", "args": { "domain": "light", "service": "turn_off", "entity_id": "light.living" } }
{ "type": "tool.result", "id": "c1", "ok": true, "result": {} }
```

## ファームウェアの更新 (OTA)

USB ケーブルなしで、ペアリングした iPad アプリからファームウェアを書き換えられる
([プロトコル](./protocol#ファームウェアの更新-))。

- フラッシュ (16MB) にファームウェアの置き場所を 2 つ (`app0` / `app1`、各
  3.75MB) 持ち、動いていない方に書く。今のファームウェアは約 3.6MB。
- 新しい版は仮に起動し、30 秒動けば確定する
  (`esp_ota_mark_app_valid_cancel_rollback`)。
  それより前に止まれば、ブートローダーが前の版に戻す。
- main に m5 の変更が入るたびに、CI (`.github/workflows/m5.yml`) がビルドした
  `firmware.bin` と `firmware.bin.sha256` を GitHub Release
  `firmware-<コミットの
  先頭 7 桁>`
  に載せ、最新のリリースにする。アプリの「最新版で更新」は `releases/latest`
  からそれを取り、大きさと SHA-256 を確かめてから、いつもの `ota.begin`
  で送る。リポジトリは公開なので、トークンは要らない。 スタックちゃんの Wi-Fi
  (インターネットなし) につないでいるときは、先にダウンロード
  だけしておき、つないでから送る。
- 署名つきの更新も受け付ける: 開発者が署名鍵で署名した `firmware.bin`
  なら、ペアリングの 鍵がなくても `POST /ota/signed` で書ける (Mac から
  `m5/tools/ota_push.sh`)。
  公開鍵はファームウェアに埋め込み、書き終えたあとに署名を確かめてから次の起動にする。
  最初の 1 回だけ、公開鍵を入れた版を USB で書く。
- KoeAct-JP
  のモデルなど大きいデータは、ファームウェアとは別のパーティションに置く
  ので、ファームウェアの大きさには入らない。
- ファームウェアは署名していない。ペアリングしたアプリなら、どんなファームウェア
  でも書ける。

| パーティション | 大きさ | 中身                                  |
| -------------- | ------ | ------------------------------------- |
| `nvs`          | 20KB   | ペアリングの鍵、家の Wi-Fi など       |
| `app0`, `app1` | 3.75MB | ファームウェア (片方が動いている)     |
| `model`        | 5MB    | KoeAct-JP の Ralomi (`.espdl`、4.8MB) |
| `a2`           | 1.25MB | KoeAct-JP のデコーダの重み (1.1MB)    |
| `spiffs`       | 2.1MB  | 将来の Wasm や画像                    |

## 音声の命令

「右を向いて」「2 回うなずいて」「LED を青にして」のような決まった命令は、iPad
もネットも使わず、スタックちゃんが自分で聞き取って実行する。

- モデル: [KoeAct-JP](https://huggingface.co/ayousanz/KoeAct-JP) (Apache-2.0)。
  日本語の音声から、文字起こしを挟まずに Action JSON を直接出す。Ralomi の音声
  エンコーダ (2.05M) と文法制約つきのデコーダ (0.54M)。作者の計測で、CoreS3
  で話し終わりから 0.53 秒 (P50)。
- 命令の種類 (Action スキーマ v1): `look` (向く)、`turn` (回る)、`nod`
  (うなずく)、 `shake` (首を振る)、`bow` (おじぎ)、`set_expression`
  (表情)、`set_led` (LED の色)、 `set_volume` / `adjust_volume`
  (音量)、`set_brightness` / `adjust_brightness` (画面の明るさ)。1 回に 2
  つまで。
- 録音のたびに、マイクの音をアプリへ送るのと同時にモデルにも流す。0.4 秒ずつ
  認識を進めるので、話し終わったあとに残るのは最後の区切りと出力だけ。モデルに
  流すのは録音の最初の 6 秒まで (モデルが PSRAM を 4.4MB 使うので、デコーダの
  作業領域とカメラの画像の分を残す)。
- 0.4 秒の区切りの計算は 0.26 秒。ESP-DL は KoeAct-JP と同じ 3.3.13 にする
  (Arduino 同梱の 3.3.11 は行列積が遅く、1.4 秒かかる)。
- 命令である確率 `p_act` が 0.97 以上なら、その場で実行し、`listen.end` に結果を
  付けてアプリに知らせる (アプリは返事をしない)。それ以外はこれまで通りアプリが
  会話として答える ([プロトコル](./protocol#スタックちゃんで聞き取った命令-))。
- アプリがつながっていなくても、画面をタップするか頭に手を置けば命令だけは聞く。
- 同じモデルからひらがなの文字起こしも出る (Ralomi の CTC)。精度は会話に使うには
  粗いので、今は記録用。
- 誤作動: 作者の評価で、命令でない話し声が続くと 1 時間に 1〜4 回ほど誤って
  反応する。そのため常に聞き続けず、タップで録音したときだけ判断する。
- 評価は合成音声だけなので、実際の声と部屋では精度が下がる見込み。

### 置き場所

| もの                               | 場所                                                              |
| ---------------------------------- | ----------------------------------------------------------------- |
| デコーダと前処理のソース           | `m5/lib/koeact` (KoeAct-JP のファームウェアから、帰属は `NOTICE`) |
| 実行する部分                       | `m5/src/commands.*` (専用のタスク、スタックは PSRAM)              |
| 命令の実行                         | `m5/src/actions.*`                                                |
| モデル (Ralomi の `.espdl`、4.8MB) | フラッシュの `model` パーティション                               |
| デコーダの重み (1.1MB)             | フラッシュの `a2` パーティション                                  |

モデルはリポジトリに入れず、`m5/tools/flash_koeact.sh` が KoeAct-JP の決まった
revision から取得し、SHA-256
を確かめて書き込む。書き込んでいなければ、この機能は 自動で無効になる。

## 自分の声

文を受け取って、スタックちゃんが自分で声を作ってしゃべる。iPad
もネットも使わない ([プロトコル](./protocol#スタックちゃんの声-))。

- 音声合成: [mame-tts-esp32](https://github.com/kyoro/mame-tts-esp32) 1.0.0
  (Apache-2.0。mame-tts の非公式の移植)。漢字かな交じり文をそのまま読む。24
  kHz。
- 声のモデル: [kome-tts](https://github.com/satoru-net/kome-tts)
  (Apache-2.0、試作版) の 30KB のもの。mame-tts の声 (202KB) より軽い代わりに、
  女性の声 mio だけで、英語はカタカナ読みになる。
- 高さは `config::kTtsPitch` (+3 半音)、速さは `kTtsSpeed`。読み間違える言葉は
  `m5/src/tts.cpp` の `kWords` に足す。
- アプリで「iPad の声」と「スタックちゃんの声」を選べる。既定は iPad の声。
- 容量: モデル 405KB とコードはファームウェアに入る (Wi-Fi の更新だけで
  使えるように、別のパーティションにはしない)。
- メモリ: 合成の作業領域は最大で約 220KB。全部を内部 RAM に置くと Wi-Fi
  やスピーカーの分が無くなるので、内部 RAM は 48KB を必ず残し、入らない分は
  PSRAM に置く (上流からの変更点は
  `m5/lib/mame-tts-esp32/README.md`)。使うのは声を
  作る間だけで、作り終えたらすぐ返す (カメラも PSRAM を使うため)。
- PSRAM に 1MB
  以上空きがあれば、モデルもその間だけ写して速く読む。なければフラッシュから読む。
- 速さ: 上流の計測では S3 で 1 秒の声に 0.54〜0.66 秒 (作業領域が内部 RAM
  にあるとき、mame-tts の声で)。kome-tts の声は計算が少ないが、S3
  では測っていない。PSRAM に置くと遅くなるので、間に合わないときは文を最後まで
  作ってから鳴らす
  (`m5/src/pace.h`)。文の途中で途切れない代わりに、しゃべり出しが 遅くなる。
- 起動の最後に一度エンジンを作って捨て、使えるかどうかを確かめる。だめなら
  `ready` の `say` を `false` にする。
- **実機ではまだ動かしていない。** 声を作る速さと内部 RAM の空きは、アプリの
  「…」→「この声で話してみる」で会話の欄に出る (シリアルにも `tts:` で出る)。

| もの               | 場所                                                    |
| ------------------ | ------------------------------------------------------- |
| 合成の本体とモデル | `m5/lib/mame-tts-esp32` (上流のコピー、帰属は `NOTICE`) |
| 実行する部分       | `m5/src/tts.*` (専用のタスク、スタックは PSRAM)         |
| 鳴らし始める判断   | `m5/src/pace.h`                                         |

ファームウェアを配るときは mame-tts-esp32 (kome-tts の声の分も `NOTICE` にある)
と KoeAct-JP のライセンス表示を 一緒に渡す。CI がリリースに
`third-party-licenses.txt` として付ける。

## 踊る

周りで流れている音楽を本体のマイクで聞き、拍に合わせて踊る。iPad
もネットも使わない ([プロトコル](./protocol#踊る-))。

- 拍の見つけ方 (`m5/src/beat_tracker.*`): 16 ms ごとに 512 点の FFT
  をとり、50〜7000 Hz を 24 の帯に分けて、前より大きくなった分
  (スペクトルフラックス) を「音の立ち上がり」とする。0.5 秒ごとに直近 6
  秒の立ち上がりの自己相関でテンポを決め (65〜190 BPM、120 BPM
  あたりを好む)、くし形のフィルタで拍の位置を決める。続けて 2
  回同じテンポになったら踊り始め、テンポが変わればついていく。
- 拍は 0.45 秒前に分かるので、首は拍に間に合うように早めに動かし始める。
  マイクから届くまでの遅れ (`config::kDanceMicLatencyMs`、80 ms) を差し引く。
  実機で拍より遅れるなら大きく、早いなら小さくする。
- 振り付け (`m5/src/dance_moves.*`): 8 拍ごとに、うなずく → 左右に揺れる →
  見回す → 弾む、を繰り返す。150 BPM より速い曲は 2 拍に 1 回動く。
- LED は拍ごとに光って消える。左右交互に光り、小節の頭は両側。色は小節ごとに
  変わる。口は拍で開き、小節の頭で大きく開く。表情はにこにこ。
- 吹き出し: テンポを探している間は「♪ きいてるよ」、見つかったら「♪ 120」の
  ように BPM。
- 15 秒続けて拍が見つからなければ自分でやめる。
- 160 BPM を超える速い曲は、半分のテンポで拍を取ることが多い (振り付けはもともと
  150 BPM より速いと 2 拍に 1 回なので、首の動きは変わらない)。
- 試した範囲: 合成した曲 (90〜180
  BPM、雑音入り、離れた小さな音、途中のテンポ変化) で、拍から ±50 ms に 9
  割以上、テンポ確定まで 5 秒ほど
  (`m5/test/host/test_beat_tracker.cpp`)。マイクの遅れを差し引いた LED
  の光る時刻も、合成した曲で拍から ±20 ms
  に入った。実際の部屋と曲では試していない。

## 単独モード

STA でつながっているときは、iPad なしで動く。

- 起動したら Worker (`wss://…`) に WebSocket でつなぎ、デバイス用の鍵で認証
  する。切れたら間隔を空けて再接続する。
- 会話: タッチ (のちに VAD) で録音を始め、PCM を Worker に送る。Worker が STT →
  LLM → TTS をして、音声と制御メッセージ (表情など) を返す。
- Home Assistant: Worker が `tool.call` を送ってきたら、M5 が LAN 内の HA の
  REST API を呼び、`tool.result` を返す。設定で許可したエンティティ以外は
  拒否する。HA の WebSocket API を購読し、決めた出来事を `event` として Wasm と
  Worker に渡す。
- Worker に届かないときは画面に表示する。同じ Wi-Fi の iPad が `/ws`
  につないできたら、iPad を頭にする。

## Wasm の ABI (案)

Wasm モジュールは 1 つ (`behavior.wasm`)。線形メモリは 1〜2 ページ (64〜128 KB)
程度を目安にし、上限をランタイム側で決める。

### M5 が提供する関数 (import、モジュール名 `stackchan`)

| 関数                          | 内容                              |
| ----------------------------- | --------------------------------- |
| `log(ptr, len)`               | ログ出力 (UTF-8)                  |
| `now_ms() -> i64`             | 起動からのミリ秒                  |
| `face_set(expression: i32)`   | 表情 (neutral / happy / sad / …)  |
| `gaze(x: f32, y: f32)`        | 視線                              |
| `servo_move(axis, angle, ms)` | 首を動かす (axis: 0=yaw, 1=pitch) |
| `image_show(ptr, len)`        | 保存済み画像を名前で表示          |
| `say(ptr, len)`               | 頭にしゃべる内容を依頼 (TTS 経由) |
| `send(ptr, len)`              | 頭へ任意の JSON を送る            |

### Wasm が提供する関数 (export)

| 関数                            | 呼ばれるとき                             |
| ------------------------------- | ---------------------------------------- |
| `init()`                        | 読み込み直後に 1 回                      |
| `on_tick(now_ms: i64)`          | 一定間隔 (例: 50 ms)                     |
| `on_event(kind: i32, ptr, len)` | タッチ、ボタン、発話開始/終了、受信 JSON |
| `alloc(len) -> ptr`             | M5 が文字列を渡すときの領域確保          |

- 1 回の呼び出しに時間制限 (命令数 or 時間) をかけ、超えたら止める。
- `init` が trap したら前の Wasm に自動で戻す。

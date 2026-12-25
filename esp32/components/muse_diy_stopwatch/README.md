# museStopWatch (`dev/stopwatch`)

M5Stack StopWatch（ESP32-S3R8 / 16 MiB Flash / 8 MiB Octal PSRAM / 466×466 円形タッチ液晶）向けの Muse Gadgets SDK カスタム構成です。

## 主な追加・変更機能

- **ローカル日本語音声合成（`LexiBit-Yomi Fast` + `chibi-tts` 蒸留版）**
  - テキスト正規化・形態素解析・読み／アクセント推定（G2P）は、Flash-mmap ネイティブ C++ 移植版 **LexiBit-Yomi Fast**（`LBQ9` 量子化モデル 653.9 KiB + 圧縮 LOUDS 辞書 63,954 語 / 83,859 レコード + ESP32-S3 PIE INT8 SIMD 動的タイリング推論、G2P 約 112 ms・Scalar F32 比 約 5.9 倍高速化）を実行。
  - 英語語彙フォールバックとして `simulacra-inc/chibi-yomi`（Apache-2.0）由来の `msw_en_words`（8,932 語、`.rodata` 75.2 KiB）を統合し、ハイフン語・複合語・CamelCase・2〜3 文字大文字略語（`Wi-Fi` / `StopWatch` / `AI` / `USB` 等）を自然なカタカナ読みへ変換。
  - LexiBit の一時コンテナは全て PSRAM（`PsramAlloc`）へ配置し、内部 SRAM スパイクをゼロ化。長文は読点での先読み分割（`SAY_SOFT_SPLIT_CHARS`）および Markdown 記法（コードブロック・リンク・箇条書き等）のクリーンアップを行ってから合成。
  - 音声合成バックエンドは 24 kHz 蒸留版 `chibi-tts`（既定話者 `yamato`、`ailog` 等へ `chibi_model` パーティション書換のみで切替可。16 kHz へ 3:2 リサンプリングして逐次再生）。
  - シリアルコンソールから `>msw.yomi <text>`（G2P 読み・アクセント確認）、`>msw.tts <text>` / `>msw.say <text>`（ローカル読み上げ）、`>msw.tts.cfg int8=0|1`（PIE INT8 / Scalar F32 切替）などを実行可能。
- **Muse ライブ音声通話（`CONFIG_MUSE_REALTIME_VOICE=y`）**
  - 本家のリアルタイム音声通話を有効化（**設定 > サウンド > ボイスノート優先** で従来のボイスノート＋ローカル読み上げへ切替可）。
- **ウェイクワード（`CONFIG_MUSE_WAKEWORD_ENABLE=y` / ExecuTorch `"ねぇ、ごま"` & `"Hey Muse"` 実行時切替）**
  - 本家標準の ExecuTorch + ESP-NN ストリーミング MixedNet を有効化し、`nee_goma.pte` と `hey_muse.pte` の両モデルを Flash へ同梱（`CONFIG_MUSE_WAKEWORD_MODEL_NEE_GOMA=y`、既定は **「ねぇ、ごま」**）。**設定 > ウェイクワード > フレーズ** またはシリアル（`>wake.goma` / `>wake.muse`）で再起動なしに切り替え可能（NVS `ww_model` へ保存、ウェイクワード起動時はボイスノート＋ローカル日本語読み上げとして動作）。
  - カスタムウェイクワードの学習・量子化・`.pte` エクスポート・組み込み手順は [`docs/custom_wakeword_guide.md`](docs/custom_wakeword_guide.md) を参照。
  - StopWatch 向けの 3 段階バッテリー保護（**オフ / 画面点灯中のみ / 点灯中 + USB**、電池＋画面消灯中は必ずスリープ）を統合（**設定 > ウェイクワード**、シリアル `>wake.off` / `>wake.screen` / `>wake.usb`）。
  - `sound.play` を維持したまま Voice session の PSRAM バッファ（`MP3_BUF` 128 KiB / `IN_BYTES` 2 秒 / `OUT_BYTES` 1 秒）と録音終了時のオフライン退避バッファ（`s_rec`）縮小を調整し、ウェイクワード＋ローカル TTS（LexiBit + `chibi-tts`）併用時の PSRAM 余白を確保。
- **日本語フォント・日本語 UI ローカライズ（`CONFIG_MUSE_UI_LANG_JA=y`）**
  - Noto Sans JP Medium 16 / 20 / 24 px（4 bpp、JIS X 0208 7,064 字 × 3 サイズ）を `MSWF v2` 形式で 4 MiB の `msw_font` パーティションへ配置。
  - 本家の `muse_lang` 基盤に日本語（`MUSE_UI_LANG_JA`）を追加し、ステータス・キャプション・ペアリング・設定画面全体を日本語表示。
- **その他 StopWatch 向け UI / 管理機能**
  - BMI270 加速度センサーによる自動上下画面回転（**設定 > 画面 > 画面の回転 > 自動 (上下反転)**）。
  - スピーカーボタン押下中のみ上下フリックで音量を変更する誤操作防止モード（**設定 > サウンド > ボタン押下で音量変更**、単押しでのスピーカー ON/OFF 切替と両立）。
  - Web 設定画面（AP Mode QR / Web QR）、保存済み Wi-Fi 切替、チャット一覧ページ（ホーム画面から右フリック `→` で開く左タイルに配置し、メイン＋サイドチャット最大 32 件の切替・一覧更新・追加・長押し削除に対応。本家 `Settings > Chat` セッション管理基盤へ統合し、未作成 404・削除済みチャット自動リカバリや即時サブスクリプション切替に対応）、アバター切替（公式アバター表示名 `Jolly` / ID `muse` 互換）、シリアルメモリ計測（`>msw.mem`）。
- **本家 Muse Gadgets SDK 取り込み状況**
  - `meta/muse-gadget-sdk` `main`（`4337328c` / 2026-12-24 時点）までマージ済み。
  - ハンズフリー応答中の画面タップによる割り込み中断（#900）、WASM アプリからの音声再生（#781 / #928）、CJK＋画面言語文字の 2 段フォールバック描画（#921）、起動時押下中 GPIO ボタンの誤入力防止（#911）、遅延 BLE 切断・保留ターンキュー修正（#739 / #922）などを取り込み済み。

## 16 MiB Flash パーティション構成（`esp32/partitions_musestopwatch.csv`）

| パーティション | Offset | Size | 用途 |
|---|---:|---:|---|
| `ota_0` / `ota_1` | `0x020000` / `0x420000` | 4 MiB × 2 | デュアル OTA アプリスロット |
| `lexibit_data` | `0x830000` | 1,728 KiB | `LexiBit-Yomi Fast` コンテナ（`lexibit-fast-msw.bin`, `LXB1` 形式：量子化モデル・静的テーブル・63,954 語 LOUDS 辞書） |
| `chibi_model` | `0x9E0000` | 2,176 KiB | `chibi-tts` 蒸留専用モデル（`chibi-yamato-distill.bin`, `CHB1` 形式） |
| `msw_font` | `0xC00000` | 4 MiB | Noto Sans JP 16/20/24 px ビットマップ（`muse_font_cjk_noto_jp.bin`） |

※モデルバイナリの準備手順は [`sanotts/model/README.md`](sanotts/model/README.md) を参照してください。

## 取り込み・参考にしたリポジトリおよびクレジット

| プロジェクト | リポジトリ / URL | ライセンス | 用途・参考箇所 |
|---|---|---|---|
| **Muse Gadgets SDK** | https://github.com/meta/muse-gadget-sdk | Apache-2.0 | 本家ファームウェア・プロトコル・UI・ライブ音声通話基盤 |
| **museStopWatch** | https://github.com/haiatto/museStopWatch | Apache-2.0 | StopWatch 向けカスタマイズ基盤（日本語 UI・Web 設定・サイドチャット・`sanoTTS-jp` 統合） |
| **LexiBit-Yomi** | https://github.com/sizumita/lexibit-yomi<br>https://huggingface.co/sizumita/lexibit-yomi | Apache-2.0（コード）<br>CC BY-SA 4.0（モデル・辞書） | 日本語 G2P（形態素解析・読み・アクセント推定）ネイティブ C++ 移植元（`lexibit-yomi-fast.lbq` / `dictionary.lyx` / `runtime/`） |
| **chibi-yomi** | https://github.com/simulacra-inc/chibi-yomi | Apache-2.0 | 英単語→カタカナ読み辞書 `msw_en_words`（8,932 語、`words.tsv` 由来） |
| **sanoTTS-jp** | https://github.com/ayutaz/sanoTTS-jp | MIT（コード） | 音声再生リング連携（`saan_pcm.c`）および初期ローカル TTS 統合時の参考実装（現行ビルドの G2P・TTS は `LexiBit-Yomi Fast` + `chibi-tts` へ移行済み） |
| **chibi-tts / chibi-runtime** | https://github.com/simulacra-inc/chibi-tts<br>https://github.com/simulacra-inc/chibi-runtime | Apache-2.0 (Copyright 2026 Sakasegawa) | `chibi-tts` モデル構造・音素/ピッチ仕様・ソースフィルタ合成アルゴリズム |
| **chibi-tts-esp32** | https://github.com/Corvelis/chibi-tts-esp32 | Apache-2.0 | ESP32-S3 向け C++17 W8A8/PIE SIMD 推論カーネル、5-bit 量子化、小型蒸留デコーダー・ピッチ補正構造、起動時 SIMD セルフテスト（`checkSimd`）、8 サンプル漸化式ボコーダ最適化 |
| **chibi-tts-ailog** | https://huggingface.co/AILogDev/chibi-tts-ailog | Apache-2.0 | 配布済み蒸留日本語話者モデル（`ailog-distill.bin`、差替対応） |
| **Noto CJK (Noto Sans JP)** | https://github.com/notofonts/noto-cjk | SIL OFL 1.1 | 日本語字幕・UI 用フォント（Noto Sans JP Medium 16 / 20 / 24 px） |
| **Bosch BMI270 SensorAPI** | https://github.com/boschsensortec/BMI270_SensorAPI<br>（`M5StopWatch-UserDemo` 経由） | BSD-3-Clause (Copyright 2023 Bosch Sensortec GmbH) | BMI270 IMU 初期化コンフィグ（`v2.86.1`、`msw_bmi270_config.c`、自動上下画面回転に使用） |

各コンポーネントの詳細は以下も参照してください。

- [`docs/custom_wakeword_guide.md`](docs/custom_wakeword_guide.md)
- [`sanotts/lexibit/NOTICE-lexibit.txt`](sanotts/lexibit/NOTICE-lexibit.txt)
- [`sanotts/en_words/NOTICE-en-words.txt`](sanotts/en_words/NOTICE-en-words.txt)
- [`sanotts/chibi/NOTICE-chibi.txt`](sanotts/chibi/NOTICE-chibi.txt)
- [`sanotts/model/README.md`](sanotts/model/README.md)
- [`sanotts/upstream/NOTICE.md`](sanotts/upstream/NOTICE.md)
- [`../muse/fonts/README.md`](../muse/fonts/README.md)

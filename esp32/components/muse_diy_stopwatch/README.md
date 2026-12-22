# museStopWatch (`dev/stopwatch`)

M5Stack StopWatch（ESP32-S3R8 / 16 MiB Flash / 8 MiB Octal PSRAM / 466×466 円形タッチ液晶）向けの Muse Gadgets SDK カスタム構成です。

## 主な追加・変更機能

- **ローカル日本語音声合成（`chibi-tts` 蒸留版 / `sanoTTS-jp`）**
  - 既定エンジンは 24 kHz 蒸留版 `chibi-tts`（既定話者 `yamato`、`ailog` 等へパーティション書換のみで切替可。16 kHz へ 3:2 リサンプリングして逐次再生）。
  - 形態素解析・アクセント推定（G2P）は `sanoTTS-jp` の軽量 OpenJTalk 辞書（`sano_dict`）を共用。
  - `sanoTTS-jp` も同一フラッシュ上に共存しており、シリアルから `>msw.tts.cfg engine=sano` / `engine=chibi` で切り替え可能。
- **Muse ライブ音声通話（`CONFIG_MUSE_REALTIME_VOICE=y`）**
  - 本家のリアルタイム音声通話を有効化（**Settings > Sound > Voice notes** で従来のボイスノート＋ローカル読み上げへ切替可）。
- **日本語フォント（Noto Sans JP Medium 16 / 20 / 24 px, 4 bpp）**
  - JIS X 0208（7,064 字 × 3 サイズ）を `MSWF v2` 形式で 4 MiB の `msw_font` パーティションへ配置し、英字フォントサイズに合わせてフォールバック表示。
- **その他 StopWatch 向け UI / 管理機能**
  - BMI270 加速度センサーによる自動上下画面回転（**Settings > Display > Rotation > Auto (up / down)**）。
  - Web 設定画面（AP Mode QR / Web QR）、保存済み Wi-Fi 切替、サイドチャット切替、アバター切替、シリアルメモリ計測（`>msw.mem`）。

## 16 MiB Flash パーティション構成（`esp32/partitions_musestopwatch.csv`）

| パーティション | Offset | Size | 用途 |
|---|---:|---:|---|
| `ota_0` / `ota_1` | `0x020000` / `0x420000` | 4 MiB × 2 | デュアル OTA アプリスロット |
| `sano_model` | `0x830000` | 640 KiB | `sanoTTS-jp` 音声モデル（`voice-v4-int8.bin`） |
| `sano_dict` | `0x8D0000` | 960 KiB | OpenJTalk 辞書（`k1-dict-44000-2mb.bin`、`chibi`/`sano` 共用） |
| `chibi_model` | `0x9C0000` | 2.25 MiB | `chibi-tts` 蒸留専用モデル（`chibi-yamato-distill.bin`, `CHB1` 形式） |
| `msw_font` | `0xC00000` | 4 MiB | Noto Sans JP 16/20/24 px ビットマップ（`muse_font_cjk_noto_jp.bin`） |

※モデルバイナリの準備手順は [`sanotts/model/README.md`](sanotts/model/README.md) を参照してください。

## 取り込み・参考にしたリポジトリおよびクレジット

| プロジェクト | リポジトリ / URL | ライセンス | 用途・参考箇所 |
|---|---|---|---|
| **Muse Gadgets SDK** | https://github.com/meta/muse-gadget-sdk | Apache-2.0 | 本家ファームウェア・プロトコル・UI・ライブ音声通話基盤 |
| **museStopWatch** | https://github.com/haiatto/museStopWatch | Apache-2.0 | StopWatch 向けカスタマイズ基盤（日本語 UI・Web 設定・サイドチャット・`sanoTTS-jp` 統合） |
| **sanoTTS-jp** | https://github.com/ayutaz/sanoTTS-jp | MIT（コード）/ 独自モデル規約（`sanotts/upstream/LICENSE-MODEL.md`） | ローカル日本語 TTS（`sanoTTS-jp`）および組込み OpenJTalk / `naist-jdic` 軽量辞書フロントエンド（`sano_dict`） |
| **chibi-tts / chibi-runtime** | https://github.com/simulacra-inc/chibi-tts<br>https://github.com/simulacra-inc/chibi-runtime | Apache-2.0 (Copyright 2026 Sakasegawa) | `chibi-tts` モデル構造・音素/ピッチ仕様・ソースフィルタ合成アルゴリズム |
| **chibi-tts-esp32** | https://github.com/Corvelis/chibi-tts-esp32 | Apache-2.0 | ESP32-S3 向け C++17 W8A8/PIE SIMD 推論カーネル、5-bit 量子化、小型蒸留デコーダー・ピッチ補正構造、起動時 SIMD セルフテスト（`checkSimd`）、8 サンプル漸化式ボコーダ最適化 |
| **chibi-tts-ailog** | https://huggingface.co/AILogDev/chibi-tts-ailog | Apache-2.0 | 配布済み蒸留日本語話者モデル（`ailog-distill.bin`、差替対応） |
| **Noto CJK (Noto Sans JP)** | https://github.com/notofonts/noto-cjk | SIL OFL 1.1 | 日本語字幕・UI 用フォント（Noto Sans JP Medium 16 / 20 / 24 px） |
| **Bosch BMI270 SensorAPI** | https://github.com/boschsensortec/BMI270_SensorAPI<br>（`M5StopWatch-UserDemo` 経由） | BSD-3-Clause (Copyright 2023 Bosch Sensortec GmbH) | BMI270 IMU 初期化コンフィグ（`v2.86.1`、`msw_bmi270_config.c`、自動上下画面回転に使用） |

各コンポーネントの詳細は以下も参照してください。

- [`sanotts/chibi/NOTICE-chibi.txt`](sanotts/chibi/NOTICE-chibi.txt)
- [`sanotts/model/README.md`](sanotts/model/README.md)
- [`sanotts/upstream/NOTICE.md`](sanotts/upstream/NOTICE.md)
- [`../muse/fonts/README.md`](../muse/fonts/README.md)

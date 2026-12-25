# カスタム日本語ウェイクワード作成ガイド（ExecuTorch + ESP-NN）

Museストップウォッチ（ESP32-S3）上で動作する、ExecuTorch + ESP-NN デリゲート向けカスタムウェイクワード（例: **「ねぇ、ごま」** / 頭高型「ねぇ、ご↓ま」）の学習・量子化・`.pte` エクスポート・ファームウェア組み込み手順です。

## 1. モデル仕様（`muse_wakeword` の契約）

本家 `muse_wakeword` ランナー（[`ww_runner_espnn.cpp`](../../muse_wakeword/ww_runner_espnn.cpp) / [`ww_model.h`](../../muse_wakeword/ww_model.h)）は以下の固定契約でストリーミング推論を実行します。

- **フロントエンド**: `esphome/esp-micro-speech-features`（16 kHz モノラル、10 ms フレーム、40 ch、出力は `uint16 * 0.0390625`）
- **推論単位**: 30 ms ごとに最新 3 フレームを入力（`stride = 3`）
- **モデル構造**: Streaming MixedNet（Conv2d 5x1 stride 3 → MixConv 4 ブロック `[5]`, `[7,11]`, `[9,15]`, `[23]` → AvgPool 17x1 → Linear → Sigmoid、約 10,473 パラメータ、`.pte` 約 23 KB）
- **グラフ I/O（すべて `int8` / `zero_point = -128`）**:
  - 入力 7 本: `x [1,40,3,1]`, `h0 [1,40,2,1]`, `h1 [1,24,4,1]`, `h2 [1,32,10,1]`, `h3 [1,32,14,1]`, `h4 [1,32,22,1]`, `h5 [1,32,16,1]`
  - 出力 7 本: `prob [1,1]`（`scale ≈ 1/256`）および次ステップの `h0'..h5'`（入力と同一スケール）
- **デリゲート制約**: `EspNNBackend` 1 パーティション、CPU フォールバック op 数 `0`（`allow_cpu_fallback=False`）、`MemoryPlanningPass(alloc_graph_input=False, alloc_graph_output=False)` でグラフ入出力をランナー側バッファへゼロコピーバインド

## 2. Python 学習環境の準備（Windows / Linux 共通・CPU で完結）

モデルが 1 万パラメータと非常に小さいため、**学習自体は CPU で約 1〜2 分** で完了します（Windows ネイティブ動作可・WSL2 不要）。

```powershell
python -m venv wakeword-train\.venv
.\wakeword-train\.venv\Scripts\pip install --pre torch executorch torchao --index-url https://download.pytorch.org/whl/nightly/cpu
.\wakeword-train\.venv\Scripts\pip install pymicro-features soundfile scipy kokoro "misaki[ja]" unidic-lite pyworld sounddevice
```

- **`pymicro-features`**: ESP32 側の `esp-micro-speech-features` と完全一致する 40 ch 特徴量を抽出します。
- **`kokoro` + `misaki[ja]` + `unidic-lite`**（Apache-2.0 / MIT）: 商用利用可能なオープンライセンスで日本語 5 話者（話者ベクトルブレンド可）の合成音声を生成します。
- **`pyworld`**（MIT）: F0（ピッチ）輪郭を変換して日本語のアクセント型（頭高・平板など）を作り分けます。
- **`sounddevice`**（MIT）: PC マイクからの本人実録音（20〜30 件）に使用します。

## 3. データセット作成のコツ

### 3.1 合成データ（多話者・誤反応防止の土台）

Kokoro-82M の日本語 5 話者（`jf_alpha`, `jf_gongitsune`, `jf_nezumi`, `jf_tebukuro`, `jm_kumo`）の埋め込みをランダム補間し、話速 `0.85〜1.18` で 16 kHz モノラル WAV を生成します（目安: 合計 2,200 クリップ）。

- **正例 (`pos`)**: 1,000 件（train 850 / val 150）— 対象フレーズ（例: 「ねぇ、ごま」「ねえ、ごま」「ねぇごま」）
- **類似語負例 (`nearmiss`)**: 600 件（train 500 / val 100）— 前半だけ一致（「ねぇ、まだ？」「ねぇ、今何時？」）、後半だけ一致（「白ごま」「ごま油」）、音韻が近い語（「ねぇ、くま」「ねぇ、たま」「ねぇ、ママ」等）
- **一般発話負例 (`neg`)**: 600 件（train 500 / val 100）— 日常会話・ニュース・短い相槌など

### 3.2 日本語ピッチアクセントの調整（重要）

`misaki[ja]` は漢字・仮名から音素へ変換する際にアクセント核を落とすため、Kokoro の素出力は平板型（例: 「ご↑ま」）になりがちです。意図したアクセントが頭高型（例: 「ご↓ま」）の場合、素の合成音声だけで学習すると **実機で頭高に発音しても反応しない** 現象が起きます。

- `pyworld`（`dio` → `stonemask` → `cheaptrick` → `d4c` → `synthesize`）で後半の「ごま」区間の F0 を変換し、`F0(ご) / F0(ま)` 比を約 `1.7〜1.8` 倍に引き上げた頭高データ（`pos_atamadaka/`）を生成します。
- 学習時は **頭高 3〜4 倍＋元イントネーション 1 倍** で混合すると、狙ったアクセントに強く反応しつつイントネーションの揺らぎにも耐えられます。

### 3.3 本人実録音の追加（実機精度の決め手）

合成音声のみでは話者・マイク特性のドメインギャップが残るため、**ご本人の発話を 20〜30 回だけ録音** して混ぜると劇的に改善します。

- 16 kHz モノラルで「自然な声・早口/ゆっくり・少し離れて/小さめ・はっきり」を混ぜて 25 回録音（約 1 分）。
- 録音ファイルは前後無音をタイトにトリミング（余白 60 ms 程度）し、**ピーク正規化（0.85 付近）** を行ってからデータ拡張（速度 `0.90〜1.12`、簡易 RIR、ゲイン `0.15〜0.95`、SNR `4〜30 dB` のカラーノイズ、背景発話前置）をかけます。
  - ※Web カメラ内蔵マイク等は入力レベルが小さい（peak 0.13 等）ことが多く、正規化しないと拡張時に極小音量になります。
- 本人録音は train（約 80% × 80 拡張コピー）と val（約 20%）に分け、**部分一致負例（「ねぇ、」のみ切り出し）にも本人録音を 50% 混ぜる** ことで、本人の声だけで誤起動するのを防ぎます。

## 4. 学習・コールドスタート誤起動対策（重要）

学習時はバッチ学習可能な `CausalMixedNet` で学習し、同一重みを `StreamingMixedNet` にコピーして厳密な数値一致（誤差 `< 1e-5`）を確認します。

### コールドスタート無音暴発の防止

ESP32 上では **起動直後や会話終了後（`set_suppressed(false)`）にストリーム状態 `h0..h5` がゼロリセット** されます。1.5 秒の末尾ステップ（ステップ 49）だけで損失を計算すると、ゼロリセット直後の 0.1〜0.3 秒間にマイクの微小ノイズや DC オフセットが入った瞬間、スコアが `0.85〜0.98` まで跳ね上がって会話後の無音で暴発します。

対策として、学習時の `CausalMixedNet` で `AvgPool2d((17, 1), stride=(1, 1))` を使い **ステップ 0〜48 の全 49 ステップの logit を算出** し、すべての負例（無音・DC オフセット付きノイズ・カラーノイズ・類似語・一般発話）に対して：

```python
loss_neg_mean = F.binary_cross_entropy_with_logits(neg_all, zeros_all)
loss_neg_max  = F.binary_cross_entropy_with_logits(neg_all.max(dim=1).values, zeros_max)
loss = loss_final + 1.0 * loss_neg_mean + 1.5 * loss_neg_max
```

のように **全ステップ平均＋最悪ステップ（max）の両方を 0 へ押し下げる制約** を入れます。これによりコールドスタート無音・DC・ノイズのピーク確率が `0.000〜0.003` まで落ち、会話後の誤起動を完全に防げます。

## 5. PT2E INT8 量子化と `.pte` エクスポート

1. `torch.export.export(streaming, example_fp32)` → `prepare_pt2e(..., EspNNQuantizer(per_channel=True))`
2. 学習データの正例・類似語・負例ストリーム（約 40 本）を流してキャリブレーション
3. `convert_pt2e(prepared)` 後、グラフ境界の `quantize_per_tensor`（各 placeholder 直後）と `dequantize_per_tensor`（output 直前）を除去し、placeholder のメタ dtype を `torch.int8` に差し替える（このとき入力 `x` の `scale` を JSON に保存）
4. `torch.export.export(converted, example_int8)` → `to_espnn_edge(quantized, allow_cpu_fallback=False)`
5. `edge.to_executorch(ExecutorchBackendConfig(memory_planning_pass=MemoryPlanningPass(alloc_graph_input=False, alloc_graph_output=False)))` で `.pte` を出力
6. ローワリングレポートが `partitions: 1, rejected_partitions: 0, cpu_ops: []` であることを確認

## 6. ファームウェアへの組み込み

1. 生成した `.pte` を `esp32/components/muse_wakeword/models/<name>.pte` へ配置
2. [`esp32/components/muse_wakeword/CMakeLists.txt`](../../muse_wakeword/CMakeLists.txt) と `.S.in` で `hey_muse.pte` とカスタム `.pte` を両方 16-byte align で Flash へ埋め込む（1 モデル約 22.4 KB、実行時 RAM 追加ゼロ）
3. [`esp32/components/muse_wakeword/ww_model.h`](../../muse_wakeword/ww_model.h) にエクスポート時の `input_qparams[0].scale`（例: `WW_MODEL_NEE_GOMA_INPUT_SCALE`）を記録（モデル再エクスポートごとに必ず同期）
4. [`esp32/components/muse_wakeword/ww_runner_espnn.cpp`](../../muse_wakeword/ww_runner_espnn.cpp) で `model_id` ごとの `.pte`・入力スケール・感度別カットオフ（`nee_goma.pte` は `0.85` / `0.72` / `0.55`）を選択し、`ww_frontend_set_input_scale()` で適用
5. [`esp32/components/muse/muse_wakeword_glue.c`](../../muse/muse_wakeword_glue.c) と [`ui/msw_wake_ui.inc`](../ui/msw_wake_ui.inc) により、**設定 > ウェイクワード > フレーズ**（またはシリアル `>wake.goma` / `>wake.muse`）から再起動なしでランナーを切り替え可能（選択は NVS `ww_model` へ保存）

## 7. 実機確認コマンド

シリアルコンソールで以下を確認します。

- `>wake`: `runner: "executorch"`, `model: "nee_goma"` / `"hey_muse"`, `listening: true`, `drops: 0`、無音で `wakes` が増えないこと
- `>wake.goma` / `>wake.muse`: 実行時のモデル切替（再起動なしでランナー再生成）
- `>msw.mem`: 内部 RAM・PSRAM 残量（ローカル TTS 併用時は `psram` に十分な余白があること）
- 推論負荷ログ: `ww: 500 inferences: avg ~1.2 ms`（30 ms 周期に対して約 4% の CPU 負荷）

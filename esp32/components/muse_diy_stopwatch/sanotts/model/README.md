# TTS models and LexiBit-Yomi frontend data (not in git)

On `exp/lexibit-yomi`, the firmware flashes two binary files from this folder
into their own partitions (see `../CMakeLists.txt` and
`esp32/partitions_musestopwatch.csv`):

1. **`lexibit-fast-msw.bin`** (1,769,472 bytes) → `lexibit_data` (`0x830000`, 1,728 KiB)
2. **`chibi-yamato-distill.bin`** (2,210,368 bytes) → `chibi_model` (`0x9E0000`, 2,176 KiB)

Dual-OTA (`ota_0` / `ota_1`, 4 MiB each) and `msw_font` (`0xC00000`, 4 MiB) are
preserved unchanged. Both `lexibit_data` and `chibi_model` are listed in
`MUSE_KEEP_PARTITIONS` (`muse_owner_keys.h`).

## 1. LexiBit-Yomi Fast container (`lexibit-fast-msw.bin`)

`lexibit-fast-msw.bin` (`LXB1` flash-mmap container) packs:
- Pre-factored, row-aligned Q4/Q8 weights from `lexibit-yomi-fast.lbq` (`LBQ9`, 653.9 KiB)
- Static flash-mmap tables (`vocab`, `slash`, `reading.bin`, 257.8 KiB)
- Compressed LOUDS flash-mmap lexicon (**63,948 surfaces / 83,850 records**, 816.2 KiB)

Download `lexibit-yomi-fast.lbq` and `dictionary.lyx` from
https://huggingface.co/sizumita/lexibit-yomi (CC BY-SA 4.0) and the static
tables (`runtime/data/{vocab.xz,slash.xz,reading.bin}`) from
https://github.com/sizumita/lexibit-yomi (Apache-2.0), then run:

```sh
python ../lexibit/pack_lexibit_msw.py \
  --dict /path/to/dictionary.lyx \
  --model /path/to/lexibit-yomi-fast.lbq \
  --runtime-data /path/to/lexibit-yomi/runtime/data \
  -o lexibit-fast-msw.bin
```

English words outside the core lexicon are covered by the Apache-2.0
`../en_words/` front-coded dictionary (8,932 entries, 75.2 KiB in `.rodata`,
derived from `simulacra-inc/chibi-yomi` `words.tsv`). See
`../lexibit/NOTICE-lexibit.txt` and `../en_words/NOTICE-en-words.txt` for full
attribution and licenses.

## 2. chibi-tts distilled model (`chibi-yamato-distill.bin` / `chibi-ailog-distill.bin`)

The default flashed voice is **yamato** (distilled locally from official
`simulacra-inc/chibi-tts` speaker slot 0 via `Corvelis/chibi-tts-esp32/training`):

```sh
python ../chibi/pack_chibi_distill.py \
  --safetensors /path/to/chibi-tts/model.safetensors \
  --decoder /path/to/yamato/student.bin \
  --out chibi-yamato-distill.bin \
  --voice yamato --speaker 0 --phase-depth 1.2
```

Alternatively, the pre-distilled **ailog** voice from AILogDev/chibi-tts-ailog
(Apache-2.0, https://huggingface.co/AILogDev/chibi-tts-ailog revision
`c40de7f23ed963e0195401d69d13c51a4cd90839`) can be packed without local
distillation:

```sh
python ../chibi/pack_chibi_distill.py \
  --safetensors /path/to/ailog/model.safetensors \
  --decoder /path/to/ailog-distill.bin \
  --out chibi-ailog-distill.bin \
  --voice ailog --speaker 1 --phase-depth 0.85
```

Because all `chibi-tts-small` voices share the exact same layout offsets and
`phase_depth` is stored in the `CHB1` header, voices can be swapped at any time
by flashing only the `chibi_model` partition (`0x9E0000`).

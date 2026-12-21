# TTS models and dictionary (not in git)

The firmware flashes three binary files from this folder into their own
partitions (see `../CMakeLists.txt` and `esp32/partitions_musestopwatch.csv`):

1. **`voice-v4-int8.bin`** (654,032 bytes) → `sano_model` (`0x830000`, 640 KiB)
2. **`k1-dict-44000-2mb.bin`** (977,456 bytes) → `sano_dict` (`0x8D0000`, 960 KiB, shared by both `chibi-tts` and `sanoTTS-jp`)
3. **`chibi-yamato-distill.bin`** (2,210,368 bytes) → `chibi_model` (`0x9C0000`, 2.25 MiB, default TTS engine)

## 1. sanoTTS-jp model and OpenJTalk dictionary

Both `voice-v4-int8.bin` and `k1-dict-44000-2mb.bin` come from the official
sanoTTS-jp v1.2.0 release:
https://github.com/ayutaz/sanoTTS-jp/releases/tag/v1.2.0

The model is not under the MIT license (see `../upstream/LICENSE-MODEL.md`),
so this repository does not carry the files. Download them from the release
and place them here before building. The NOTICE files here give the dictionary
and Open JTalk notices.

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
by flashing only the `chibi_model` partition (`0x9C0000`).

# piper-engine

Готовый движок синтеза речи [Piper](https://github.com/OHF-Voice/piper1-gpl) для Linux, Android
и Windows — без Python, pip и прав root. Это `libpiper` (C++-библиотека piper1-gpl со встроенным
espeak-ng), [ONNX Runtime](https://github.com/microsoft/onnxruntime) и консольная программа
`piper_cli` с теми же ключами, что у Python-CLI piper1-gpl.

- `piper_cli` — текст → WAV (16 бит, моно, частота голоса): фонемизация, синтез, паузы между
  предложениями;
- `libpiper` — библиотека piper1-gpl 1.9.3 (C API `piper.h`) с исправлениями из `src/patches/`: свежий espeak-ng,
  длинные предложения по частям, понятные ошибки вместо аварийного завершения;
- `libonnxruntime` / `onnxruntime.dll` — официальные сборки ONNX Runtime 1.22.0.

Голоса — обычные голоса Piper (`<голос>.onnx` + `<голос>.onnx.json`), например из
[rhasspy/piper-voices](https://huggingface.co/rhasspy/piper-voices).

## Содержимое

```
bin/<платформа>/*.gz       готовые файлы, сжатые gzip (таблица ниже)
share/espeak-ng-data/      данные espeak-ng — общие для всех платформ
SHA256SUMS                 sha256 всех файлов bin/ (в виде .gz) и share/
src/
  piper_cli.cpp            консольная программа
  build.sh                 сборка одной платформы
  build_all.sh             сборка всех платформ, обновление bin/, share/, SHA256SUMS
  libpiper-cross.patch     кросс-тулчейн для espeak-ng и open_jtalk, число потоков в `piper_create_options`
  patches/                 исправления из ещё не принятых PR piper1-gpl (505, 517, 518)
licenses/                  лицензии ONNX Runtime, espeak-ng, open_jtalk
LICENSE                    GPL-3.0
```

Файлы в `bin/` сжаты, потому что ONNX Runtime больше 20 МБ, а jsDelivr такие файлы не отдаёт.
Сжатие воспроизводимо (`gzip -9 -n`).

## Платформы

| Каталог `bin/` | Система | Файлы |
|---|---|---|
| `x86_64` | Linux x86-64, glibc 2.27+ (Debian 10+, Ubuntu 18.04+) | `piper_cli`, `libpiper.so`, `libonnxruntime.so.1` |
| `aarch64` | Linux ARM64, glibc 2.27+ (Raspberry Pi OS 64-bit, Armbian…) | `piper_cli`, `libpiper.so`, `libonnxruntime.so.1` |
| `android-aarch64` | Android 7+ ARM64 | `piper_cli`, `libpiper.so`, `libonnxruntime.so` |
| `android-armv7l` | Android 7+ ARM 32-bit | `piper_cli`, `libpiper.so`, `libonnxruntime.so` |
| `android-x86_64` | Android 7+ x86-64 (эмуляторы, Chromebook) | `piper_cli`, `libpiper.so`, `libonnxruntime.so` |
| `windows-x86_64` | Windows 10+ 64-bit (в 7/8.1 — с VC++ Redistributable 2015+) | `piper_cli.exe`, `libpiper.dll`, `onnxruntime.dll` |

Linux-сборки нужны glibc 2.27+, `libstdc++` и `libgcc_s` — их требует ONNX Runtime. musl (Alpine)
не поддерживается: для неё нет сборки ONNX Runtime. Android-сборки — обычные PIE-программы на
системных `libc/libm/libdl/liblog`, C++-библиотека встроена, страницы по 16 КБ; работают в Termux
и в других приложениях, где можно запускать программы. Windows-сборка — KERNEL32 + UCRT.

Linux ARM 32-bit (armv7l) и x86 нет: для них нет официальных сборок ONNX Runtime.

## Установка

Все файлы платформы распаковываются в один каталог, рядом — `espeak-ng-data`:

```sh
git clone --depth 1 https://github.com/artt652/piper-engine
mkdir -p piper
for f in piper-engine/bin/x86_64/*.gz; do gzip -dc "$f" > "piper/$(basename "$f" .gz)"; done
chmod +x piper/piper_cli
cp -r piper-engine/share/espeak-ng-data piper/
```

Отдельные файлы можно брать по ссылкам
`https://raw.githubusercontent.com/artt652/piper-engine/<коммит>/<путь>` или
`https://cdn.jsdelivr.net/gh/artt652/piper-engine@<коммит>/<путь>` и сверять с `SHA256SUMS`.

Программа находит библиотеки рядом с собой (`RUNPATH $ORIGIN`, на Windows — каталог программы),
а данные espeak-ng — в `$ESPEAK_DATA_PATH`, затем в `espeak-ng-data` или
`../share/espeak-ng-data` рядом с программой; явно — ключом `--espeak-data`.

## Запуск

```sh
echo 'Привет! Это Piper.' | ./piper_cli -m ru_RU-irina-medium.onnx -f out.wav
./piper_cli -m ru_RU-irina-medium.onnx --length-scale 0.95 --sentence-silence 0.15 -f out.wav -- Текст фразы
```

| Ключ | Что |
|---|---|
| `-m`, `--model` | путь к `.onnx` (или имя голоса, ищется в `--data-dir`) |
| `-c`, `--config` | путь к `.onnx.json` (по умолчанию `<модель>.json`) |
| `-f`, `--output-file` | WAV-файл; без ключа или `-` — в stdout |
| `-s`, `--speaker` | номер диктора (многодикторные голоса) |
| `--length-scale` | темп: < 1 быстрее, > 1 медленнее |
| `--noise-scale`, `--noise-w-scale` (`--noise-w`) | шум генератора и длительностей |
| `--sentence-silence` | пауза между предложениями, секунды |
| `--threads` | потоков процессора, 1–64; по умолчанию (0) — сколько ядер доступно процессу, но не больше 4 |
| `--data-dir` | каталог голосов для имени без пути (по умолчанию `$PIPER_VOICE_PATH`) |
| `--espeak-data` | каталог данных espeak-ng |
| `--version` | версии `piper_cli` и `libpiper` |

Текст — из stdin или после `--`. Имена ключей можно писать и через `_` (`--length_scale`), и в
виде `--ключ=значение`. WAV сначала пишется в `<файл>.part` и только потом переименовывается.
Потоков больше, чем ядер, ставить не стоит: синтез от этого замедляется.
Код возврата 0 — успех, 1 — ошибка синтеза, 2 — ошибка в ключах.

## Сборка

```sh
git clone https://github.com/OHF-Voice/piper1-gpl && git -C piper1-gpl checkout 30dbae43de808be99772ec9b5563dde1b3cec483
pip install ziglang==0.17.1
ANDROID_NDK=/path/to/android-ndk-r28c src/build_all.sh piper1-gpl
```

Нужны cmake 3.26+, git, curl, unzip, patchelf, llvm-strip. Linux и Windows собираются zig
(`x86_64-linux-gnu.2.27`, `aarch64-linux-gnu.2.27`, `x86_64-windows-gnu`), Android — NDK r28c
(API 24, `c++_static`). ONNX Runtime скачивается и сверяется по sha256 (`src/build.sh`):
`onnxruntime-linux-x64`, `-linux-aarch64`, `-win-x64` 1.22.0 с GitHub,
`onnxruntime-android` 1.22.0 с Maven Central. espeak-ng (коммит `10da8e28`) и open_jtalk
(коммит `4a1ef708`) скачивает сборка piper1-gpl. Данные espeak-ng собираются на машине сборки
(цель `data`) и одинаковы для всех платформ.

Сборка воспроизводима: из тех же исходников тем же инструментом получаются побайтно те же файлы.
Каталог сборки фиксирован (`/tmp/piper-engine-build`), потому что espeak-ng записывает путь
установки в библиотеку.

## Лицензии

- piper1-gpl, espeak-ng, `piper_cli` — GPL-3.0 (`LICENSE`, `licenses/espeak-ng-COPYING`);
- open_jtalk (японская фонемизация внутри `libpiper`) — Modified BSD (`licenses/open_jtalk-COPYING`);
- ONNX Runtime — MIT (`licenses/onnxruntime-LICENSE`, `licenses/onnxruntime-ThirdPartyNotices.txt`).

Лицензии голосов — у самих голосов (`MODEL_CARD` в rhasspy/piper-voices).

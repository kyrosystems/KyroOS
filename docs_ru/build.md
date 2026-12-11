# Сборка live-образа

Команды выполняются из корня проекта в Linux. Нужны GNU Make, GCC, GNU binutils для x86-64, NASM, xorriso, Python 3 и QEMU для x86-64 с SDL. По умолчанию ядро собирает `x86_64-linux-gnu-gcc`. На машине x86-64 с обычным GCC передай `TOOLCHAIN_PREFIX=`. Приложения собирает системный GCC.

Для сборки Bash, Mesa и текстовых утилит нужны GCC и G++ для x86-64, pkg-config, patch, tar, bzip2, gzip и xz. При первой сборке загружаются исходники фиксированных версий с проверкой хешей. Для автономной сборки скопируй заполненный кэш исходников на машину сборки и укажи этот каталог в `KYRO_DISTFILES`. По умолчанию используется `~/.cache/kyroos/distfiles`. Состав кэша указан в рецептах [Bash](../ports/bash/README.md), [Mesa](../ports/mesa/README.md) и [текстовых утилит](../ports/textutils/README.md).

```sh
python3 tools/kpm_repo.py
python3 tests/test_abi.py
make -j4 all
make run
```

Ядро попадёт в `build/kernel/kyroos.elf`, программы в `build/isodir/bin`. Сборка обходит Makefile в `modules/*` и добавляет [каталог манифестов](kpm.md). Если файла нет в гостевой ОС, проверь `build/isodir/boot/limine/limine.conf`. В корень в памяти попадают только перечисленные модули.

`make all` увеличивает номер сборки в [version.h](../src/include/version.h) и записывает `etc/os-version`. Команда `make KEEP_BUILD=1 all` перезаписывает образ с текущим номером. Сначала останови ВМ, использующую этот образ. `make run` сразу запускает готовый ISO с E1000, SDL и выводом в последовательный порт. Для проверки без окна см. [тесты](testing.md).

Для [ускорения графики](graphics.md) используй `make run-gpu`. Команда `make run` автоматически собирает рендерер хоста и при его недоступности переходит на CPU. Для полностью программного рендеринга выбери `make run-cpu`.

Команда сборки из заполненного кэша

```sh
KYRO_BASH_OFFLINE=1 MESA_PREPARE_FLAGS=--offline TEXTUTILS_FLAGS=--offline make -j4 KEEP_BUILD=1 all
```

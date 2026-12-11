# От чистого репозитория до первой программы

## 1. Подготовь Linux

Используй систему x86-64 с GNU Make, GCC, GNU ld, NASM, Python 3, xorriso и QEMU x86-64 с SDL. Команды установки пакетов зависят от дистрибутива. Проверь `command -v make gcc ld nasm python3 xorriso qemu-system-x86_64`. Для сборки ядра по умолчанию вызывается `x86_64-linux-gnu-gcc`. Если доступен только обычный GCC для x86-64, добавь `TOOLCHAIN_PREFIX=` к команде сборки.

Для сборки Bash, Mesa и текстовых утилит нужны GCC и G++ для x86-64, pkg-config, patch, tar, bzip2, gzip и xz. При первой сборке загружаются исходники фиксированных версий с проверкой хешей. Для автономной сборки скопируй заполненный кэш исходников на машину сборки и укажи этот каталог в `KYRO_DISTFILES`. По умолчанию используется `~/.cache/kyroos/distfiles`. Состав кэша указан в рецептах [Bash](../ports/bash/README.md), [Mesa](../ports/mesa/README.md) и [текстовых утилит](../ports/textutils/README.md).

```sh
git clone --branch dev https://github.com/kyrosystems/KyroOS.git
cd KyroOS
python3 tests/test_abi.py
python3 tools/kpm_repo.py
make -j4 all
make run
```

При наличии рабочей копии пропусти clone и перейди в неё. Перед обновлением выполни `git status -sb`. При локальных изменениях сохрани их отдельно. Сборка меняет номер в `src/include/version.h` и записывает `etc/os-version`. В корне появится файл `KyroOS-ВЕРСИЯ-СБОРКА.iso`. Команда `make run` использует этот файл и не запускает сборку.

Для запуска готового ISO на хосте без SDL используй `python3 tests/console_smoke.py --user user --iso ИМЯ.iso`. Тест сам загружает гостевую систему, нажимает клавиши, делает снимки и завершает свою ВМ. Для интерактивного запуска используй `make run`. По умолчанию этот вариант не подключает жёсткий диск.

## 2. Проверь вход

В терминале хоста появится последовательный журнал. Найди `SELFTEST_SUMMARY: 11/11` и `kyroos login:`. В окне гостевой системы введи `user` и нажми Enter. У тестовых live-аккаунтов нет пароля. Пользователь `root` нужен для установки пакетов и модулей. Для образа, установленного на диск, см. [состав учётных записей](installer.md).

```sh
whoami
pwd
uname
ls /bin
posixcheck
bash /etc/shellcheck.sh demo
bash /etc/flowcheck.sh
ip6 show 1
gpuinfo
gears --gallium --check-gl
gears --check
gears
```

Ожидай `POSIXCHECK: PASS`, сообщения `SCRIPT`, `FLOW-CHECK-OK`, затем проверку проекции Mesa GLU. При запуске `gears` должны вращаться три шестерни. Нажми Q, выполни `vkcube` и проверь переключение заливки клавишей Space. Вернись в консоль клавишей Esc. Если кадры не меняются, сверь [снимки и журнал](graphics_guide.md).

## 3. Проверь файлы и ввод

Пример рассчитан на свежий live-образ. Перед повтором выбери свободное имя каталога. Оператор `>` перезаписывает целевой файл.

```sh
mkdir /tmp/first
cd /tmp/first
echo "hello KyroOS" > message
echo "line two" >> message
cat message
cp message copy
mv copy renamed
ls
test -s renamed && echo ok
```

В каталоге должны остаться `message` и `renamed`. Файл `renamed` должен содержать две строки. В интерактивной оболочке Ctrl+A и Ctrl+E переводят курсор к краям строки, Ctrl+U очищает ввод, Ctrl+K стирает хвост строки. Ctrl+B и затем C создаёт вкладку, N и P переключают вкладки. Те же действия доступны через `win new`, `win next` и `win prev`.

## 4. Выбери следующий шаг

- Без внешней сети попробуй [локальный пакет](kpm.md). Вход под root обязателен только для изменений.
- Для установки из GitHub открой [руководство по stable](registry.md).
- Для запуска своей программы открой [примеры на четырёх языках](languages.md).
- Для эксперимента с HDD сначала прочитай [проверку установщика](installer.md). Подключай только пустой виртуальный диск.

До завершения работы сохрани важные результаты вне ВМ. `poweroff` завершает гостевую систему. Обычный корень в ОЗУ не сохраняется. Снимки тестов остаются на хосте в `build/test/console`.

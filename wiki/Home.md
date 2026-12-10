# KyroOS Carbon · Documentation

[Русский справочник](../docs_ru/README.md) · [English handbook](../docs_en/README.md) · [Исходники и сборка](../README.md) · [KPM stable](https://github.com/kyrosystems/kpm-stable)

KyroOS — экспериментальная x86-64 ОС с ядром на C, загрузчиком Limine и текстовым входом. Документация описывает ветку **dev**, сборку 1856. Для первого опыта выбери QEMU без физических дисков. Содержимое live-корня хранится в ОЗУ. Для сохранения файлов и пакетов между запусками установи KyroFS v3 на отдельный виртуальный IDE-диск.

## С чего начать

| Задача | Руководства |
|---|---|
| Первый запуск | [Пошаговая инструкция](../docs_ru/first_session.md) · [Сборка](../docs_ru/build.md) · [Установка в ВМ](../docs_ru/installer.md) |
| Консоль и программы | [Скрипты](../docs_ru/shell.md) · [Файловая система](../docs_ru/filesystem.md) · [Сеть](../docs_ru/networking.md) |
| Управление пакетами | [Команды KPM](../docs_ru/kpm.md) · [Публикация в stable](../docs_ru/registry.md) · [Безопасность TLS](../docs_ru/tls_https_status.md) |
| Разработка приложений | [Первая команда](../docs_ru/writing_applications.md) · [Портирование](../docs_ru/porting_applications.md) · [C, C++, Rust, NASM](../docs_ru/languages.md) |
| Разработка платформы | [Компиляторы и JDK](../docs_ru/toolchains.md) · [Загрузка модулей](../docs_ru/lkm.md) · [Внутреннее устройство ядра](../docs_ru/kernel.md) |
| Графика | [KyroVK, GL и Mesa GLU](../docs_ru/graphics.md) · [Графические приложения](../docs_ru/graphics_applications.md) · [Ошибки вывода](../docs_ru/graphics_guide.md) |
| Поиск проблемы | [Диагностика по симптомам](../docs_ru/troubleshooting.md) · [Тесты](../docs_ru/testing.md) · [Паника ядра](../docs_ru/kernel_panics.md) |
| Состояние системы | [Ограничения](../docs_ru/limitations.md) · [POSIX](../abi/posix_matrix.md) · [ABI](../abi/syscalls.md) · [План развития](../TODO.md) |

## English quick links

The handbook follows the **dev** branch, build 1856. Start with a disposable x86-64 VM. The live root is volatile. A fresh KyroFS v3 installation on a virtual IDE disk preserves files and packages.

- [First session](../docs_en/first_session.md), [building the ISO](../docs_en/build.md) and [disk installation](../docs_en/installer.md)
- [Shell](../docs_en/shell.md), [files](../docs_en/filesystem.md), [IPv4 and link-local IPv6](../docs_en/networking.md) and [TLS trust](../docs_en/tls_https_status.md)
- [KPM commands](../docs_en/kpm.md) and [stable registry publishing](../docs_en/registry.md)
- [Application ports](../docs_en/porting_applications.md), [language examples](../docs_en/languages.md) and [toolchains](../docs_en/toolchains.md)
- [KyroVK presentation](../docs_en/graphics.md), [graphics clients](../docs_en/graphics_applications.md) and [native kernel modules](../docs_en/lkm.md)
- [Tests](../docs_en/testing.md), [troubleshooting](../docs_en/troubleshooting.md), [security](../docs_en/security.md) and [known limits](../docs_en/limitations.md)

## Проверено в QEMU · Tested in QEMU

В сборках 1854–1856 проверены установка и холодная загрузка через BIOS и UEFI, восстановление KyroFS, 10 самопроверок ядра и 97 проверок posixcheck под root. Под обычным пользователем выполняется ещё одна проверка доступа. В реестре ABI 101 номер. Число номеров не измеряет соответствие POSIX.

Добавлены функции оболочки, восемь вызовов `*at`, проверка сервера TLS с корнями ISRG X1/X2 и замена сетевого каталога KPM одной операцией. В изолированной сети проверены IPv6 link-local, ICMPv6 и UDP на E1000 и VirtIO Net. Ограничения описаны в [плане](../TODO.md).

Builds 1854–1856 passed BIOS and UEFI disk boots, checkpoint recovery and 10 kernel checks. The POSIX regression program runs 97 checks as root and one additional access check as an ordinary user. New features include eight directory-relative calls, shell functions, authenticated TLS with ISRG X1/X2, atomic KPM catalog replacement and IPv6 link-local UDP on E1000 and VirtIO Net. See [current limits](../docs_en/limitations.md).

![KyroOS gears, QEMU 1280×800](../docs_assets/gears.png)

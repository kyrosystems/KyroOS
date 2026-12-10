# KyroOS Carbon · Documentation

[Русский справочник](../docs_ru/README.md) · [English handbook](../docs_en/README.md) · [Исходники и сборка](../README.md) · [KPM stable](https://github.com/kyrosystems/kpm-stable)

KyroOS — экспериментальная x86-64 ОС с ядром на C, загрузчиком Limine и текстовым входом. Документация описывает ветку **dev**, сборку 1853. Для первого опыта выбери QEMU без физических дисков. Содержимое live-корня хранится в ОЗУ. Для сохранения файлов и пакетов между запусками установи KyroFS v3 на отдельный виртуальный IDE-диск.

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

The handbook follows the **dev** branch, build 1853. Start with a disposable x86-64 VM. The live root is volatile. A fresh KyroFS v3 installation on a virtual IDE disk preserves files and packages.

- [First session](../docs_en/first_session.md), [building the ISO](../docs_en/build.md) and [disk installation](../docs_en/installer.md)
- [Shell](../docs_en/shell.md), [files](../docs_en/filesystem.md), [IPv4 and local IPv6](../docs_en/networking.md) and [TLS trust](../docs_en/tls_https_status.md)
- [KPM commands](../docs_en/kpm.md) and [stable registry publishing](../docs_en/registry.md)
- [Application ports](../docs_en/porting_applications.md), [language examples](../docs_en/languages.md) and [toolchains](../docs_en/toolchains.md)
- [KyroVK presentation](../docs_en/graphics.md), [graphics clients](../docs_en/graphics_applications.md) and [native kernel modules](../docs_en/lkm.md)
- [Tests](../docs_en/testing.md), [troubleshooting](../docs_en/troubleshooting.md), [security](../docs_en/security.md) and [known limits](../docs_en/limitations.md)

## Проверено в QEMU · Tested in QEMU

Сборка 1853 прошла загрузку с диска через BIOS и UEFI, 10 самопроверок ядра и 88 проверок posixcheck. Проверены восстановление KyroFS после повреждения последней копии, установка из kpm-stable до первого обновления, локальный UDP по IPv6 и шесть приложений через Vulkan хоста. Полная совместимость POSIX, GNU Bash, внешний IPv6, нативные драйверы GPU и проверка сертификатов TLS остаются в [плане](../TODO.md).

Build 1853 passed BIOS and UEFI disk boots, 10 kernel checks and 88 posixcheck assertions. Other tests cover checkpoint recovery, the preinstalled registry, local IPv6 UDP and six applications on host Vulkan. See [current limits](../docs_en/limitations.md) before using the system.

![KyroOS gears, QEMU 1280×800](../docs_assets/gears.png)

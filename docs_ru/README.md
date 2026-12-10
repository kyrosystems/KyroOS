# Руководство по KyroOS Carbon

[English](../docs_en/README.md) · [Проект](../README.md) · [Справочник ABI](../abi/syscalls.md) · [Матрица POSIX](../abi/posix_matrix.md)

Для первого запуска собери ISO через `make all`, открой его через `make run` и войди как `user`. Пароль live-образа пустой. Проверь `posixcheck`, затем `gears`. Для выхода из графики нажми Q или Esc. Для пакетов и модулей нужен `root`. После перезагрузки изменения в ОЗУ пропадут.

## Первые шаги

- [Первый сеанс от сборки до запуска команд](first_session.md)
- [KyroOS: Техническая спецификация](overview.md)
- [Сборка live-образа](build.md)
- [Сборка для разработки](build_and_run_dev.md)
- [Воспроизведение проверок](testing.md)
- [Установка на диск](installer.md)

## Работа в системе

- [Публикация и установка из kpm-stable](registry.md)
- [Оболочка и скрипты](shell.md)
- [Каталог манифестов KPM](kpm.md)
- [Файловая система live-образа](filesystem.md)
- [IPv4 в QEMU](networking.md)
- [Ограничения HTTPS](tls_https_status.md)
- [Графика и gears](graphics.md)

## Программы и драйверы

- [Языки с примерами](languages.md)
- [Портирование компиляторов, Git и JDK](toolchains.md)
- [Добавление команды](writing_applications.md)
- [Портирование приложений на KyroOS](porting_applications.md)
- [Пользовательские процессы](userspace.md)
- [Системные вызовы](syscalls.md)
- [Каналы и готовность дескрипторов](ipc.md)
- [Драйверная модель](drivers.md)
- [Сборка и подключение модуля](lkm.md)
- [Графическое приложение](graphics_applications.md)
- [Диагностика программного рендеринга](graphics_guide.md)

## Устройство ядра

- [Загрузка системы](boot.md)
- [Ядро (Kernel)](kernel.md)
- [Управление памятью](memory.md)
- [Прерывания и исключения](interrupts.md)

## Диагностика и планы

- [Диагностика по симптомам](troubleshooting.md)
- [Задачи развития](../TODO.md)
- [Отладка и логирование](debug.md)
- [Kernel Panic](kernel_panics.md)
- [Границы безопасности](security.md)
- [Текущие ограничения](limitations.md)
- [Дальнейшая разработка](future_plans.md)
- [Проверка загрузки и рабочего стола](desktop_boot_validation.md)
- [VMware: triple fault до входа в ядро](vmware_triple_fault.md)

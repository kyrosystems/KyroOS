# Воспроизведение проверок

```sh
python3 tests/test_abi.py
python3 tests/test_kpm_repo.py
python3 tests/run_qemu_tests.py
python3 tests/console_smoke.py --user user
python3 tests/console_smoke.py --network
```

Тест ABI заново создаёт заголовок и справочник, проверяет закреплённые номера и расхождения. Загрузочный тест требует успешного `SELFTEST_SUMMARY`. Тесты QEMU по умолчанию выбирают последний изменённый ISO. Для конкретного файла передай `--iso файл.iso`.

Консольный тест входит через QMP, запускает `posixcheck`, проверяет аргументы скрипта и KPM, сравнивает два кадра `gears` и выходит из приложения. Под root он загружает и выгружает два модуля, под user проверяет отказ в установке. С `--network` локальный HTTP-сервер слушает 127.0.0.1. Гость обращается к нему через 10.0.2.2 в пользовательской сети QEMU. Внешний сервер не нужен.

Результаты находятся в `build/test/console/std/serial.log`, `gears0.ppm` и `gears1.ppm`. У вариантов есть суффиксы `-user` и `-uefi`. Флаг `--trace` включает трассировку исключений. Старый `desktop_smoke.py` рассчитан на отдельную конфигурацию рабочего стола.

В сетевом режиме тест проверяет отказ при повторном ID до публикации каталога, импорт двух записей и блокировку повреждённой программы. При сравнении снимков исключены верхние 48 строк со счётчиком времени.

## Как выбрать тест

| Команда на хосте | Что делает | Что проверять при ошибке |
|---|---|---|
| `python3 tests/console_smoke.py --ports` | Собирает C, C++, Rust, NASM, устанавливает и запускает в госте | Компиляторы хоста, наличие NASM, маркеры PORT в serial.log |
| `python3 tests/console_smoke.py --installer` | Создаёт временный диск, ставит ОС и запускает без ISO | Сначала журнал install, затем cold |
| `python3 tests/console_smoke.py --bench` | Выполняет 24 кадра gears | Разрешение, номер ISO и fps_x100 |
| `python3 tests/test_tls.py` | Проверяет обмен с OpenSSL и недопустимые записи | Python с ssl и cryptography, компилятор C |
| `python3 tests/console_smoke.py --stable` | Скачивает индекс и пример с публичного GitHub | DHCP, DNS, хеш индекса и хеш файла |

Обычный прогон проверяет проекцию Mesa GLU и сравнивает пары кадров gears и vkcube без области счётчика. Не запускай тесты, записывающие в одну и ту же папку, одновременно. Используй `--iso` для воспроизводимости. При сбое приложи версию ОС, параметры запуска и последние события перед первым исключением. Перед публикацией журнала удали секреты.

## Проверки сборки 1853

| Команда | Ожидаемый результат |
|---|---|
| `python3 tests/console_smoke.py --persistence --kvm` | Одноразовая установка, три старта с диска, отказ заблокированному пользователю и старому паролю, вход с новым паролем и восстановление предыдущей копии KyroFS |
| `python3 tests/console_smoke.py --no-rng --kvm` | Без VirtIO-RNG и RDRAND TLS завершается до отправки ключей |
| `python3 tests/test_dns.py` | Отбрасываются поддельные и усечённые ответы DNS |
| `python3 tests/test_inet.py` | Сравнение IPv4 и IPv6 с реализацией Python |
| `python3 tests/test_lkm.py --kvm` | Неверный ABI, ошибка инициализации и запрет выгрузки занятого модуля |
| `python3 tests/test_gunzip.py` | Проверка заголовков, распаковки и повреждённых потоков gzip |
| `python3 tests/console_smoke.py --network --gpu --kvm` | HTTP на хосте, зависимости KPM, откат, gunzip и шесть ускоренных приложений |

Для программной эмуляции убери `--kvm`. Для проверки графики через `--gpu` нужен [совместимый Vulkan хоста](graphics.md). Тест `--stable` обращается к GitHub, устанавливает пакет до первого обновления и проверяет обновление каталога.

## Дополнительные проверки

| Команда | Что проверяет |
|---|---|
| `python3 tests/test_utc.py` | 4104 даты UTC, переполнение, 2038 год и даты до эпохи Unix |
| `python3 tests/console_smoke.py --tls-clock --kvm` | Подключение к GitHub с часами гостя до начала действия сертификатов |
| `python3 tests/test_ipv6.py` | E1000, поиск соседей, конфликт адресов, 320 эхо-запросов и UDP |
| `python3 tests/test_ipv6.py --nic virtio` | Тот же сценарий на VirtIO Net с повторным использованием дескрипторов |
| `python3 tests/test_installer_preflight.py --kvm` | Временные диски, четыре отказа без изменения данных, псевдонимы FAT и вход с выбранным именем |
| `python3 tests/test_kpm_snapshot.py` | Отказ при публикации, удаление устаревших записей по источникам, повреждения и переполнение |
| `python3 tests/test_ati2d.py --kvm` | Сравнение пикселей консоли на ATI RV100 и Rage 128 |
| `python3 tests/test_virtio_gpu.py --kvm --iso FILE.iso` | Треугольник, глубина, вывод пикселей и движение шестерёнок через VirtIO GPU и устройство renderD хоста |
| `python3 tests/console_smoke.py --gallium --user user --kvm` | Чтение цвета треугольника Mesa, движение шестерёнок и 24 кадра |
| `python3 tests/test_ipv6_routing.py --kvm` | UDP и пересылка между двумя Ethernet-сегментами E1000 и VirtIO |
| `python3 tests/test_ipv6_autoconf.py --kvm` | SLAAC, выбор шлюза по умолчанию и сроки действия |
| `python3 tests/test_ipv6_autoconf.py --slirp --kvm` | Адрес и маршрут по умолчанию от сети QEMU |
| `python3 tests/test_ipv6_advertise.py --kvm` | Три гостевые KyroOS, выдача и отзыв маршрутов, UDP между двумя узлами с адресами SLAAC |
| `python3 ports/bash/test-guest.py build/ports/bash --kvm` | GNU Bash, Readline, подстановка процессов и эталонные результаты GNU |
| `python3 tests/test_bash_upstream.py --kvm` | Сравнение полного вывода наборов GNU Bash и их вспомогательных скриптов .sub с эталонами GNU |

В `posixcheck` под обычным пользователем есть дополнительная проверка запрета поиска через `..` после изменения прав. Сравнивай результаты с учётом UID.

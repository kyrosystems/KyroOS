# Публикация программ в kpm-stable

Начиная со сборки 1849, в стандартный ISO и установленную систему входит проверенный снимок [kpm-stable](https://github.com/kyrosystems/kpm-stable). Сразу после входа выполни `kpm search` или `kpm show kyro-script-demo` без сети. Для `kpm install kyro-script-demo` нужна сеть и права root. Предварительный `kpm update` не требуется. Локальный `kyro-demo` доступен и без сети.

## Путь от исходника до установки

[Основной репозиторий](https://github.com/kyrosystems/kpm-stable) хранит метаданные. Ветка `main` содержит `packages/имя/версия/manifest.json`, компилятор каталога и правила проверки. Ветка [index](https://github.com/kyrosystems/kpm-stable/tree/index) содержит только сгенерированный индекс и манифесты. Программы остаются у издателя.

В [packages.json](https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/packages.json) находятся все версии. Для каждой программы в [каталог KyroOS](https://raw.githubusercontent.com/kyrosystems/kpm-stable/index/catalog.kpmidx) попадает максимальная числовая версия. Например, 1.10.0 новее 1.9.0. Папка `manifests` на ветке index содержит готовые файлы `.kpm` для интеграции с ISO.

## Проверка готового пакета

Выполни команды под root на сборке 1847 или новее. В стандартной сети QEMU дождись сообщения `DHCP: BOUND!`. Вывод `kpm source` показывает адрес и закреплённый хеш.

```sh
kpm source
kpm update
kpm search kyro
kpm show kyro-script-demo
kpm install kyro-script-demo
kpm verify kyro-script-demo
kyro-script-demo demo
kpm remove kyro-script-demo
```

В выводе скрипта ожидаются `SCRIPT: Kyro OS / demo / 1` и `SCRIPT: loop ok`. В случае ошибки `SHA-256 mismatch` прекрати установку. Сверь исходный коммит, размер файла и контрольную сумму. Если издатель выпустил новый индекс, прежняя сборка ожидаемо не примет изменённый хеш. Передай `kpm update ДОВЕРЕННЫЙ_SHA256` для новой версии или `kpm update URL ДОВЕРЕННЫЙ_SHA256` для зеркала. Не копируй хеш вслепую из того же непроверенного соединения.

## Добавление версии

1. Собери программу по [руководству](porting_applications.md) и протестируй в чистой системе. Файл до 8 МиБ должен быть статическим ELF64 x86-64, исполняемым скриптом с shebang или перемещаемым модулем.
2. Сохрани файл у издателя через GitHub Releases либо неизменяемую ссылку raw с полным хешем коммита. Проверь байты после загрузки. Учитывай CRLF, заключительный перевод строки и распаковку. KPM устанавливает один файл без распаковки архива.
3. Создай каталог `packages/имя/версия/` в kpm-stable. Пример реально используемой записи приведён ниже.

```json
{
  "name": "kyro-script-demo",
  "version": "1.0.0",
  "type": "bin",
  "description": "Exercise KyroOS shell arguments, conditionals and loops on Carbon 1842 or later.",
  "maintainer": "kyrosystems",
  "download_url": "https://raw.githubusercontent.com/kyrosystems/KyroOS/a4c217e21e8cc473f170e5befb3f0c814c9f3b46/etc/shellcheck.sh",
  "sha256": "d14e1b4f9dd5d314e75debbef0f1102290be209d0e5ee35dc9d09f57dabf429f"
}
```

4. Замени имя, версию, тип, автора, описание, URL и SHA-256. Имя длиной до 48 знаков содержит строчные латинские буквы, цифры и дефис, начинается с буквы или цифры. Версия состоит из трёх чисел без ведущих нулей. Используй `bin` для приложения и `module` для нативного драйвера.
5. Если репозитории лежат рядом и каталог ОС называется `KyroOS`, воспроизведи сборку ниже из родительского каталога. Для существующего checkout пропусти clone. При необходимости подставь точный регистр пути.

```sh
git clone https://github.com/kyrosystems/kpm-stable.git
cd kpm-stable
python3 tools/test_registry.py
python3 tools/registry.py --verify-downloads
python3 tools/registry.py --check
(cd dist && sha256sum -c catalog.kpmidx.sha256)
cd ../KyroOS
python3 tools/kpm_repo.py ../kpm-stable/dist/manifests
make all KPM_REPO=../kpm-stable/dist/manifests
```

6. Отправь в pull request исходный JSON. Не добавляй содержимое dist. При проверке CI загрузит файлы в память, сверит байты, тип и контрольные суммы. После принятия изменения публикация обновляет index. При настроенном ключе выполняется запрос отчёта VirusTotal по хешу. Отсутствие отчёта даёт предупреждение и не подтверждает безопасность. Модули проверяй вручную.
7. Подтверди выпуск через [историю Actions](https://github.com/kyrosystems/kpm-stable/actions), проверь наличие имени в index и установку на чистой ВМ. При изменении содержимого опубликуй новую версию. Документируй инструкции отката и совместимую сборку ОС.

Указание `KPM_REPO` заменяет встроенный снимок. Для типового теста с `kyro-demo` используй стандартную сборку. Для объединённого образа подготовь отдельный каталог с обоими наборами `.kpm` после проверки конфликтов имён. Локальная сборка каталога не загружает программы в ISO.

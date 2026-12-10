# Добавление команды

Создай `userspace/greet/main.c`. [Сборка](../userspace/Makefile) находит каталоги по `main.c`, добавляет стартовый код и библиотеки. Используй нативную libc. Команда `make -C userspace greet` проверит компиляцию. Затем пересобери ISO через `make all`, загрузи его и выполни `greet`. Уже запущенная ВМ продолжит использовать старый корень в ОЗУ.

```c
#include <kyroolib.h>

int main(int argc, char **argv) {
    printf("Hello, %s!\n", argc > 1 ? argv[1] : "KyroOS");
    print_flush();
    return 0;
}
```

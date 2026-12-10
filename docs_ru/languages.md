# Рецепты для разных языков

Все четыре примера ниже собраны и запущены через KPM в QEMU. Команды выполняются в Linux в корне проекта. Нужные инструменты перечислены в [руководстве по портированию](porting_applications.md). Файлы располагаются вне ISO. Одной командой `python3 tests/console_smoke.py --ports` можно проверить весь путь от исходника до выполнения.

## C

Интерфейс [kyroolib.h](../userspace/lib/libc/kyroolib.h) даёт доступ к вызовам, форматированному выводу и памяти. Стартовый код вызывает `main` и сбрасывает буфер при возврате. Перед блокирующим чтением вызови `print_flush()`, чтобы приглашение стало видно.

```c
#include <kyroolib.h>
int main(int argc, char **argv) {
    printf("PORT-C-OK %s\n", argc > 1 ? argv[1] : "guest");
    return 0;
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.c -o build/ports/hello-c
```

## C++17

Шаблоны и вычисления времени компиляции не требуют libstdc++. Граница вызова C объявлена через `extern "C"`. Исключения и RTTI отключены. Не полагайся на автоматическую инициализацию глобальных объектов со сложными конструкторами. Перед введением `new` и `delete` определи их поведение при нехватке памяти и все используемые варианты освобождения.

```cpp
extern "C" void print(const char *);
template <int Answer> struct Check {
    static constexpr bool correct = Answer == 42;
};
extern "C" int main(int, char **) {
    static_assert(Check<6 * 7>::correct);
    print("PORT-CPP-OK\n");
    return 0;
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.cpp -o build/ports/hello-cpp
```

## Rust 2021

Компилятор выдаёт объект без `std`, без собственного старта и с `panic=abort`. Единственная внешняя функция принимает указатель на завершаемую нулём строку. Следующий шаг для `alloc` — собственный аллокатор, определённая обработка паники и проверка символов, которых потребует конкретная версия rustc. Обычный бинарник Cargo для Linux не подходит.

```rust
#![no_std]
#![no_main]
extern "C" {
    fn print(s: *const u8);
}
#[no_mangle]
pub extern "C" fn main(_argc: i32, _argv: *const *const u8) -> i32 {
    // The string has static lifetime and a C terminator.
    unsafe { print(b"PORT-RUST-OK\n\0".as_ptr()); }
    0
}
```

```sh
python3 tools/kyrocc.py examples/ports/hello.rs -o build/ports/hello-rs
```

## NASM x86-64

В этой функции соблюдается System V AMD64. Выравнивание стека перед вызовом `print` равно 16 байтам, адрес строки передаётся в RDI, код возврата в EAX. Управление возвращается в `crt0`. Для прямого перехода в ядро нужен отдельный [ABI системных вызовов](syscalls.md), где четвёртый аргумент находится в R10.

```asm
bits 64
global main
extern print
section .rodata
    greeting: db "PORT-ASM-OK", 10, 0
section .text
main:
    sub rsp, 8
    lea rdi, [rel greeting]
    call print
    add rsp, 8
    xor eax, eax
    ret
section .note.GNU-stack noalloc noexec nowrite progbits
```

```sh
python3 tools/kyrocc.py examples/ports/hello.asm -o build/ports/hello-asm
```

## Как добавить другой язык

Если компилятор может выпустить объект ELF64 без платформенной библиотеки, попроси его экспортировать небольшую функцию с соглашением C. Создай `bridge.c`, который объявляет её, вызывает из `main` и печатает результат. Слинкуй через `python3 tools/kyrocc.py bridge.c function.o -o build/bridge`. Сначала передай два числа, затем массив байтов с длиной. Проверь выравнивание структур и то, какая сторона освобождает память. Передачу объектов виртуальной машины напрямую через эту границу исключи.

| Семейство | Что потребуется перенести до запуска приложения |
|---|---|
| Zig, D, Nim | Попробовать режим без штатного рантайма или генерацию C. Найти зависимости от libc, обработчика паники, TLS потоков и аллокатора |
| Go | Перенести слой runtime для планирования, памяти, таймеров, сигналов, системных вызовов и сетевого опроса. Одного `GOARCH=amd64` недостаточно |
| Python, Lua, JavaScript | Начать с интерпретатора без динамических модулей. Добавить ввод, файлы и поиск стандартной библиотеки. Проверить исключения, Unicode и рекурсию |
| Java, Kotlin, Scala | Нужна JVM соответствующей версии, системные библиотеки JDK и JNI. См. [план JDK](toolchains.md) |
| C# и F# | Нужен нативный порт CLR либо AOT-рантайма, включая GC, потоки, метаданные и стандартные библиотеки |
| WebAssembly | Нужна среда исполнения и адаптер импортов. Начни с чистой функции, добавляй файловые дескрипторы и часы только после определения прав |
| Shell | Используй [поддерживаемый синтаксис](shell.md). Зависимость от Bash проверяй на конкретном сценарии |

Эта таблица описывает этапы работы. За пределами четырёх примеров наличие нативного рантайма и работоспособность конкретного приложения нужно доказывать отдельно.

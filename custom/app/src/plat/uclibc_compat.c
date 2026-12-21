/*
 * uclibc_compat.c — то, что библиотеки SDK зовут по именам uClibc, а в musl названо иначе.
 *
 * Библиотеки Fullhan собраны вендорским arm-fullhanv3-linux-uclibcgnueabi-gcc и линкуются
 * с libc.so.0. Имя файла закрывается симлинком (см. Makefile), но одно ИМЯ ФУНКЦИИ в musl
 * отсутствует по-настоящему: __assert.
 *
 * Кто требует (readelf --dyn-syms, UND):
 *   libispcore.so  — __assert
 * Остальные 18 библиотек SDK обходятся тем, что в musl есть.
 *
 * Сигнатура — НЕ glibc-шная. В glibc __assert() три аргумента, в uClibc — четыре, и именно
 * четыре кладёт libispcore (проверено по коду, не по догадке):
 *
 *   22330: ldr r3,[pc,#36]   ; -> "calcParam4InttAdjust"     функция
 *   22334: ldr r1,[pc,#36]   ; -> "control/aelib/core/ae_ctrl_value.c"  файл
 *   22338: ldr r0,[pc,#36]   ; -> "(act_intt) !=0"           выражение
 *   22340: mov r2,#69        ;                               строка
 *   2234c: bl  __assert@plt
 *
 * То есть __assert(assertion, file, line, function) — порядок как в уверении uClibc.
 * Строки вычитаны из .rodata по PC-relative адресам, поэтому перепутать местами нечего.
 *
 * Почему обёртка, а не -D__assert=__assert_fail: у musl __assert_fail() три аргумента
 * (assertion, file, line) и своё поведение; переименованием ABI не сходится — четвёртый
 * аргумент остался бы в r3 мусором. Поэтому аргументы раскладываем сами.
 *
 * Поведение: печатаем как uClibc и зовём abort(). Это и есть смысл assert — дальше
 * с испорченным состоянием ISP идти нельзя. Сообщение идёт в stderr, а у нас ещё и
 * в syslog: иначе в приложении-демоне причина падения потеряется.
 */
#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>

void __assert(const char *assertion, const char *file, int line, const char *function);

void __assert(const char *assertion, const char *file, int line, const char *function)
{
    /* Ни одна из строк не обязана быть ненулевой — подставляем заглушки, чтобы
     * обёртка сама не упала ровно там, где должна объяснить чужое падение. */
    const char *a = assertion ? assertion : "?";
    const char *f = file      ? file      : "?";
    const char *fn = function ? function  : "?";

    fprintf(stderr, "Assertion failed: %s (%s: %s: %d)\n", a, f, fn, line);
    syslog(LOG_CRIT, "SDK assert: %s (%s: %s: %d)", a, f, fn, line);
    abort();
}

/*
 * uclibc_compat.c — what the SDK libraries call by uClibc names while musl names it differently.
 *
 * The Fullhan libraries are built with the vendor arm-fullhanv3-linux-uclibcgnueabi-gcc and link
 * against libc.so.0. The file name is covered by a symlink (see Makefile), but one FUNCTION NAME is
 * truly missing in musl: __assert.
 *
 * Who requires it (readelf --dyn-syms, UND):
 *   libispcore.so  — __assert
 * The other 18 SDK libraries make do with what musl has.
 *
 * The signature is NOT the glibc one. In glibc __assert() takes three arguments, in uClibc four, and
 * four is exactly what libispcore passes (checked in the code, not guessed):
 *
 *   22330: ldr r3,[pc,#36]   ; -> "calcParam4InttAdjust"     function
 *   22334: ldr r1,[pc,#36]   ; -> "control/aelib/core/ae_ctrl_value.c"  file
 *   22338: ldr r0,[pc,#36]   ; -> "(act_intt) !=0"           expression
 *   22340: mov r2,#69        ;                               line
 *   2234c: bl  __assert@plt
 *
 * That is, __assert(assertion, file, line, function) — the order of the uClibc assert.
 * The strings were read from .rodata at PC-relative addresses, so there is nothing to mix up.
 *
 * Why a wrapper and not -D__assert=__assert_fail: musl's __assert_fail() takes three arguments
 * (assertion, file, line) and has its own behaviour; renaming does not reconcile the ABI — the fourth
 * argument would be left as garbage in r3. So we lay the arguments out ourselves.
 *
 * Behaviour: print as uClibc does and call abort(). That is the point of assert — the ISP
 * must not go on with corrupted state. The message goes to stderr and, in our case, also
 * to syslog: otherwise the cause of the crash is lost in a daemon application.
 */
#include <stdio.h>
#include <stdlib.h>
#include <syslog.h>

void __assert(const char *assertion, const char *file, int line, const char *function);

void __assert(const char *assertion, const char *file, int line, const char *function)
{
    /* None of the strings is required to be non-null — substitute placeholders so that
     * the wrapper does not crash itself right where it should explain someone else's crash. */
    const char *a = assertion ? assertion : "?";
    const char *f = file      ? file      : "?";
    const char *fn = function ? function  : "?";

    fprintf(stderr, "Assertion failed: %s (%s: %s: %d)\n", a, f, fn, line);
    syslog(LOG_CRIT, "SDK assert: %s (%s: %s: %d)", a, f, fn, line);
    abort();
}

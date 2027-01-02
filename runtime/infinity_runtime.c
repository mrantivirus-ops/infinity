/* INFINITY runtime shim: the external C-ABI boundary for AOT-compiled
 * programs (Design v0.5 §6.2 LOCKED basic allocation interface, §21.1/§35.11
 * C ABI, §38.6 step 1 platform linker through the documented driver
 * interface, §38.8 platform startup contract; docs/decisions.md v0.4
 * "Runtime boundary" row, wave 4 amendments).
 *
 * Purpose: the compiler emits external symbol references for the §6.2
 * builtins Malloc/Realloc/Free; this translation unit defines exactly those
 * three symbols with the System V AMD64 C ABI so the platform linker can
 * resolve them (runtime/README.md documents the full contract and every
 * semantic divergence from the interpreter conformance vehicle).
 *
 * Wave 4 amendment (owner-delegated decision, docs/decisions.md "Wave 4"):
 * the shim additionally installs a SIGFPE reporter at process startup — one
 * sigaction(2) call from a single constructor, no other startup work and no
 * global state beyond it. A native divide fault (division by zero, or the
 * INT_MIN/-1 overflow the encoder's divisor==-1 guard no longer produces)
 * is thereby reported as the E6001-class runtime trap diagnostic on stderr
 * with exit status 4 — the same observable class as the interpreter's
 * runtime trap (docs/decisions.md v0.4 "Runtime boundary"), which lets the
 * differential harness compare the two paths instead of recording a
 * deviation. Generated code pays nothing: the hardware raises the fault
 * and the handler turns it into the diagnostic (max-performance decision:
 * no per-division zero-check is emitted). A program that installs its own
 * SIGFPE handler owns the signal thereafter.
 *
 * Implementation rules for this file:
 *   - Exactly the three allocation symbols; no other externals are
 *     introduced by this shim (the platform libc symbols the program itself
 *     declares, such as puts, resolve against the normal platform link).
 *   - One constructor installs the SIGFPE reporter; nothing else runs at
 *     startup (the platform crt stays the startup authority, §38.8; the
 *     sigaction call is the recorded wave 4 amendment to the earlier
 *     no-startup-code rule, IC23-PX §1.4 budget: one syscall).
 *   - Freestanding-friendly style: this file uses no hosted-library
 *     facilities beyond the allocator, stdio for the one diagnostic line,
 *     and signal installation (C99 <stdlib.h>/<stdio.h>/<signal.h>).
 *   - The `unsigned long` parameter type mirrors the INFINITY `size` type
 *     under the LP64 data model of the recorded x86_64-sysv-elf profile
 *     (§35.14); the cast to size_t keeps the call correct under any data
 *     model where the two differ.
 */

#define _XOPEN_SOURCE 600 /* sigaction/siginfo_t/FPE_* (SUSv3) for the SIGFPE reporter */
#include <signal.h> /* sigaction, SIGFPE, siginfo_t (POSIX.1-2001 in libc) */
#include <stdio.h>  /* fprintf, fflush (C99 7.19) */
#include <stdlib.h> /* malloc, realloc, free, _Exit (C99 7.20) */
#include <unistd.h> /* _exit: POSIX.1 direct termination, no atexit flush (POSIX) */

/* §6.2: Malloc returns a void* for the requested byte count; the allocation
 * is not automatically initialized. Failure is reported by a null result
 * (§6.2 "allocation failure is reported by a null result"), which is the
 * platform allocator's own null-on-failure contract, so the wrapper is a
 * direct call with no additional policy. */
void* Malloc(unsigned long size)
{
    return malloc((size_t)size);
}

/* §6.2: Realloc follows the documented C-family contract — on success the
 * resized allocation preserves the initial bytes up to the smaller of the
 * old and new sizes; on failure it returns null and the original
 * allocation stays valid; realloc(null, n) behaves as malloc(n). All four
 * properties are the C standard realloc contract, passed through unchanged. */
void* Realloc(void* ptr, unsigned long size)
{
    return realloc(ptr, (size_t)size);
}

/* §6.2: Free releases a pointer previously returned by a compatible
 * allocation function and passing a null pointer is a no-op — exactly the
 * C standard free contract (free(NULL) is a no-op), passed through
 * unchanged. Freeing a foreign or already-freed pointer is the program's
 * responsibility (§6.4: no mandatory language check) and is undefined
 * behavior of the platform allocator, documented in runtime/README.md. */
void Free(void* ptr)
{
    free(ptr);
}

/* SIGFPE reporter (wave 4; see the file header). Reaching the handler means
 * a machine-level divide fault inside native code: the interpreter's
 * conformance behavior for division by zero is an E6001 runtime trap with
 * exit status 4, so the handler reproduces exactly that observable — the
 * E6001-class diagnostic on stderr and exit 4. si_code distinguishes the
 * two documented fault kinds for the diagnostic text; the trap class and
 * exit are identical. _exit (not exit) after the flush: no atexit handlers
 * of the faulted program should observe a trap as normal completion. */
static void divisionTrapReporter(int sig, siginfo_t* info, void* context)
{
    (void)sig;
    (void)context;
    const char* what = "division by zero";
    if (info != NULL && info->si_code == FPE_INTOVF) {
        what = "integer division overflow (INT_MIN / -1)";
    }
    (void)fprintf(stderr,
                   "error[E6001]: runtime trap: %s (native divide fault)\n",
                   what);
    (void)fflush(stderr);
    _exit(4); /* POSIX direct exit: no atexit handlers of the faulted program */
}

/* The recorded wave 4 startup amendment: one sigaction installs the
 * reporter; no other constructors, no global state, no teardown. */
__attribute__((constructor))
static void installDivisionTrapReporter(void)
{
    struct sigaction action;
    action.sa_sigaction = divisionTrapReporter;
    action.sa_flags = SA_SIGINFO;
    sigemptyset(&action.sa_mask);
    action.sa_restorer = NULL;
    if (sigaction(SIGFPE, &action, NULL) != 0) {
        /* Installation failure cannot be reported from a constructor without
         * violating the no-startup-output rule harder; the program then
         * keeps the default SIGFPE disposition (process dies with the
         * signal), which is the pre-wave-4 behavior. */
        return;
    }
}

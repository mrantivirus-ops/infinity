/* INFINITY runtime shim: the external C-ABI boundary for AOT-compiled
 * programs (Design v0.5 §6.2 LOCKED basic allocation interface, §21.1/§35.11
 * C ABI, §38.6 step 1 platform linker through the documented driver
 * interface, §38.8 platform startup contract; docs/decisions.md v0.4
 * "Runtime boundary" row).
 *
 * Purpose: the compiler emits external symbol references for the §6.2
 * builtins Malloc/Realloc/Free; this translation unit defines exactly those
 * three symbols with the System V AMD64 C ABI so the platform linker can
 * resolve them (runtime/README.md documents the full contract and every
 * semantic divergence from the interpreter conformance vehicle).
 *
 * Implementation rules for this file:
 *   - Exactly the three symbols; no other externals are introduced by this
 *     shim (the platform libc symbols the program itself declares, such as
 *     puts, resolve against the normal platform link).
 *   - No static initialization, no constructors, no global state: the
 *     platform crt stays the only startup authority (§38.8) and the object
 *     adds no code to process startup (IC23-PX §1.4).
 *   - Freestanding-friendly style: this file uses no hosted-library
 *     facilities beyond the allocator itself; it is hosted only because
 *     Malloc/Realloc/Free wrap the platform allocator (C99 <stdlib.h>).
 *   - The `unsigned long` parameter type mirrors the INFINITY `size` type
 *     under the LP64 data model of the recorded x86_64-sysv-elf profile
 *     (§35.14); the cast to size_t keeps the call correct under any data
 *     model where the two differ.
 */

#include <stdlib.h> /* malloc, realloc, free (C99 7.20.3/7.20.3.4/7.20.3.2) */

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

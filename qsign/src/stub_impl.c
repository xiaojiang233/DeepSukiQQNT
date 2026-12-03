#include <malloc.h>
#include <stddef.h>
#include <stdlib.h>

void* OPENSSL_memory_alloc(size_t size) { return malloc(size); }
void OPENSSL_memory_free(void* ptr) { free(ptr); }
size_t OPENSSL_memory_get_size(void* ptr) { return ptr ? malloc_usable_size(ptr) : 0; }

void sdallocx(void* ptr, size_t size, int flags) {
  (void)size;
  (void)flags;
  free(ptr);
}

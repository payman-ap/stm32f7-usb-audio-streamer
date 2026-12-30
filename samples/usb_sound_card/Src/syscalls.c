/* What the C library needs from the system. Only the memory for malloc: nothing in this
 * program uses it so far, and the linker script limits it to _Min_Heap_Size. */
#include <errno.h>
#include <stddef.h>

extern char end;                /* linker script: start of the heap */
extern char _Min_Heap_Size;     /* its address is the size */

void *_sbrk(ptrdiff_t bytes)
{
  static size_t used;
  const size_t size = (size_t)&_Min_Heap_Size;
  if ((bytes > (ptrdiff_t)(size - used)) || (bytes < -(ptrdiff_t)used))
  {
    errno = ENOMEM;
    return (void *)-1;
  }
  char *start = &end + used;
  used += (size_t)bytes;
  return start;
}

/* There are no files. The library refers to these, but nothing calls them. */
int _close(int file) { (void)file; return -1; }
int _lseek(int file, int offset, int from) { (void)file; (void)offset; (void)from; return -1; }
int _read(int file, char *data, int size) { (void)file; (void)data; (void)size; return -1; }
int _write(int file, const char *data, int size) { (void)file; (void)data; (void)size; return -1; }

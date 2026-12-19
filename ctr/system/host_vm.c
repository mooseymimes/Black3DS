/* The 3DS has no demand-paged mmap. Eidos' movable mode needs one contiguous
 * host block and translates the cartridge's addresses through bw_ds_ptr. */
#include "host_vm.h"

#include <stdlib.h>
#include <string.h>

void *bw_vm_reserve(size_t size)
{
    return calloc(1, size);
}

void *bw_vm_reserve_at(size_t addr, size_t size)
{
    (void)addr;
    (void)size;
    return NULL;
}

int bw_vm_relaunch_reserved(const size_t *addr, const size_t *size, int count,
                            int *status)
{
    (void)addr;
    (void)size;
    (void)count;
    (void)status;
    return 0;
}

int bw_vm_commit(void *p, size_t size)
{
    (void)size;
    return p != NULL ? 0 : -1;
}

void bw_vm_discard(void *p, size_t size)
{
    memset(p, 0, size);
}

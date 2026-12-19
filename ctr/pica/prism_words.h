#pragma once
#include "system/prism.h"
#include "system/words.h"

/* Both cache records and their GX inputs are aligned arrays of whole
 * words. Use the display-list comparator, including the final word. */
static inline int ctr_prism_equal(const void *a,const void *b,unsigned bytes)
{
    return CTR_PRISM_ACTIVE ? ctr_words_equal(a,b,bytes/4) : !memcmp(a,b,bytes);
}

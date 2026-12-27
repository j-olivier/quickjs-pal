/*
 * QuickJS Javascript Engine
 *
 * memory allocator
 *
 * This file is part of quickjs.c: it is included by it and must not be
 * compiled on its own (see quickjs.c for the license).
 */

/* JS malloc */

/* max overhead for size >= 64: 12.5% */
const uint16_t jsMallocBlockSizes[JS_MALLOC_BLOCK_SIZE_COUNT] = {
    16,
    24,
    32,
    40,
    48,
    56,
    64,
    72,
    80,
    88,
    96,
    104,
    112,
    120,
    128,
    144,
    160,
    176,
    192,
    208,
    224,
    240,
    256,
    288,
    320,
    352,
    384,
    416,
    448,
    480,
    512,
};

static int getBlockSizeIndex(size_t size)
{
    if (size <= 16) {
        return 0;
    } else if (size <= 128) {
        return (size + 7) / 8 - 2;
    } else if (size <= 256) {
        return (size + 15) / 16 + 6;
    } else if (size <= 512) {
        return (size + 31) / 32 + 14;
    } else {
        return JS_MALLOC_BLOCK_SIZE_COUNT;
    }
}

static JSMallocBlockHeader *getZeroSizeBlock(JSMallocContext *s)
{
    return (JSMallocBlockHeader *)s->zeroSizeBlock;
}

static void jsMallocInitialize(JSMallocContext *s)
{
    int i;
    memset(s, 0, sizeof(*s));
    getZeroSizeBlock(s)->u.blockIndex = FREE_NIL;
    for(i = 0; i < JS_MALLOC_BLOCK_SIZE_COUNT; i++) {
        initializeListHead(&s->arenaList[i]);
        initializeListHead(&s->freeArenaList[i]);
    }
#ifdef JS_MALLOC_USE_ITER
    initializeListHead(&s->largeBlockList);
#endif
}

static void *getArenaBlock(JSMallocArena *ar, unsigned int index, unsigned int block_size)
{
    return ar->blocks + index * block_size;
}


static noInline JSMallocArena *jsMallocNewArena(JSMallocContext *s, int blockSizeIndex)
{
    JSMallocBlockHeader *b;
    JSMallocArena *ar;
    int n_blocks, block_size, i;

    block_size = jsMallocBlockSizes[blockSizeIndex];
    n_blocks = (JS_MALLOC_ARENA_SIZE - sizeof(JSMallocArena)) / block_size;
    ar = (JSMallocArena *)s->mf.jsMalloc(&s->mallocState, sizeof(JSMallocArena) + n_blocks * block_size);
    if (!ar)
        return NULL;

    ar->blockSizeIndex = blockSizeIndex;
    ar->n_blocks = n_blocks;
    ar->nUsedBlocks = 0;
    ar->firstFreeBlock = 0;
#ifdef JS_MALLOC_USE_ITER
    {
        int nBitmapWords = (n_blocks + 31) / 32;
        for(i = 0; i < nBitmapWords; i++)
            ar->bitmap[i] = 0;
    }
#endif
    for(i = 0; i < n_blocks - 1; i++) {
        b = (JSMallocBlockHeader *)getArenaBlock(ar, i, block_size);
        b->u.freeNext = i + 1;
        b->blockSizeIndex = blockSizeIndex;
    }
    b = (JSMallocBlockHeader *)getArenaBlock(ar, n_blocks - 1, block_size);
    b->u.freeNext = FREE_NIL;
    b->blockSizeIndex = blockSizeIndex;
    
    /* add to the head */
    listAdd(&ar->link, &s->arenaList[blockSizeIndex]);
    listAdd(&ar->freeLink, &s->freeArenaList[blockSizeIndex]);
    return ar;
}

static noInline void *jsMallocLarge(JSMallocContext *s, size_t size)
{
    JSMallocLargeBlockHeader *b;
    b = (JSMallocLargeBlockHeader *)s->mf.jsMalloc(&s->mallocState, sizeof(JSMallocLargeBlockHeader) + size);
    if (!b)
        return NULL;
    b->header.u.blockIndex = FREE_NIL;
    b->header.blockSizeIndex = 0xff; /* fail safe */
#ifdef JS_MALLOC_USE_ITER
    listAddTail(&b->link, &s->largeBlockList);
#endif
    return b->header.user_data;
}

static void *__js_malloc(JSMallocContext *s, size_t size)
{
    size_t total_size;
    if (unlikely(size == 0)) {
        JSMallocBlockHeader *b = getZeroSizeBlock(s);
        return b->user_data;
    } else {
        total_size = ((size + JS_MALLOC_ALIGN - 1) & ~(JS_MALLOC_ALIGN - 1)) +
            sizeof(JSMallocBlockHeader);
        if (!JS_MALLOC_LARGE_BLOCKS_ONLY &&
            total_size <= JS_MALLOC_MAX_SMALL_SIZE) {
            int blockSizeIndex;
            unsigned int blockIndex, block_size;
            JSMallocBlockHeader *b;
            JSMallocArena *ar;
            struct listHead *el, *head;
            
            blockSizeIndex = getBlockSizeIndex(total_size);
            block_size = jsMallocBlockSizes[blockSizeIndex];
            head = &s->freeArenaList[blockSizeIndex];
            el = head->next;
            if (unlikely(el == head)) {
                ar = jsMallocNewArena(s, blockSizeIndex);
                if (!ar)
                    return NULL;
            } else {
                ar = listEntry(el, JSMallocArena, freeLink);
            }
            blockIndex = ar->firstFreeBlock;
            b = (JSMallocBlockHeader *)getArenaBlock(ar, ar->firstFreeBlock, block_size);
            ar->firstFreeBlock = b->u.freeNext;
            b->u.blockIndex = blockIndex;
            ar->nUsedBlocks++;
            if (unlikely(ar->nUsedBlocks == ar->n_blocks)) {
                listDel(&ar->freeLink);
            }
#ifdef JS_MALLOC_USE_ITER
            ar->bitmap[blockIndex / 32] |= 1 << (blockIndex % 32);
#endif
            return b->user_data;
        } else {
            return jsMallocLarge(s, size);
        }
    }
}

static void __js_free(JSMallocContext *s, void *pointer)
{
    JSMallocBlockHeader *b;

    if (!pointer)
        return;
    b = containerOf(pointer, JSMallocBlockHeader, user_data);
    if (unlikely(b->u.blockIndex == FREE_NIL)) {
        /* large or zero size block */
        if (b == getZeroSizeBlock(s)) {
            /* nothing to do */
        } else {
            JSMallocLargeBlockHeader *lb = containerOf(pointer, JSMallocLargeBlockHeader, header.user_data);
#ifdef JS_MALLOC_USE_ITER
            listDel(&lb->link);
#endif
            s->mf.jsFree(&s->mallocState, lb);
        }
    } else {
        unsigned int blockIndex = b->u.blockIndex;
        unsigned int blockSizeIndex = b->blockSizeIndex;
        unsigned int block_size = jsMallocBlockSizes[blockSizeIndex];
        JSMallocArena *ar = (JSMallocArena *)((uint8_t *)b - block_size * blockIndex - sizeof(JSMallocArena));
        b->u.freeNext = ar->firstFreeBlock;
        ar->firstFreeBlock = blockIndex;
#ifdef JS_MALLOC_USE_ITER
        ar->bitmap[blockIndex / 32] &= ~(1 << (blockIndex % 32));
#endif
        /* add back to the free list if needed */
        if (unlikely(ar->nUsedBlocks == ar->n_blocks)) {
            listAdd(&ar->freeLink, &s->freeArenaList[blockSizeIndex]);
        }
        ar->nUsedBlocks--;
        if (unlikely(ar->nUsedBlocks == 0)) {
            listDel(&ar->link);
            listDel(&ar->freeLink);
            s->mf.jsFree(&s->mallocState, ar);
        }
    }
}

static void *__js_realloc(JSMallocContext *s, void *pointer, size_t size)
{
    JSMallocBlockHeader *b;
    if (pointer == NULL) {
        return __js_malloc(s, size);
    } else if (size == 0) {
        __js_free(s, pointer);
        return NULL;
    }
    b = containerOf(pointer, JSMallocBlockHeader, user_data);
    if (b->u.blockIndex == FREE_NIL) {
        if (b == getZeroSizeBlock(s)) {
            return __js_malloc(s, size);
        } else {
            JSMallocLargeBlockHeader *lb, *newLb;
            lb = containerOf(pointer, JSMallocLargeBlockHeader, header.user_data);
#ifdef JS_MALLOC_USE_ITER
            listDel(&lb->link);
#endif
            newLb = (JSMallocLargeBlockHeader *)s->mf.jsReallocate(&s->mallocState, lb, sizeof(JSMallocLargeBlockHeader) + size);
            if (!newLb) {
#ifdef JS_MALLOC_USE_ITER
                /* add again in the list */
                listAddTail(&lb->link, &s->largeBlockList);
#endif
                return NULL;
            }
            newLb->header.u.blockIndex = FREE_NIL;
            newLb->header.blockSizeIndex = 0xff; /* fail safe */
#ifdef JS_MALLOC_USE_ITER
            listAddTail(&newLb->link, &s->largeBlockList);
#endif
            return newLb->header.user_data;
        }
    } else {
        unsigned int blockSizeIndex = b->blockSizeIndex;
        size_t block_size = jsMallocBlockSizes[blockSizeIndex];
        size_t total_size, old_size;
        void *new_ptr;
        JSMallocBlockHeader *newB;

        total_size = ((size + JS_MALLOC_ALIGN - 1) & ~(JS_MALLOC_ALIGN - 1)) +
            sizeof(JSMallocBlockHeader);
        if (total_size <= block_size)
            return pointer;
        new_ptr = __js_malloc(s, size);
        if (!new_ptr)
            return NULL;
        newB = containerOf(new_ptr, JSMallocBlockHeader, user_data);
        /* copy the GC data */
        newB->gcObjectType = b->gcObjectType;
        newB->mark = b->mark;
        newB->ref_count = b->ref_count;
        /* copy the data */
        old_size = block_size - sizeof(JSMallocBlockHeader);
        if (size > old_size)
            size = old_size;
        memcpy(new_ptr, pointer, size);
        __js_free(s, pointer);
        return new_ptr;
    }
}

static size_t __js_malloc_usable_size(JSMallocContext *s, const char *pointer)
{
    JSMallocBlockHeader *b;
    if (!pointer)
        return 0;
    b = containerOf(pointer, JSMallocBlockHeader, user_data);
    if (b->u.blockIndex == FREE_NIL) {
        if (b == getZeroSizeBlock(s)) {
            return 0;
        } else {
            JSMallocLargeBlockHeader *lb;
            size_t size;
            lb = containerOf(pointer, JSMallocLargeBlockHeader, header.user_data);
            if (s->mf.jsMallocUsableSize) {
                size = s->mf.jsMallocUsableSize(&s->mallocState, lb);
                if (size != 0)
                    size -= sizeof(JSMallocLargeBlockHeader);
                return size;
            } else {
                return 0;
            }
        }
    } else {
        size_t block_size = jsMallocBlockSizes[b->blockSizeIndex];
        return block_size - sizeof(*b);
    }
}

#ifdef JS_MALLOC_USE_ITER
typedef void JSMallocIterFunc(void *opaque, void *pointer);

/* iterate thru allocated blocks. The allocated block list should not
   be modified while iterating. */
static __maybe_unused void jsMallocIterator(JSMallocContext *s, JSMallocIterFunc *iteratorFunction, void *iteratorOpaque)
{
    struct listHead *el;
    int blockSizeIndex;
    int i, j, nWords;
    uint32_t bmp;
    
    for(blockSizeIndex = 0; blockSizeIndex < JS_MALLOC_BLOCK_SIZE_COUNT; blockSizeIndex++) {
        unsigned int block_size = jsMallocBlockSizes[blockSizeIndex];
        listForEach(el, &s->arenaList[blockSizeIndex]) {
            JSMallocArena *ar = listEntry(el, JSMallocArena, link);
            nWords = (ar->n_blocks + 31) / 32;
            for(i = 0; i < nWords; i++) {
                bmp = ar->bitmap[i];
                while (bmp != 0) {
                    j = ctz32(bmp);
                    bmp &= ~(1 << j);
                    iteratorFunction(iteratorOpaque, getArenaBlock(ar, i * 32+ j, block_size));
                }
            }
        }
    }
    listForEach(el, &s->largeBlockList) {
        JSMallocLargeBlockHeader *lb = listEntry(el, JSMallocLargeBlockHeader, link);
        iteratorFunction(iteratorOpaque, lb->header.user_data);
    }
}
#endif

/* end JS malloc */

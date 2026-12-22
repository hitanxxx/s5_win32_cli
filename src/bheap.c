#include "common.h"



#ifndef BHEAP_CHECK_ENABLE
#define BHEAP_CHECK_ENABLE 1
#endif

#ifndef HEAP_CHECK_STRICT_SLOTS
#define HEAP_CHECK_STRICT_SLOTS 0
#endif

int heap_check(const heap_t *heap) {
    uint32_t i;

    if (heap == NULL) {
        return HEAP_CHECK_ERR_NULL;
    }
    if (heap->space == 0u) {
        return HEAP_CHECK_ERR_SPACE;
    }
    if (heap->index > heap->space) {
        return HEAP_CHECK_ERR_RANGE;
    }
    if (heap->array[0] != NULL) {
        return HEAP_CHECK_ERR_SLOT0;
    }

    for (i = 1; i <= heap->index; ++i) {
        const heap_node_t *node = heap->array[i];

        if (node == NULL) {
            return HEAP_CHECK_ERR_NODE_NULL;
        }
        if (node->index != i) {
            return HEAP_CHECK_ERR_NODE_IDX;
        }
        if (i > 1u) {
            const heap_node_t *parent = heap->array[i / 2];
            if (parent->key > node->key) {
                return HEAP_CHECK_ERR_ORDER;
            }
        }
    }

#if HEAP_CHECK_STRICT_SLOTS
    for (i = heap->index + 1; i <= heap->space; ++i) {
        if (heap->array[i] != NULL) {
            return HEAP_CHECK_ERR_TAIL_SLOT;
        }
    }
#endif

    return HEAP_CHECK_OK;
}


#if BHEAP_CHECK_ENABLE
#define BHEAP_CHECK(heap, where) do {                           \
    int ret = heap_check(heap);                                 \
    if (ret != HEAP_CHECK_OK) {                                 \
        err("heap_check err. %s: %d\n", (where), ret);         \
        assert(0);                                             \
    }                                                           \
} while (0)
#else
#define BHEAP_CHECK(heap, where) ((void)0)
#endif



int heap_create(heap_t **heap, uint32_t size) {
    heap_t *nheap;

    ///index 0 unused. becasue 0*2 = 0, 0*2 + 1 = 0.
    int alloc_size = sizeof(heap_t) + (sizeof(heap_node_t *) * (size + 1));
    schk(nheap = (heap_t *)sys_alloc(alloc_size), return -1);
    nheap->space = size;
    nheap->index = 0;
    nheap->array[0] = NULL;
    *heap = nheap;
    return 0;
}

int heap_free(heap_t *heap) {
    if (heap) {
        sys_free(heap);
    }
    return 0;
}

int heap_add(heap_t *heap, heap_node_t *node) {
    if (!node) {
        err("heap add node empty\n");
        return -1;
    }

    ///oom
    if (heap->index >= heap->space)
        return -1;

    heap->index++;
    uint32_t pos = heap->index;

    while ((pos / 2) > 0 && node->key < heap->array[pos / 2]->key) {
        heap->array[pos] = heap->array[pos / 2];
        heap->array[pos]->index = pos;

        pos = pos / 2;
    }
    heap->array[pos] = node;
    heap->array[pos]->index = pos;
    BHEAP_CHECK(heap, "heap_add");
    return 0;
}

int heap_del(heap_t *heap, uint32_t del_index) {
    heap_node_t *tail_node;
    
    if (heap_empty(heap)) {
        err("heap empty\n");
        return -1;
    }
    ///out of space 
    if (del_index > heap->index || del_index == 0) {
        err("heap delindex illegal [%d], heapindex [%d]\n", del_index, heap->index);
        return -1;
    }

    tail_node = heap->array[heap->index];
    heap->index--;

    uint32_t pos = del_index;
    if (pos > 1 && tail_node->key < heap->array[pos / 2]->key) {
        /// replacement is smaller than its new parent: sift up
        while (pos > 1 && tail_node->key < heap->array[pos / 2]->key) {
            heap->array[pos] = heap->array[pos / 2];
            heap->array[pos]->index = pos;
            pos /= 2;
        }
    } else {
        while (pos * 2 <= heap->index) { /// left child is necessary. right child is unnecessary
            uint32_t child_min = pos * 2;
            if ((pos * 2 + 1) <= heap->index) {
                child_min = (heap->array[pos * 2]->key < heap->array[pos * 2 + 1]->key)  ? (pos * 2) : (pos * 2 + 1);
            }

            if (tail_node->key >= heap->array[child_min]->key) {
                heap->array[pos] = heap->array[child_min];
                heap->array[pos]->index = pos;
                pos = child_min;
            } else {
                break;
            }
        }
    }
    heap->array[pos] = tail_node;
    heap->array[pos]->index = pos;
    BHEAP_CHECK(heap, "heap_del");
    return 0;
}

int heap_empty(heap_t *heap) {
    return (heap == NULL) || (heap->space < 1) || (heap->index < 1);
}

heap_node_t *heap_min(heap_t *heap) {
    if ((heap == NULL) || (heap->index < 1) || (heap->space < 1)) {
        return NULL;
    }
    return heap->array[1];
}

int heap_num(heap_t *heap) { 
    return heap ? (int)heap->index : 0;
}


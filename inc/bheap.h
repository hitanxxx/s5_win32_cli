#ifndef _EZBHEAP_H_INCLUDED_
#define _EZBHEAP_H_INCLUDED_

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t    index;
    uint64_t    key;
} heap_node_t;

typedef struct {
    uint32_t index;
    uint32_t space;
    heap_node_t *array[0];
} heap_t;

enum {
    HEAP_CHECK_OK            = 0,
    HEAP_CHECK_ERR_NULL      = -1,
    HEAP_CHECK_ERR_SPACE     = -2,
    HEAP_CHECK_ERR_RANGE     = -3,
    HEAP_CHECK_ERR_SLOT0     = -4,
    HEAP_CHECK_ERR_NODE_NULL = -5,
    HEAP_CHECK_ERR_NODE_IDX  = -6,
    HEAP_CHECK_ERR_ORDER     = -7,
    HEAP_CHECK_ERR_TAIL_SLOT = -8 
};


int heap_create(heap_t **heap, uint32_t size);
int heap_free(heap_t *heap);
int heap_add(heap_t *heap, heap_node_t *node);
int heap_del(heap_t *heap, uint32_t position);
int heap_empty(heap_t *heap);
int heap_num(heap_t *heap);
heap_node_t *heap_min(heap_t *heap);

#ifdef __cplusplus
}
#endif

#endif

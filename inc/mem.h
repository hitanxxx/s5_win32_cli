#ifndef _MEM_H_INCLUDED_
#define _MEM_H_INCLUDED_

#ifdef __cplusplus
extern "C"
{
#endif

void *sys_alloc(int size);
void sys_free(void *addr);


char *mem_ver(void);
int mem_free(void *addr);
void *mem_alloc(int size);
int mem_exit(void);
int mem_init(void);


#ifdef __cplusplus
}
#endif

#endif

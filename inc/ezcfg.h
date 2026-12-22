#ifndef __EZCFG_H__
#define __EZCFG_H__

typedef struct ezcfg_t {
    char        auth_key[128];
    
    char        server_addr[128];
    uint16_t    server_port;

    char        local_addr[128];
    uint16_t    local_port;
} ezcfg;

extern ezcfg g_cfg;

int ezcfg_init(void);
#endif
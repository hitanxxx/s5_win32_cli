#include "common.h"

///#define NO_CFG	

#define DEF_AUTHKEY     "auth_for_tanx"
#define DEF_SERVADDR    "193.200.130.101"
#define DEF_SERVPORT    33524
#define DEF_LOCALADDR   "127.0.0.1"
#define DEF_LOCALPORT   49988


ezcfg g_cfg;

static void ezcfg_default(void) {
    strncpy(g_cfg.auth_key, DEF_AUTHKEY, sizeof(g_cfg.auth_key) - 1);

    strncpy(g_cfg.server_addr, DEF_SERVADDR, sizeof(g_cfg.server_addr) - 1);
    g_cfg.server_port = DEF_SERVPORT;

    strncpy(g_cfg.local_addr, DEF_LOCALADDR, sizeof(g_cfg.local_addr) - 1);
    g_cfg.local_port = DEF_LOCALPORT;
    return;
}

int ezcfg_init(void) {
    memset(&g_cfg, 0x0, sizeof(g_cfg));
    ezcfg_default();

#ifndef NO_CFG
    char fbuf[4096] = {0};
    FILE* ffp = fopen(".\\cfg.json", "r+");
    schk(ffp, return -1);
    fread(fbuf, 1, sizeof(fbuf) - 1, ffp);
    fclose(ffp);
    pdbg("%s\n", fbuf);

    cJSON *root = cJSON_Parse(fbuf);
    if (root) {
        cJSON *obj = NULL;

        obj = cJSON_GetObjectItem(root, "auth_key");
        if (cJSON_IsString(obj))
            strncpy(g_cfg.auth_key, cJSON_GetStringValue(obj), sizeof(g_cfg.auth_key) - 1);

        obj = cJSON_GetObjectItem(root, "server_addr");
        if (cJSON_IsString(obj))
            strncpy(g_cfg.server_addr, cJSON_GetStringValue(obj), sizeof(g_cfg.server_addr)-1);

        obj = cJSON_GetObjectItem(root, "server_port");
        if (cJSON_IsNumber(obj))
            g_cfg.server_port = (int)cJSON_GetNumberValue(obj);

        obj = cJSON_GetObjectItem(root, "local_addr");
        if (cJSON_IsString(obj))
            strncpy(g_cfg.local_addr, cJSON_GetStringValue(obj), sizeof(g_cfg.local_addr)-1);

        obj = cJSON_GetObjectItem(root, "local_port");
        if (cJSON_IsNumber(obj))
            g_cfg.local_port = (int)cJSON_GetNumberValue(obj);

        cJSON_Delete(root);
    } else {
        perr("ezcfg parse cfg err\n");
        return -1;
    }
#endif
    pdbg("--------------------------------------------------------\n");
    pdbg("system params\n");
    pdbg("server info: <%s:%d>\n", g_cfg.server_addr, g_cfg.server_port);
    pdbg("local info: <%s:%d>\n", g_cfg.local_addr, g_cfg.local_port);
    pdbg("authorization key: %s\n", g_cfg.auth_key);
    pdbg("--------------------------------------------------------\n");
    return 0;
}

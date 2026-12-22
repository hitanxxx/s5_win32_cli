#ifndef _TLS_TUNNEL_S_H_INCLUDED_
#define _TLS_TUNNEL_S_H_INCLUDED_

#ifdef __cplusplus
extern "C"
{
#endif

#define TLS_TMOUT 12 * 1000
#define TLS_METAN (4096 * 4)

/// @brief MG1 + MG2 + 1BYTE DATA LEN + DATA
#define TLS_AUTH_MG1    0xae
#define TLS_AUTH_MG2    0x86

typedef struct {
    uint8_t typ; /// work mode: (c:1)/(s:2)/(s screct:3)
    /// auth data
    uint8_t auth_data_all;
    uint8_t auth_data_recv;
    uint8_t auth_data[32];
    uint8_t auth_state; /// auth state

    /// tunnel use protocol
    int atyp;
    void *adata;

    con_t *cdown;
    con_t *cup;
    void *dns;

    uint8_t frecv_err_down : 1;
    uint8_t frecv_err_up : 1;
} tls_tunnel_session_t;


#ifdef __cplusplus
}
#endif
    
#endif

#include "common.h"
#include "tls_tunnel_c.h"
#include "tls_tunnel_s.h"


int tls_session_alloc(tls_tunnel_session_t **session) {
    tls_tunnel_session_t *alloc_session = mem_alloc(sizeof(tls_tunnel_session_t));
    if (alloc_session) {
        *session = alloc_session;
        return 0;
    }
    err("tls tunnel session alloc err\n");
    return -1;
}

void tls_session_free(void *data) {
    tls_tunnel_session_t *session = data;
    if (session) {
        if (session->adata) {
            mem_free(session->adata);
        }
        mem_free(session);
    }
    return;
}

static void tls_session_release(tls_tunnel_session_t *session) {
    if (session->cup) net_free(session->cup);
    if (session->cdown) net_free(session->cdown);
    return;
}

static void tls_session_timeout(ev_timer_t *timer) {
    con_t *c = ev_timer_userdata(timer);
    tls_tunnel_session_t *session = c->user_data;
    tls_session_release(session);
    return;
}

static int tls_tunnel_recv(con_t *c, meta_t *meta) {
    int recv_cnt = 0;
    while (meta_getfree(meta) > 0) {
        int recvn = c->recv(c, meta->last, meta_getfree(meta));
        if (recvn < 0) {
            if (recvn == -1) {
                return -1;
            } else if (recvn == -11) {
                return -11;
            }
            break;
        }
        meta->last += recvn;
        recv_cnt += recvn;
    }
    return recv_cnt;
}

static int tls_tunnel_send(con_t *c, meta_t *meta) {
    int send_cnt = 0;
    while (meta_getlen(meta) > 0) {
        int sendn = c->send(c, meta->pos, meta_getlen(meta));
        if (sendn < 0) {
            if (sendn == -11) {
                return -11;
            } else if (sendn == -1) {
                return -1;
            }
        }
        meta->pos += sendn;
        send_cnt += sendn;
    }
    return send_cnt;
}

static int tls_tunnel_down2up_recv_priority(con_t *c) {
    tls_tunnel_session_t *session = c->user_data;
    con_t *cdown = session->cdown;
    con_t *cup = session->cup;
    int ret = 0;

    net_timer_add(cdown, tls_session_timeout, TLS_TMOUT);
    net_timer_add(cup, tls_session_timeout, TLS_TMOUT);

    for (;;) {
        ret = tls_tunnel_recv(cdown, cdown->meta);
        if (ret == -1) {
            session->frecv_err_down = 1;
            if (meta_getlen(cdown->meta) < 1) {
                tls_session_release(session);
                return -1;
            }
        } else if (ret == -11) {
            if (meta_getlen(cdown->meta) < 1) {
                net_ev_clr(cup, EV_W);
                net_ev_add(cdown, EV_R);
                return -11;
            }
        }

        ret = tls_tunnel_send(cup, cdown->meta);
        if (ret == -1) {
            tls_session_release(session);
            return -1;
        } else if (ret == -11) {
            net_ev_add(cup, EV_W);
            net_ev_clr(cdown, EV_R);
            return -11;
        }

        if (session->frecv_err_down) {
            tls_session_release(session);
            return -1;
        }
        meta_clr(cdown->meta);
    }
    return 0;
}

static int tls_tunnel_down2up_send_priority(con_t *c) {
    tls_tunnel_session_t *session = c->user_data;
    con_t *cdown = session->cdown;
    con_t *cup = session->cup;
    int ret = 0;

    net_timer_add(cdown, tls_session_timeout, TLS_TMOUT);
    net_timer_add(cup, tls_session_timeout, TLS_TMOUT);

    for (;;) {
        ret = tls_tunnel_send(cup, cdown->meta);
        if (ret == -1) {
            tls_session_release(session);
            return -1;
        } else if (ret == -11) {
            net_ev_add(cup, EV_W);
            net_ev_clr(cdown, EV_R);
            return -11;
        }

        if (session->frecv_err_down) {
            tls_session_release(session);
            return -1;
        }
        meta_clr(cdown->meta);

        ret = tls_tunnel_recv(cdown, cdown->meta);
        if (ret == -1) {
            session->frecv_err_down = 1;
            if (meta_getlen(cdown->meta) < 1) {
                tls_session_release(session);
                return -1;
            }
        } else if (ret == -11) {
            if (meta_getlen(cdown->meta) < 1) {
                net_ev_clr(cup, EV_W);
                net_ev_add(cdown, EV_R);
                return -11;
            }
        }
    }
    return 0;
}

static int tls_tunnel_up2down_recv_priority(con_t *c) {
    tls_tunnel_session_t *session = c->user_data;
    con_t *cdown = session->cdown;
    con_t *cup = session->cup;
    int ret = 0;

    net_timer_add(cup, tls_session_timeout, TLS_TMOUT);
    net_timer_add(cdown, tls_session_timeout, TLS_TMOUT);

    for (;;) {
        ret = tls_tunnel_recv(cup, cup->meta);
        if (ret == -1) {
            session->frecv_err_up = 1;
            if (meta_getlen(cup->meta) < 1) {
                tls_session_release(session);
                return -1;
            }
        } else if (ret == -11) {
            if (meta_getlen(cup->meta) < 1) {
                net_ev_clr(cdown, EV_W);
                net_ev_add(cup, EV_R);
                return -11;
            }
        }

        ret = tls_tunnel_send(cdown, cup->meta);
        if (ret == -1) {
            tls_session_release(session);
            return -1;
        } else if (ret == -11) {
            net_ev_add(cdown, EV_W);
            net_ev_clr(cup, EV_R);
            return -11;
        }

        if (session->frecv_err_up) {
            tls_session_release(session);
            return -1;
        }
        meta_clr(cup->meta);
    }
    return 0;
}

static int tls_tunnel_up2down_send_priority(con_t *c) {
    tls_tunnel_session_t *session = c->user_data;
    con_t *cdown = session->cdown;
    con_t *cup = session->cup;
    int ret = 0;

    net_timer_add(cup, tls_session_timeout, TLS_TMOUT);
    net_timer_add(cdown, tls_session_timeout, TLS_TMOUT);

    for (;;) {
        ret = tls_tunnel_send(cdown, cup->meta);
        if (ret == -1) {
            tls_session_release(session);
            return -1;
        } else if (ret == -11) {
            net_ev_add(cdown, EV_W);
            net_ev_clr(cup, EV_R);
            return -11;
        }

        if (session->frecv_err_up) {
            tls_session_release(session);
            return -1;
        }
        meta_clr(cup->meta);

        ret = tls_tunnel_recv(cup, cup->meta);
        if (ret == -1) {
            session->frecv_err_up = 1;
            if (meta_getlen(cup->meta) < 1) {
                tls_session_release(session);
                return -1;
            }
        } else if (ret == -11) {
            if (meta_getlen(cup->meta) < 1) {
                net_ev_clr(cdown, EV_W);
                net_ev_add(cup, EV_R);
                return -11;
            }
        }
    }
    return 0;
}

int tls_tunnel_transport(con_t *c) {
    tls_tunnel_session_t *session = c->user_data;
    con_t *cdown = session->cdown;
    con_t *cup = session->cup;

    if (!cdown->meta) {
        if (0 != meta_alloc(&cdown->meta, TLS_METAN)) {
            err("tls tunnel. cdown meta alloc err.\n");
            tls_session_release(session);
            return -1;
        }
    }
    if (!cup->meta) {
        if (0 != meta_alloc(&cup->meta, TLS_METAN)) {
            err("tls tunnel. cup meta alloc err,\n");
            tls_session_release(session);
            return -1;
        }
    }
    /// only clear up meta in here. because local run in here too.
    /// local(down) mabey recv some data.
    meta_clr(cup->meta);

    cdown->read_cb = tls_tunnel_down2up_recv_priority;
    cup->write_cb = tls_tunnel_down2up_send_priority;

    cup->read_cb = tls_tunnel_up2down_recv_priority;
    cdown->write_cb = tls_tunnel_up2down_send_priority;

    net_ev_set(cdown, EV_R);
    net_ev_set(cup, EV_R);

    if (meta_getlen(cdown->meta) > 0) {
        return cup->write_cb(cup);
    } else {
        return cdown->read_cb(cdown);
    }
}

static int tls_tunnel_c_recv_in_cache(con_t *cdown) {
    /// cache read data
    tls_tunnel_session_t *session = cdown->user_data;
    meta_t *meta = cdown->meta;
    int readn = 0;

    for (;;) {
        if (meta_getfree(meta) < 1) {
            err("tls tunnel. cdown recv in cache too much.\n");
            tls_session_release(session);
            return -1;
        }

        /// cache read data
        readn = cdown->recv(cdown, meta->last, meta_getfree(meta));
        if (readn < 0) {
            if (readn == -11) {
                return -11;
            }
            ///do not print the error message.
            ///handle them silently
            ///err("tls tunnel. cdown recv in cache err\n");
            tls_session_release(session);
            return -1;
        }
        meta->last += readn;
        
        if (meta_getfree(meta) < 1) {
            err("tls tunnel. cdown meta cache full.\n");
            tls_session_release(session);
            return -1;
        }
    }
}

static int tls_tunnel_c_auth_send(con_t *cup) {
    tls_tunnel_session_t *session = cup->user_data;
    meta_t *meta = cup->meta;

    int sendn = cup->send_chain(cup, meta);
    if (sendn < 0) {
        if (sendn == -11) {
            net_timer_add(cup, tls_session_timeout, TLS_TMOUT);
            return -11;
        }
        err("tls tunnel. auth req send err.\n");
        tls_session_release(session);
        return -1;
    }

    net_timer_del(cup);
    meta_clr(meta);

    session->cdown->read_cb = tls_tunnel_transport;
    session->cdown->write_cb = NULL;
    return session->cdown->read_cb(session->cdown);
}

static int tls_tunnel_c_auth_build(con_t *cup) {
    tls_tunnel_session_t *session = cup->user_data;
    if (!cup->meta) {
        if (0 != meta_alloc(&cup->meta, TLS_METAN)) {
            err("tls tunnel. cup meta alloc err.\n");
            tls_session_release(session);
            return -1;
        }
    }
    meta_t *meta = cup->meta;

    ///build auth req
    meta_clr(meta);
    meta_pnum(meta, TLS_AUTH_MG1);
    meta_pnum(meta, TLS_AUTH_MG2);
    meta_pnum(meta, (char)strlen(g_cfg.auth_key));
    meta_pdata(meta, g_cfg.auth_key, (int)strlen(g_cfg.auth_key));
    
    cup->read_cb = NULL;
    cup->write_cb = tls_tunnel_c_auth_send;
    return cup->write_cb(cup);
}

static int tls_tunnel_c_connect_ssl(con_t *cup) {
    tls_tunnel_session_t *session = cup->user_data;
    if (!cup->ssl) {
        if (0 != net_ssl_create(cup, L_SSL_CLIENT)) {
            err("tls tunnel. ssl create err.\n");
            tls_session_release(session);
            return -1;
        }
    }
    if (net_ssl_check_handshake_err(cup)) {
        err("tls tunnel. ssl handshake err.\n");
        tls_session_release(session);
        return -1;
    }
    if (!net_ssl_check_handshaked(cup)) {
        int rc = net_ssl_handshake(cup);
        if (rc < 0) {
            if (rc == -11) {
                net_timer_add(cup, tls_session_timeout, TLS_TMOUT);
                return -11;
            }
            err("tls tunnel. ssl handshake err.\n");
            tls_session_release(session);
            return -1;
        }
    }
    cup->read_cb = NULL;
    cup->write_cb = tls_tunnel_c_auth_build;
    return cup->write_cb(cup);
}

static int tls_tunnel_c_connect_chk(con_t *cup) {
    tls_tunnel_session_t *session = cup->user_data;

    net_timer_del(cup);
    if (cup->fwin_connect_err) {
        err("tls tunnel. cup connect err.\n");
        tls_session_release(session);
        return -1;
    }
    cup->read_cb = NULL;
    cup->write_cb = tls_tunnel_c_connect_ssl;
    return cup->write_cb(cup);
}

static inline int tls_tunnel_s_addr(struct sockaddr_in* addr) {
    addr->sin_family = AF_INET;
    addr->sin_port = htons(g_cfg.server_port);
    addr->sin_addr.s_addr = inet_addr(g_cfg.server_addr);
    return ((addr->sin_addr.s_addr == INADDR_NONE) ? -1 : 0);
}

int tls_tunnel_c_accept(con_t *cdown) {
    net_timer_del(cdown);
    if (!cdown->meta) {
        if (0 != meta_alloc(&cdown->meta, TLS_METAN)) {
            err("tls tunnel. alloc down meta err.\n");
            net_free(cdown);
            return -1;
        }
    }
    
    tls_tunnel_session_t *session = NULL;
    if (0 != tls_session_alloc(&session)) {
        err("tls tunnel. session alloc err.\n");
        net_free(cdown);
        return -1;
    }
    session->cdown = cdown;
    cdown->user_data = session;
    cdown->free_user_data = tls_session_free;
    cdown->read_cb = tls_tunnel_c_recv_in_cache;
    cdown->write_cb = NULL;

    if (0 != net_alloc(&session->cup)) {
        err("tls tunnel. session cup alloc err.\n");
        net_free(cdown);
        return -1;
    }
    session->cup->user_data = session;
    session->cup->free_user_data = NULL;
    session->cup->read_cb = tls_tunnel_c_connect_chk;
    session->cup->write_cb = tls_tunnel_c_connect_chk;

    tls_tunnel_s_addr(&session->cup->addr);
    int rc = net_connect(session->cup, NULL, 1);
    if (rc < 0) {
        if (rc == -11) {
            net_timer_add(session->cup, tls_session_timeout, TLS_TMOUT);
            return -11;
        } else {
            err("tls tunnel. cup connect err.\n");
            tls_session_release(session);
            return -1;
        }
    }
    return cdown->read_cb(cdown);
}

int tls_tunnel_c_init(void) { 
    struct sockaddr_in addr;
    memset(&addr, 0x0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_cfg.local_port);
    inet_pton(AF_INET, g_cfg.local_addr, &addr.sin_addr);

    net_listen(tls_tunnel_c_accept, &addr, 0);
    return 0;
}
int tls_tunnel_c_exit(void) { return 0; }



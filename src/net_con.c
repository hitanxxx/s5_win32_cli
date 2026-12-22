#include "common.h"
#include "net_event.h"
#include "net_event_timer.h"
#include "net_ssl.h"

static queue_t queue_idle;
static queue_t queue_listen;

static int net_io_recv_udp(con_t *c, uint8_t *buf, uint32_t bufn) {
    socklen_t socklen = sizeof(struct sockaddr);
    struct sockaddr_in addr = {0};

    schk(c != NULL, return -1);
    schk(buf != NULL, return -1);
    schk(bufn > 0, return -1);

    for (;;) {
        int recvd = recvfrom(c->fd, (char*)buf, bufn, 0, (struct sockaddr *)&addr, &socklen);
        if (recvd <= 0) {
            if (recvd == 0) {
                return 0;
            } else {
                if (WSAGetLastError() == WSAEWOULDBLOCK) {
                    return -11;
                } else {
                    return -1;
                }
            }
        }
        return recvd;
    };
}

static int net_io_send_udp(con_t *c, uint8_t *buf, uint32_t bufn) {
    socklen_t socklen = sizeof(struct sockaddr);

    schk(c != NULL, return -1);
    schk(buf != NULL, return -1);
    schk(bufn > 0, return -1);

    for (;;) {
        int sendn = sendto(c->fd, (char*)buf, bufn, 0, (struct sockaddr *)&c->addr, socklen);
        if (sendn < 0) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) {
                return -11;
            } else {
                return -1;
            }
        }
        return sendn;
    };
}

static int net_io_recv(con_t *c, uint8_t *buf, uint32_t bufn) {
    int rc;
    schk(buf != NULL, return -1);
    schk(c != NULL, return -1);
    schk(bufn > 0, return -1);

    for (;;) {
        rc = recv(c->fd, (char*)buf, bufn, 0);
        if (rc <= 0) {
            if (rc == 0) {
                ///err("peer closed\n");
                return -1;
            } else {
                int err = WSAGetLastError();
                if (err == WSAEWOULDBLOCK) {
                    return -11;
                } else {
                    if (err == WSAECONNRESET || err == WSAECONNABORTED ||
                        err == WSAENETRESET) {
                        ///WSAECONNRESET : 10054
                        ///WSAECONNABORTED : 10053
                        ///WSAENETRESET : 10052
                        ///do not print the error message
                        return -1;
                    } 
                    err("recv failed. [%d]\n", WSAGetLastError());
                    return -1;
                }
            }
        }
        return rc;
    };
}

static int net_io_send(con_t *c, uint8_t *buf, uint32_t bufn) {
    int rc;

    schk(c != NULL, return -1);
    schk(buf != NULL, return -1);
    schk(bufn > 0, return -1);

    for (;;) {
        rc = send(c->fd, (char*)buf, bufn, 0);
        if (rc < 0) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) {
                return -11;
            } else {
                err("send failed. [%d]\n", WSAGetLastError());
                return -1;
            }
        }
        return rc;
    };
}

static int net_io_send_chain(con_t *c, meta_t *head) {
    schk(c != NULL, return -1);
    schk(head != NULL, return -1);

    for (;;) {
        meta_t *n = head;
        while (n) {
            if (meta_getlen(n) > 0) {
                break;
            }
            n = n->next;
        }
        if (!n) {
            return 1;
        }
        int sendn = net_io_send(c, n->pos, meta_getlen(n));
        if (sendn < 0) {
            if (-11 == sendn) {
                return -11;
            }
            return -1;
        }
        n->pos += sendn;
    }
}

int net_socket_nbio(SOCKET fd) {
    unsigned long nb = 1;
    return ioctlsocket(fd, FIONBIO, &nb);
}

int net_socket_reuseport(SOCKET fd) { return 0; }

int net_socket_reuseaddr(SOCKET fd) {
    int flag = 1;
    return setsockopt(fd, SOL_SOCKET, SO_REUSEADDR,
        (const void *)&flag, sizeof(int));
}

int net_socket_fastopen(SOCKET fd) { return 0; }

int net_socket_nodelay(SOCKET fd) {
    int flag = 1;
    return setsockopt(fd, IPPROTO_TCP, TCP_NODELAY,
        (const void *)&flag, sizeof(int));
}

int net_connect_chk(con_t *c) {
    int errcode = 0;
    socklen_t errn = sizeof(int);
    schk(0 == getsockopt(c->fd, SOL_SOCKET, SO_ERROR, (void *)&errcode, &errn), return -1);
    if (errcode != 0) {
        err("net socket detect error. [%d] [%s]\n", errcode, strerror(errcode));
        return -1;
    }
    return 0;
}

int net_connect(con_t *c, struct sockaddr_in *addr, uint8_t ftcp) {
    SOCKET fd = socket(AF_INET, ftcp ? SOCK_STREAM : SOCK_DGRAM, 0);
    schk(fd != INVALID_SOCKET, return -1);
    schk(net_socket_nbio(fd) == 0, {
        closesocket(fd);
        return -1;
    });
    schk(net_socket_reuseaddr(fd) == 0, {
        closesocket(fd);
        return -1;
    });
    if (ftcp) {
        schk(net_socket_fastopen(fd) == 0, {
            closesocket(fd);
            return -1;
        });
        schk(net_socket_nodelay(fd) == 0, {
            closesocket(fd);
            return -1;
        });
    }
    
    c->fd = fd;
    if (addr) memcpy(&c->addr, addr, sizeof(c->addr));
    if (ftcp) {
        c->send = net_io_send;
        c->recv = net_io_recv;
        c->send_chain = net_io_send_chain;
    } else {
        c->send = net_io_send_udp;
        c->recv = net_io_recv_udp;
        return 0;
    }

    uint32_t mask = EV_CONNECT;
    if (c->read_cb) mask |= EV_R;
    if (c->write_cb) mask |= EV_W;
    if (!mask) {
        err("net connect. but read and write cb all empty\n");
        return -1;
    }
    net_ev_set(c, mask);
    
    int rc = connect(fd, (struct sockaddr *)&c->addr, sizeof(struct sockaddr_in));
    if (rc != 0) {
        if (WSAGetLastError() == WSAEWOULDBLOCK) {
            return -11;
        }
        err("connect failed, [%d]\n", WSAGetLastError());
        return -1;
    }
    return 0;
}

static int net_accept(con_t *c) {
    for (;;) {
        struct sockaddr_in caddr;
        socklen_t caddrn = sizeof(struct sockaddr_in);
        memset(&caddr, 0x0, caddrn);
        
        SOCKET new_fd = accept(c->fd, (struct sockaddr *)&caddr, &caddrn);
        if (INVALID_SOCKET == new_fd) {
            if (WSAGetLastError() == WSAEWOULDBLOCK) {
                return -11;
            }
            err("accept failed, [%d]\n", WSAGetLastError());
            return -1;
        }
        schk(net_socket_nbio(new_fd) == 0, {
            closesocket(new_fd);
            return -1;
        });
        schk(net_socket_nodelay(new_fd) == 0, {
            closesocket(new_fd);
            return -1;
        });
        schk(net_socket_fastopen(new_fd) == 0, {
            closesocket(new_fd);
            return -1;
        });
        con_t *new_con = NULL;
        schk(net_alloc(&new_con) != -1, {
            closesocket(new_fd);
            return -1;
        });
        memcpy(&new_con->addr, &caddr, caddrn);
        new_con->fd = new_fd;
        new_con->recv = net_io_recv;
        new_con->send = net_io_send;
        new_con->send_chain = net_io_send_chain;
        new_con->fssl = c->fssl;

        new_con->read_cb = (net_ev_cb)c->accept_cb;
        new_con->write_cb = NULL;
        net_ev_set(new_con, EV_R);
        schk(0 == net_timer_add(new_con, net_free_timeout, NET_TMOUT), return -1);
    }
    return 0;
}

int net_listen(net_ev_cb cb, struct sockaddr_in *addr, uint8_t fssl) {
    con_t *c = NULL;
    do {
        schk(0 == net_alloc(&c), break);
    
        c->fd = socket(AF_INET, SOCK_STREAM, 0);
        schk(c->fd != INVALID_SOCKET, break);
        schk(net_socket_nbio(c->fd) == 0, break);
        schk(net_socket_reuseaddr(c->fd) == 0, break);
        schk(net_socket_reuseport(c->fd) == 0, break);
        schk(net_socket_fastopen(c->fd) == 0, break);
        schk(net_socket_nodelay(c->fd) == 0, break);

        schk(0 == bind(c->fd, (struct sockaddr *)addr, sizeof(struct sockaddr_in)), break);
        schk(0 == listen(c->fd, SOMAXCONN), break);

        c->accept_cb = cb;
        c->read_cb = net_accept;
        c->write_cb = NULL;
        c->user_data = NULL;
        c->free_user_data = NULL;
        c->fssl = (fssl ? 1 : 0);
        net_ev_set(c, EV_R);

        queue_insert_tail(&queue_listen, &c->queue);
        return 0;
    } while (0);

    if (c) net_free(c);
    return 0;
}

void net_free_thorough(con_t* c) {
    if (c->timer) {
        ev_timer_del(c->timer);
        mem_free(c->timer);
        c->timer = NULL;
    }
    
    if (c->fd != INVALID_SOCKET) {
        if (c->ev) net_ev_set(c, EV_NONE);
        closesocket(c->fd);
        c->fd = INVALID_SOCKET;
    }

    if (c->ev) {
        ev_free(c->ev);
        c->ev = NULL;
    }

    if (c->meta) {
        meta_free(c->meta);
        c->meta = NULL;
    }

    if (c->user_data && c->free_user_data) {
        c->free_user_data(c->user_data);
    }

    if (c->ssl) {
        SSL_free(c->ssl->con);
        mem_free(c->ssl);
        c->ssl = NULL;
    }
    mem_free(c);
    return;
}

void net_free_timeout(ev_timer_t *timer) {
    con_t *c = ev_timer_userdata(timer);
    net_free(c);
}

int net_free(con_t *c) {
    if (!c->fclosing) {
        c->fclosing = 1;
        queue_insert_tail(&queue_idle, &c->queue);
    }
    return 0;
}

int net_alloc(con_t **c) {
    con_t *new_con = mem_alloc(sizeof(con_t));
    schk(new_con, return -1);
    new_con->fd = INVALID_SOCKET;
    do {
        schk(0 == ev_alloc(&new_con->ev), break);
        new_con->ev->data = new_con;
        *c = new_con;
        return 0;
    } while (0);

    ///net_free_internal(new_con);
    return -1;
}

int net_init(void) {
    queue_init(&queue_idle);
    queue_init(&queue_listen);

    ev_timer_init();
    ev_init();
    net_ssl_init();

    return 0;
}

int net_exit(void) {
    ///clear queue after all event process finish
    if (!queue_empty(&queue_idle)) {
        queue_t *n = NULL;
        queue_t *q = queue_head(&queue_idle);
        while (q != queue_tail(&queue_idle)) {
            n = queue_next(q);
            
            con_t *c = ptr_get_struct(q, con_t, queue);
            if (c->ssl) net_ssl_close_no_wait(c);
            queue_remove(q);
            net_free_thorough(c);
            
            q = n;
        }
    }

    if (!queue_empty(&queue_listen)) {
        queue_t *n = NULL;
        queue_t *q = queue_head(&queue_listen);
        while (q != queue_tail(&queue_listen)) {
            n = queue_next(q);

            con_t *c = ptr_get_struct(q, con_t, queue);
            if (c->ssl) net_ssl_close_no_wait(c);
            queue_remove(q);
            net_free_thorough(c);

            q = n;
        }
    }

    net_ssl_exit();
    ev_exit();
    ev_timer_exit();
    return 0;
}

void net_ev_loop(void) {
    ev_loop();

    ///clear queue after all event process finish
    if (!queue_empty(&queue_idle)) {
        queue_t *n = NULL;
        queue_t *q = queue_head(&queue_idle);
        while (q != queue_tail(&queue_idle)) {
            n = queue_next(q);

            con_t *c = ptr_get_struct(q, con_t ,queue);
            if (c->ssl) net_ssl_close_no_wait(c);
            queue_remove(q);
            net_free_thorough(c);
            
            q = n;
        }
    }
    return;
}

void net_ev_set_through(con_t *c, uint32_t mask) {
    ev_opt(c->ev, c->fd, mask);
    return;
}

void net_ev_set(con_t *c, uint32_t new_mask) {
    c->ev->mask_want = new_mask;
    ev_opt(c->ev, c->fd, new_mask);
    return;
}

void net_ev_add(con_t *c, uint32_t mask) { net_ev_set(c, c->ev->mask_want | mask); }
void net_ev_clr(con_t *c, uint32_t mask) { net_ev_set(c, c->ev->mask_want & ~mask); }

int net_timer_add(con_t *c, net_timer_cb cb, uint64_t delay_ms) {
    if (!c->timer) {
        c->timer = mem_alloc(sizeof(ev_timer_t));
        if (!c->timer) {
            err("net timer mem_alloc err. [%d]\n", errno);
            return -1;
        }
    }
    c->timer->f_once = 1;
    return ev_timer_add(c->timer, cb, c, delay_ms);
}

int net_timer_del(con_t *c) {
    if (c->timer) {
        return ev_timer_del(c->timer);
    }
    return 0;
}

ev_timer_t *ev_timer_alloc(net_timer_cb cb, void *data, uint64_t delay_ms) {
    ev_timer_t *timer = mem_alloc(sizeof(ev_timer_t));
    schk(timer, return NULL);

    schk(0 == ev_timer_add(timer, cb, data, delay_ms), {
        mem_free(timer);
        return NULL;
    })
    return timer;
}

void ev_timer_free(ev_timer_t *timer) {
    ev_timer_del(timer);
    mem_free(timer);
}

void *ev_timer_userdata(ev_timer_t *timer) {
    return timer->user_data;
}



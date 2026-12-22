#include <common.h>

static char fquit = 0;

static BOOL WINAPI signal_handler(DWORD typ) {
    switch (typ) {
        case CTRL_BREAK_EVENT:
            exit(-1);
            return TRUE;
        case CTRL_C_EVENT:
            dbg("irq by ctrl+c, exiting...\n");
            fquit = 1;
            return TRUE;
        case CTRL_CLOSE_EVENT:
            dbg("irq by closesocket terminal, exiting...\n");
            fquit = 1;
            return TRUE;
        case CTRL_LOGOFF_EVENT:
            dbg("irq by user logoff. force quit\n");
            return FALSE;
        case CTRL_SHUTDOWN_EVENT:
            dbg("irq by signal. exiting...\n");
            return FALSE;
        default:
            return FALSE;
    }
}

int main(int argc, char** argv) {
    int ret = -1;
    pdbg("s5 ver: %s%s\n", __DATE__, __TIME__);
    pdbg("OpenSSL ver: %s\n", OPENSSL_VERSION_TEXT);

    do {
        WSADATA wsaData;
        schk(0 == WSAStartup(MAKEWORD(2, 2), &wsaData), break);
        schk(TRUE == SetConsoleCtrlHandler(signal_handler, TRUE), break);
        systime_update();

        schk(0 == ezcfg_init(), break);
        schk(0 == mem_init(), break);
        schk(0 == net_init(), break);
        schk(0 == tls_tunnel_c_init(), break);

        for (;;) {
            if (fquit)
                break;
            net_ev_loop();
        }

        schk(0 == tls_tunnel_c_exit(), break);
        schk(0 == net_exit(), break);
        schk(0 == mem_exit(), break);
        schk(0 == log_end(), break);
        WSACleanup();

        ret = 0;
    } while (0);

    (void)getchar();
    return ret;
}
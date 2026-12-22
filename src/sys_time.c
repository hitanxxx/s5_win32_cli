#include "common.h"

static char time_str_log[128] = {0};

char *systime_log(void) { return time_str_log; }

uint64_t systime_msec(void) { 
    LARGE_INTEGER counter, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    return (counter.QuadPart * 1000) / freq.QuadPart;
}

int systime_update(void) {
    
    SYSTEMTIME st;
    GetLocalTime(&st);
    sprintf(time_str_log, "%04d-%02d-%02d %02d:%02d:%02d.%03d", st.wYear,
            st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            st.wMilliseconds);

    return 0;
}

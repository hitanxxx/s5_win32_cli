#include "common.h"

typedef struct  {
    int     log_fd_main;
    int     log_fd_access;
} log_mgr_t;

log_mgr_t log_ctx = {0};
static char *levels[] = {"[err]", "[dbg]", "[inf]"};

static int log_format_prefix(log_content_t *ctx) {
    size_t remaining = ctx->last - ctx->pos;
    int ret = snprintf(ctx->pos, remaining - 1, "%s %s <%s:%d> ",
                        levels[ctx->level], systime_log(), ctx->func, ctx->line);
    if (ret > 0) {
        size_t written = (size_t)ret < remaining ? (size_t)ret : remaining - 1;
        ctx->pos += written;
    }
    return 0;
}

static int log_format_text(log_content_t *ctx) {
    size_t remaining = ctx->last - ctx->pos;
    int ret = vsnprintf(ctx->pos, remaining - 1, ctx->args, ctx->args_list);
    if (ret > 0) {
        size_t written = (size_t)ret < remaining ? (size_t)ret : remaining - 1;
        ctx->pos += written;
    }
    return 0;
}

static int log_write(int fd, char *str, uint32_t strn) {
    if (fd >= 0) {
        int ret = _write(fd, str, strn);
        return (ret == -1 ? -1 : 0);
    }
    return 0;
}

static int log_write_stdout(char *str, int32_t strn) {
    return log_write(1, str, strn);
}
static int log_write_file_main(char *str, int32_t strn) { return 0; }
static int log_write_file_access(char *str, int32_t strn) { return 0; }

int log_print(int id, int level, const char *func, int line, const char *str, ...) {
    log_content_t ctx;
    char buffer[LOG_TEXT_LENGTH] = {0};

    if (level >= LOG_LEVEL_ERROR) {
        memset(&ctx, 0, sizeof(log_content_t));
        
        ctx.id          = id;
        ctx.level       = level;
        ctx.pos         = buffer;
        ctx.last        = buffer + LOG_TEXT_LENGTH;
        ctx.line        = line;
        ctx.args        = str;
        ctx.func        = func;

        va_start(ctx.args_list, str);
        log_format_prefix(&ctx);
        log_format_text(&ctx);
        va_end(ctx.args_list);
        
        log_write_stdout(buffer, (int)(ctx.pos - buffer));
        if (id == LOG_ID_MAIN)
            log_write_file_main(buffer, (int)(ctx.pos - buffer));
        if (id == LOG_ID_ACCESS)
            log_write_file_access(buffer, (int)(ctx.pos - buffer));
    }
    return 0;
}

int log_init(void) { return 0; }
int log_end(void) { return 0; }


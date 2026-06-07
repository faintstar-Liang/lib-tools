#ifndef LT_PROC_H
#define LT_PROC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_PROC_MAX_PROCESSES 512
#define LT_PROC_TEXT_LEN 128
#define LT_PROC_LONG_TEXT_LEN 512

typedef struct lt_proc_info {
    int pid;
    int ppid;
    uid_t uid;
    char state;
    char comm[LT_PROC_TEXT_LEN];
    char cmdline[LT_PROC_LONG_TEXT_LEN];
    uint64_t threads;
    uint64_t fd_count;
    uint64_t utime;
    uint64_t stime;
    uint64_t vsize_bytes;
    uint64_t rss_bytes;
    uint64_t read_bytes;
    uint64_t write_bytes;
    int oom_score;
    char cgroup[LT_PROC_LONG_TEXT_LEN];
} lt_proc_info_t;

typedef enum lt_proc_sort {
    LT_PROC_SORT_CPU = 0,
    LT_PROC_SORT_MEM = 1,
    LT_PROC_SORT_IO = 2,
    LT_PROC_SORT_FD = 3,
    LT_PROC_SORT_PID = 4
} lt_proc_sort_t;

LT_API const char *lt_proc_sort_name(lt_proc_sort_t sort);
LT_API lt_proc_sort_t lt_proc_parse_sort(const char *text);
LT_API int lt_proc_parse_stat(const char *text, lt_proc_info_t *proc);
LT_API int lt_proc_parse_status(const char *text, lt_proc_info_t *proc);
LT_API int lt_proc_parse_io(const char *text, lt_proc_info_t *proc);
LT_API int lt_proc_parse_cgroup(const char *text, lt_proc_info_t *proc);
LT_API int lt_proc_read_pid(int pid, lt_proc_info_t *out_proc);
LT_API int lt_proc_list(lt_proc_info_t *out_procs, size_t max_procs, size_t *out_count);
LT_API void lt_proc_sort(lt_proc_info_t *procs, size_t count, lt_proc_sort_t sort);

#ifdef __cplusplus
}
#endif

#endif

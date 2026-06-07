#ifndef LT_HOST_H
#define LT_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/export.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LT_HOST_MAX_DISKS 64
#define LT_HOST_MAX_FILESYSTEMS 64
#define LT_HOST_MAX_SENSORS 64
#define LT_HOST_TEXT_LEN 128
#define LT_HOST_LONG_TEXT_LEN 512

typedef struct lt_host_cpu_times {
    uint64_t user;
    uint64_t nice;
    uint64_t system;
    uint64_t idle;
    uint64_t iowait;
    uint64_t irq;
    uint64_t softirq;
    uint64_t steal;
    uint64_t guest;
    uint64_t guest_nice;
} lt_host_cpu_times_t;

typedef struct lt_host_mem {
    uint64_t mem_total_kb;
    uint64_t mem_free_kb;
    uint64_t mem_available_kb;
    uint64_t buffers_kb;
    uint64_t cached_kb;
    uint64_t swap_total_kb;
    uint64_t swap_free_kb;
    uint64_t dirty_kb;
    uint64_t slab_kb;
    uint64_t commit_limit_kb;
    uint64_t committed_as_kb;
} lt_host_mem_t;

typedef struct lt_host_load {
    double load1;
    double load5;
    double load15;
    uint64_t runnable;
    uint64_t total_threads;
    uint64_t last_pid;
} lt_host_load_t;

typedef struct lt_host_uptime {
    double uptime_seconds;
    double idle_seconds;
} lt_host_uptime_t;

typedef struct lt_host_vmstat {
    uint64_t pgfault;
    uint64_t pgmajfault;
    uint64_t pswpin;
    uint64_t pswpout;
    uint64_t ctxt;
    uint64_t processes;
    uint64_t procs_running;
    uint64_t procs_blocked;
} lt_host_vmstat_t;

typedef struct lt_host_disk {
    char name[LT_HOST_TEXT_LEN];
    uint64_t reads_completed;
    uint64_t read_sectors;
    uint64_t read_time_ms;
    uint64_t writes_completed;
    uint64_t write_sectors;
    uint64_t write_time_ms;
    uint64_t io_time_ms;
} lt_host_disk_t;

typedef struct lt_host_filesystem {
    char source[LT_HOST_LONG_TEXT_LEN];
    char target[LT_HOST_LONG_TEXT_LEN];
    char fstype[LT_HOST_TEXT_LEN];
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint64_t available_bytes;
    uint64_t files;
    uint64_t files_free;
} lt_host_filesystem_t;

typedef struct lt_host_pressure {
    bool available;
    double some_avg10;
    double some_avg60;
    double some_avg300;
    uint64_t some_total_us;
    double full_avg10;
    double full_avg60;
    double full_avg300;
    uint64_t full_total_us;
} lt_host_pressure_t;

typedef struct lt_host_file_nr {
    bool available;
    uint64_t allocated;
    uint64_t unused;
    uint64_t max;
} lt_host_file_nr_t;

typedef struct lt_host_sensor {
    char name[LT_HOST_TEXT_LEN];
    char kind[LT_HOST_TEXT_LEN];
    char unit[LT_HOST_TEXT_LEN];
    double value;
} lt_host_sensor_t;

typedef struct lt_host_info {
    char hostname[LT_HOST_TEXT_LEN];
    char kernel[LT_HOST_TEXT_LEN];
    char machine[LT_HOST_TEXT_LEN];
    char os_pretty[LT_HOST_LONG_TEXT_LEN];
} lt_host_info_t;

typedef struct lt_host_snapshot {
    int64_t time_ms;
    lt_host_info_t info;
    lt_host_cpu_times_t cpu;
    uint32_t cpu_count;
    lt_host_mem_t mem;
    lt_host_load_t load;
    lt_host_uptime_t uptime;
    lt_host_vmstat_t vmstat;
    lt_host_disk_t disks[LT_HOST_MAX_DISKS];
    size_t disk_count;
    lt_host_filesystem_t filesystems[LT_HOST_MAX_FILESYSTEMS];
    size_t filesystem_count;
    lt_host_pressure_t cpu_pressure;
    lt_host_pressure_t memory_pressure;
    lt_host_pressure_t io_pressure;
    lt_host_file_nr_t file_nr;
    uint64_t entropy_available_bits;
    bool entropy_available;
    lt_host_sensor_t sensors[LT_HOST_MAX_SENSORS];
    size_t sensor_count;
} lt_host_snapshot_t;

LT_API void lt_host_snapshot_init(lt_host_snapshot_t *snapshot);
LT_API uint64_t lt_host_cpu_total(const lt_host_cpu_times_t *cpu);
LT_API uint64_t lt_host_cpu_idle(const lt_host_cpu_times_t *cpu);
LT_API int lt_host_parse_proc_stat(const char *text, lt_host_cpu_times_t *out_cpu,
                                   uint32_t *out_cpu_count, lt_host_vmstat_t *out_vmstat);
LT_API int lt_host_parse_meminfo(const char *text, lt_host_mem_t *out_mem);
LT_API int lt_host_parse_loadavg(const char *text, lt_host_load_t *out_load);
LT_API int lt_host_parse_uptime(const char *text, lt_host_uptime_t *out_uptime);
LT_API int lt_host_parse_vmstat(const char *text, lt_host_vmstat_t *out_vmstat);
LT_API int lt_host_parse_diskstats(const char *text, lt_host_disk_t *out_disks,
                                   size_t max_disks, size_t *out_count);
LT_API int lt_host_parse_pressure(const char *text, lt_host_pressure_t *out_pressure);
LT_API int lt_host_parse_file_nr(const char *text, lt_host_file_nr_t *out_file_nr);
LT_API int lt_host_parse_os_release(const char *text, lt_host_info_t *info);
LT_API int lt_host_collect(lt_host_snapshot_t *out_snapshot);

#ifdef __cplusplus
}
#endif

#endif

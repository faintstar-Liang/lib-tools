#ifndef SD_CORE_H
#define SD_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <tools/buf.h>
#include <tools/host.h>
#include <tools/net.h>
#include <tools/proc.h>
#include <tools/sample.h>

#define SD_VERSION "0.1.0"
#define SD_MAX_PROCS LT_PROC_MAX_PROCESSES
#define SD_MAX_DISKS LT_HOST_MAX_DISKS
#define SD_MAX_CGROUPS 64
#define SD_MAX_ALERTS 64

typedef struct sd_config {
    uint32_t sample_ms;
    uint32_t history_seconds;
    uint32_t top_n;
    char include_disks[256];
    char exclude_disks[256];
    char include_mounts[256];
    char exclude_mounts[256];
    char include_processes[256];
    char exclude_processes[256];
    char include_cgroups[256];
    char exclude_cgroups[256];
    double warn_cpu_pct;
    double warn_mem_pct;
    double warn_swap_pct;
    double warn_disk_pct;
    double warn_inode_pct;
    double warn_load_per_cpu;
    double warn_psi_pct;
    double warn_temp_c;
} sd_config_t;

typedef struct sd_disk_state {
    char name[LT_HOST_TEXT_LEN];
    bool present;
    bool has_previous;
    lt_host_disk_t disk;
    lt_host_disk_t previous;
    int64_t previous_ms;
    double read_bps;
    double write_bps;
    double read_iops;
    double write_iops;
    double util_pct;
    lt_sample_t *read_bps_history;
    lt_sample_t *write_bps_history;
} sd_disk_state_t;

typedef struct sd_proc_sample {
    lt_proc_info_t proc;
    double cpu_pct;
    double io_bps;
} sd_proc_sample_t;

typedef struct sd_proc_previous {
    int pid;
    uint64_t cpu_jiffies;
    uint64_t io_bytes;
} sd_proc_previous_t;

typedef struct sd_core {
    sd_config_t config;
    lt_host_snapshot_t snapshot;
    lt_net_snapshot_t net_snapshot;
    bool net_available;
    bool has_previous_cpu;
    lt_host_cpu_times_t previous_cpu;
    int64_t previous_cpu_ms;
    double cpu_usage_pct;
    double mem_used_pct;
    double swap_used_pct;
    double net_rx_bps;
    double net_tx_bps;
    uint64_t previous_net_rx_bytes;
    uint64_t previous_net_tx_bytes;
    int64_t previous_net_ms;
    bool has_previous_net;
    sd_disk_state_t disks[SD_MAX_DISKS];
    size_t disk_count;
    sd_proc_sample_t procs[SD_MAX_PROCS];
    size_t proc_count;
    sd_proc_previous_t previous_procs[SD_MAX_PROCS];
    size_t previous_proc_count;
    lt_sample_t *cpu_pct_history;
    lt_sample_t *mem_pct_history;
    lt_sample_t *swap_pct_history;
    lt_sample_t *load1_history;
    lt_sample_t *net_rx_bps_history;
    lt_sample_t *net_tx_bps_history;
} sd_core_t;

void sd_config_defaults(sd_config_t *config);
int sd_core_init(sd_core_t *core, const sd_config_t *config);
void sd_core_free(sd_core_t *core);
int sd_core_sample(sd_core_t *core);
int sd_core_snapshot_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_cpu_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_memory_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_disks_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_filesystems_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_processes_json(const sd_core_t *core, lt_proc_sort_t sort, uint32_t limit, lt_buf_t *out);
int sd_core_process_json(const sd_core_t *core, int pid, lt_buf_t *out);
int sd_core_cgroups_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_sensors_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_pressure_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_alerts_json(const sd_core_t *core, lt_buf_t *out);
int sd_core_history_json(const sd_core_t *core, const char *metric, const char *resource,
                         uint32_t seconds, lt_buf_t *out);
int sd_core_metrics_text(const sd_core_t *core, lt_buf_t *out);

#endif

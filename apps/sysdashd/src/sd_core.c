#include "sd_core.h"

#include <tools/json.h>
#include <tools/metrics.h>
#include <tools/time.h>

#include <errno.h>
#include <fnmatch.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct sd_cgroup_summary {
    char path[LT_PROC_LONG_TEXT_LEN];
    uint64_t processes;
    uint64_t threads;
    uint64_t rss_bytes;
    uint64_t vsize_bytes;
    double cpu_pct;
    double io_bps;
} sd_cgroup_summary_t;

static void sd_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

void sd_config_defaults(sd_config_t *config)
{
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
    config->sample_ms = 1000u;
    config->history_seconds = 600u;
    config->top_n = 20u;
    sd_copy(config->exclude_disks, sizeof(config->exclude_disks), "ram*,loop*,zram*");
    config->warn_cpu_pct = 90.0;
    config->warn_mem_pct = 85.0;
    config->warn_swap_pct = 50.0;
    config->warn_disk_pct = 85.0;
    config->warn_inode_pct = 85.0;
    config->warn_load_per_cpu = 2.0;
    config->warn_psi_pct = 10.0;
    config->warn_temp_c = 80.0;
}

static bool sd_match_csv_glob(const char *patterns, const char *name)
{
    char copy[256];
    char *save = NULL;
    char *tok;

    if (patterns == NULL || patterns[0] == '\0' || name == NULL) {
        return false;
    }
    sd_copy(copy, sizeof(copy), patterns);
    tok = strtok_r(copy, ",", &save);
    while (tok != NULL) {
        while (*tok == ' ' || *tok == '\t') {
            tok++;
        }
        if (*tok != '\0' && fnmatch(tok, name, 0) == 0) {
            return true;
        }
        tok = strtok_r(NULL, ",", &save);
    }
    return false;
}

static bool sd_allowed(const char *include_patterns, const char *exclude_patterns, const char *name)
{
    if (include_patterns != NULL && include_patterns[0] != '\0' &&
        !sd_match_csv_glob(include_patterns, name)) {
        return false;
    }
    if (sd_match_csv_glob(exclude_patterns, name)) {
        return false;
    }
    return true;
}

static size_t sd_history_capacity(const sd_core_t *core)
{
    size_t capacity = (size_t)((core->config.history_seconds * 1000u) / core->config.sample_ms);

    if (capacity < 2u) {
        capacity = 2u;
    }
    if (capacity > 7200u) {
        capacity = 7200u;
    }
    return capacity;
}

static int sd_new_histories(sd_core_t *core)
{
    size_t capacity = sd_history_capacity(core);
    int rc;

    rc = lt_sample_new(capacity, &core->cpu_pct_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &core->mem_pct_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &core->swap_pct_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &core->load1_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &core->net_rx_bps_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &core->net_tx_bps_history);
    return rc;
}

int sd_core_init(sd_core_t *core, const sd_config_t *config)
{
    if (core == NULL) {
        return -EINVAL;
    }
    memset(core, 0, sizeof(*core));
    if (config != NULL) {
        core->config = *config;
    } else {
        sd_config_defaults(&core->config);
    }
    if (core->config.sample_ms == 0u) {
        core->config.sample_ms = 1000u;
    }
    if (core->config.history_seconds == 0u) {
        core->config.history_seconds = 600u;
    }
    if (core->config.top_n == 0u) {
        core->config.top_n = 20u;
    }
    return sd_new_histories(core);
}

static void sd_disk_free(sd_disk_state_t *disk)
{
    lt_sample_free(disk->read_bps_history);
    lt_sample_free(disk->write_bps_history);
}

void sd_core_free(sd_core_t *core)
{
    size_t i;

    if (core == NULL) {
        return;
    }
    for (i = 0u; i < core->disk_count; i++) {
        sd_disk_free(&core->disks[i]);
    }
    lt_sample_free(core->cpu_pct_history);
    lt_sample_free(core->mem_pct_history);
    lt_sample_free(core->swap_pct_history);
    lt_sample_free(core->load1_history);
    lt_sample_free(core->net_rx_bps_history);
    lt_sample_free(core->net_tx_bps_history);
    memset(core, 0, sizeof(*core));
}

static double sd_rate(uint64_t previous, uint64_t current, int64_t previous_ms, int64_t current_ms)
{
    double rate = 0.0;

    (void)lt_sample_rate(previous, current, previous_ms, current_ms, &rate);
    return rate;
}

static sd_disk_state_t *sd_find_disk(sd_core_t *core, const char *name)
{
    size_t i;

    for (i = 0u; i < core->disk_count; i++) {
        if (strcmp(core->disks[i].name, name) == 0) {
            return &core->disks[i];
        }
    }
    return NULL;
}

static const sd_disk_state_t *sd_find_disk_const(const sd_core_t *core, const char *name)
{
    size_t i;

    for (i = 0u; i < core->disk_count; i++) {
        if (strcmp(core->disks[i].name, name) == 0) {
            return &core->disks[i];
        }
    }
    return NULL;
}

static int sd_disk_init_history(sd_core_t *core, sd_disk_state_t *disk)
{
    size_t capacity = sd_history_capacity(core);
    int rc;

    rc = lt_sample_new(capacity, &disk->read_bps_history);
    rc = rc != 0 ? rc : lt_sample_new(capacity, &disk->write_bps_history);
    return rc;
}

static bool sd_disk_allowed(const sd_core_t *core, const char *name)
{
    return sd_allowed(core->config.include_disks, core->config.exclude_disks, name);
}

static int sd_update_disk(sd_core_t *core, const lt_host_disk_t *disk, int64_t now_ms)
{
    sd_disk_state_t *state = sd_find_disk(core, disk->name);
    int rc;

    if (state == NULL) {
        if (core->disk_count >= SD_MAX_DISKS) {
            return -ENOSPC;
        }
        state = &core->disks[core->disk_count++];
        memset(state, 0, sizeof(*state));
        sd_copy(state->name, sizeof(state->name), disk->name);
        rc = sd_disk_init_history(core, state);
        if (rc != 0) {
            return rc;
        }
    }
    state->present = true;
    state->disk = *disk;
    if (state->has_previous) {
        state->read_bps = sd_rate(state->previous.read_sectors * 512u,
                                  disk->read_sectors * 512u,
                                  state->previous_ms, now_ms);
        state->write_bps = sd_rate(state->previous.write_sectors * 512u,
                                   disk->write_sectors * 512u,
                                   state->previous_ms, now_ms);
        state->read_iops = sd_rate(state->previous.reads_completed,
                                   disk->reads_completed,
                                   state->previous_ms, now_ms);
        state->write_iops = sd_rate(state->previous.writes_completed,
                                    disk->writes_completed,
                                    state->previous_ms, now_ms);
        state->util_pct = sd_rate(state->previous.io_time_ms,
                                  disk->io_time_ms,
                                  state->previous_ms, now_ms) / 10.0;
        if (state->util_pct > 100.0) {
            state->util_pct = 100.0;
        }
    }
    (void)lt_sample_add(state->read_bps_history, now_ms, state->read_bps);
    (void)lt_sample_add(state->write_bps_history, now_ms, state->write_bps);
    state->previous = *disk;
    state->previous_ms = now_ms;
    state->has_previous = true;
    return 0;
}

static const sd_proc_previous_t *sd_find_previous_proc(const sd_core_t *core, int pid)
{
    size_t i;

    for (i = 0u; i < core->previous_proc_count; i++) {
        if (core->previous_procs[i].pid == pid) {
            return &core->previous_procs[i];
        }
    }
    return NULL;
}

static bool sd_process_allowed(const sd_core_t *core, const lt_proc_info_t *proc)
{
    if (proc == NULL) {
        return false;
    }
    if (core->config.include_processes[0] != '\0' &&
        !sd_match_csv_glob(core->config.include_processes, proc->comm) &&
        !sd_match_csv_glob(core->config.include_processes, proc->cmdline)) {
        return false;
    }
    if (sd_match_csv_glob(core->config.exclude_processes, proc->comm) ||
        sd_match_csv_glob(core->config.exclude_processes, proc->cmdline)) {
        return false;
    }
    return true;
}

static void sd_collect_processes(sd_core_t *core, uint64_t cpu_total_delta, int64_t previous_ms,
                                 int64_t now_ms)
{
    lt_proc_info_t listed[SD_MAX_PROCS];
    sd_proc_previous_t next_previous[SD_MAX_PROCS];
    size_t listed_count = 0u;
    size_t next_count = 0u;
    size_t i;
    int rc;

    core->proc_count = 0u;
    rc = lt_proc_list(listed, SD_MAX_PROCS, &listed_count);
    if (rc != 0) {
        core->previous_proc_count = 0u;
        return;
    }
    for (i = 0u; i < listed_count; i++) {
        const lt_proc_info_t *proc = &listed[i];
        const sd_proc_previous_t *prev = sd_find_previous_proc(core, proc->pid);
        uint64_t cpu_jiffies = proc->utime + proc->stime;
        uint64_t io_bytes = proc->read_bytes + proc->write_bytes;
        double cpu_pct = 0.0;
        double io_bps = 0.0;

        if (prev != NULL && cpu_total_delta > 0u && core->snapshot.cpu_count > 0u &&
            cpu_jiffies >= prev->cpu_jiffies) {
            cpu_pct = (double)(cpu_jiffies - prev->cpu_jiffies) *
                (double)core->snapshot.cpu_count * 100.0 / (double)cpu_total_delta;
        }
        if (prev != NULL && now_ms > previous_ms && io_bytes >= prev->io_bytes) {
            io_bps = (double)(io_bytes - prev->io_bytes) * 1000.0 / (double)(now_ms - previous_ms);
        }
        if (sd_process_allowed(core, proc) && core->proc_count < SD_MAX_PROCS) {
            core->procs[core->proc_count].proc = *proc;
            core->procs[core->proc_count].cpu_pct = cpu_pct;
            core->procs[core->proc_count].io_bps = io_bps;
            core->proc_count++;
        }
        if (next_count < SD_MAX_PROCS) {
            next_previous[next_count].pid = proc->pid;
            next_previous[next_count].cpu_jiffies = cpu_jiffies;
            next_previous[next_count].io_bytes = io_bytes;
            next_count++;
        }
    }
    memcpy(core->previous_procs, next_previous, sizeof(next_previous[0]) * next_count);
    core->previous_proc_count = next_count;
}

static void sd_update_cpu(sd_core_t *core, const lt_host_cpu_times_t *previous_cpu,
                          bool had_previous_cpu)
{
    uint64_t total = lt_host_cpu_total(&core->snapshot.cpu);
    uint64_t idle = lt_host_cpu_idle(&core->snapshot.cpu);
    uint64_t prev_total = lt_host_cpu_total(previous_cpu);
    uint64_t prev_idle = lt_host_cpu_idle(previous_cpu);

    core->cpu_usage_pct = 0.0;
    if (had_previous_cpu && total > prev_total) {
        uint64_t total_delta = total - prev_total;
        uint64_t idle_delta = idle >= prev_idle ? idle - prev_idle : 0u;
        if (total_delta > 0u) {
            core->cpu_usage_pct = (double)(total_delta - idle_delta) * 100.0 / (double)total_delta;
        }
    }
}

static void sd_update_memory(sd_core_t *core)
{
    const lt_host_mem_t *mem = &core->snapshot.mem;
    uint64_t mem_used = 0u;
    uint64_t swap_used = 0u;

    if (mem->mem_total_kb > 0u) {
        if (mem->mem_available_kb > 0u && mem->mem_total_kb >= mem->mem_available_kb) {
            mem_used = mem->mem_total_kb - mem->mem_available_kb;
        } else if (mem->mem_total_kb >= mem->mem_free_kb) {
            mem_used = mem->mem_total_kb - mem->mem_free_kb;
        }
        core->mem_used_pct = (double)mem_used * 100.0 / (double)mem->mem_total_kb;
    } else {
        core->mem_used_pct = 0.0;
    }
    if (mem->swap_total_kb > 0u && mem->swap_total_kb >= mem->swap_free_kb) {
        swap_used = mem->swap_total_kb - mem->swap_free_kb;
        core->swap_used_pct = (double)swap_used * 100.0 / (double)mem->swap_total_kb;
    } else {
        core->swap_used_pct = 0.0;
    }
}

static void sd_update_net(sd_core_t *core, int64_t now_ms)
{
    uint64_t rx = 0u;
    uint64_t tx = 0u;
    size_t i;

    core->net_available = lt_net_collect(&core->net_snapshot) == 0;
    if (!core->net_available) {
        core->net_rx_bps = 0.0;
        core->net_tx_bps = 0.0;
        return;
    }
    for (i = 0u; i < core->net_snapshot.interface_count; i++) {
        if (strcmp(core->net_snapshot.interfaces[i].name, "lo") == 0) {
            continue;
        }
        rx += core->net_snapshot.interfaces[i].stats.rx_bytes;
        tx += core->net_snapshot.interfaces[i].stats.tx_bytes;
    }
    if (core->has_previous_net) {
        core->net_rx_bps = sd_rate(core->previous_net_rx_bytes, rx, core->previous_net_ms, now_ms) * 8.0;
        core->net_tx_bps = sd_rate(core->previous_net_tx_bytes, tx, core->previous_net_ms, now_ms) * 8.0;
    }
    core->previous_net_rx_bytes = rx;
    core->previous_net_tx_bytes = tx;
    core->previous_net_ms = now_ms;
    core->has_previous_net = true;
}

int sd_core_sample(sd_core_t *core)
{
    lt_host_cpu_times_t previous_cpu;
    uint64_t previous_total;
    uint64_t current_total;
    uint64_t cpu_total_delta = 0u;
    int64_t previous_ms;
    bool had_previous_cpu;
    size_t i;
    int rc;

    if (core == NULL) {
        return -EINVAL;
    }
    previous_cpu = core->previous_cpu;
    previous_total = lt_host_cpu_total(&previous_cpu);
    previous_ms = core->previous_cpu_ms;
    had_previous_cpu = core->has_previous_cpu;
    for (i = 0u; i < core->disk_count; i++) {
        core->disks[i].present = false;
    }
    rc = lt_host_collect(&core->snapshot);
    if (rc != 0) {
        return rc;
    }
    current_total = lt_host_cpu_total(&core->snapshot.cpu);
    if (had_previous_cpu && current_total >= previous_total) {
        cpu_total_delta = current_total - previous_total;
    }
    sd_update_cpu(core, &previous_cpu, had_previous_cpu);
    sd_update_memory(core);
    for (i = 0u; i < core->snapshot.disk_count; i++) {
        if (sd_disk_allowed(core, core->snapshot.disks[i].name)) {
            rc = sd_update_disk(core, &core->snapshot.disks[i], core->snapshot.time_ms);
            if (rc != 0) {
                return rc;
            }
        }
    }
    sd_collect_processes(core, cpu_total_delta,
                         had_previous_cpu ? previous_ms : core->snapshot.time_ms,
                         core->snapshot.time_ms);
    sd_update_net(core, core->snapshot.time_ms);
    (void)lt_sample_add(core->cpu_pct_history, core->snapshot.time_ms, core->cpu_usage_pct);
    (void)lt_sample_add(core->mem_pct_history, core->snapshot.time_ms, core->mem_used_pct);
    (void)lt_sample_add(core->swap_pct_history, core->snapshot.time_ms, core->swap_used_pct);
    (void)lt_sample_add(core->load1_history, core->snapshot.time_ms, core->snapshot.load.load1);
    (void)lt_sample_add(core->net_rx_bps_history, core->snapshot.time_ms, core->net_rx_bps);
    (void)lt_sample_add(core->net_tx_bps_history, core->snapshot.time_ms, core->net_tx_bps);
    core->previous_cpu = core->snapshot.cpu;
    core->previous_cpu_ms = core->snapshot.time_ms;
    core->has_previous_cpu = true;
    return 0;
}

static int sd_append_history_json(const lt_sample_t *sample, uint32_t seconds, lt_buf_t *out)
{
    lt_sample_point_t latest;
    int64_t cutoff = 0;
    bool comma = false;
    size_t i;
    int rc = lt_buf_append_cstr(out, "[");

    if (seconds > 0u && lt_sample_latest(sample, &latest) == 0) {
        cutoff = latest.time_ms - (int64_t)seconds * 1000;
    }
    for (i = 0u; rc == 0 && i < lt_sample_count(sample); i++) {
        lt_sample_point_t point;
        if (lt_sample_get(sample, i, &point) != 0) {
            continue;
        }
        if (cutoff > 0 && point.time_ms < cutoff) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_appendf(out, "{\"t\":%" PRId64 ",\"v\":%.2f}", point.time_ms, point.value);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

static int sd_append_info_json(const lt_host_info_t *info, const lt_host_uptime_t *uptime, lt_buf_t *out)
{
    int rc = lt_buf_append_cstr(out, "\"host\":{");

    rc = rc != 0 ? rc : lt_json_append_key_string(out, "hostname", info->hostname, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "kernel", info->kernel, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "machine", info->machine, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "os_pretty", info->os_pretty, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"uptime_seconds\":%.2f}", uptime->uptime_seconds);
    return rc;
}

int sd_core_cpu_json(const sd_core_t *core, lt_buf_t *out)
{
    const lt_host_cpu_times_t *cpu;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    cpu = &core->snapshot.cpu;
    rc = lt_buf_appendf(out,
        "{\"time_ms\":%" PRId64 ",\"cpu_count\":%u,\"usage_pct\":%.2f,"
        "\"load\":{\"load1\":%.2f,\"load5\":%.2f,\"load15\":%.2f,"
        "\"runnable\":%" PRIu64 ",\"total_threads\":%" PRIu64 "},"
        "\"times\":{\"user\":%" PRIu64 ",\"nice\":%" PRIu64 ",\"system\":%" PRIu64
        ",\"idle\":%" PRIu64 ",\"iowait\":%" PRIu64 ",\"irq\":%" PRIu64
        ",\"softirq\":%" PRIu64 ",\"steal\":%" PRIu64 ",\"guest\":%" PRIu64
        ",\"guest_nice\":%" PRIu64 "},"
        "\"vmstat\":{\"ctxt\":%" PRIu64 ",\"processes\":%" PRIu64
        ",\"procs_running\":%" PRIu64 ",\"procs_blocked\":%" PRIu64
        ",\"pgfault\":%" PRIu64 ",\"pgmajfault\":%" PRIu64 "}}",
        core->snapshot.time_ms, core->snapshot.cpu_count, core->cpu_usage_pct,
        core->snapshot.load.load1, core->snapshot.load.load5, core->snapshot.load.load15,
        core->snapshot.load.runnable, core->snapshot.load.total_threads,
        cpu->user, cpu->nice, cpu->system, cpu->idle, cpu->iowait, cpu->irq,
        cpu->softirq, cpu->steal, cpu->guest, cpu->guest_nice,
        core->snapshot.vmstat.ctxt, core->snapshot.vmstat.processes,
        core->snapshot.vmstat.procs_running, core->snapshot.vmstat.procs_blocked,
        core->snapshot.vmstat.pgfault, core->snapshot.vmstat.pgmajfault);
    return rc;
}

int sd_core_memory_json(const sd_core_t *core, lt_buf_t *out)
{
    const lt_host_mem_t *mem;
    uint64_t mem_used_kb = 0u;
    uint64_t swap_used_kb = 0u;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    mem = &core->snapshot.mem;
    if (mem->mem_total_kb >= mem->mem_available_kb) {
        mem_used_kb = mem->mem_total_kb - mem->mem_available_kb;
    }
    if (mem->swap_total_kb >= mem->swap_free_kb) {
        swap_used_kb = mem->swap_total_kb - mem->swap_free_kb;
    }
    return lt_buf_appendf(out,
        "{\"mem_total_kb\":%" PRIu64 ",\"mem_free_kb\":%" PRIu64
        ",\"mem_available_kb\":%" PRIu64 ",\"mem_used_kb\":%" PRIu64
        ",\"mem_used_pct\":%.2f,\"buffers_kb\":%" PRIu64 ",\"cached_kb\":%" PRIu64
        ",\"dirty_kb\":%" PRIu64 ",\"slab_kb\":%" PRIu64
        ",\"commit_limit_kb\":%" PRIu64 ",\"committed_as_kb\":%" PRIu64
        ",\"swap_total_kb\":%" PRIu64 ",\"swap_free_kb\":%" PRIu64
        ",\"swap_used_kb\":%" PRIu64 ",\"swap_used_pct\":%.2f}",
        mem->mem_total_kb, mem->mem_free_kb, mem->mem_available_kb, mem_used_kb,
        core->mem_used_pct, mem->buffers_kb, mem->cached_kb, mem->dirty_kb, mem->slab_kb,
        mem->commit_limit_kb, mem->committed_as_kb,
        mem->swap_total_kb, mem->swap_free_kb, swap_used_kb, core->swap_used_pct);
}

static int sd_append_disk_json(const sd_disk_state_t *state, lt_buf_t *out)
{
    return lt_buf_appendf(out,
        "{\"name\":\"%s\",\"present\":%s,\"read_bps\":%.2f,\"write_bps\":%.2f,"
        "\"read_iops\":%.2f,\"write_iops\":%.2f,\"util_pct\":%.2f,"
        "\"reads_completed\":%" PRIu64 ",\"writes_completed\":%" PRIu64
        ",\"read_bytes\":%" PRIu64 ",\"write_bytes\":%" PRIu64
        ",\"read_time_ms\":%" PRIu64 ",\"write_time_ms\":%" PRIu64
        ",\"io_time_ms\":%" PRIu64 "}",
        state->name, state->present ? "true" : "false",
        state->read_bps, state->write_bps, state->read_iops, state->write_iops, state->util_pct,
        state->disk.reads_completed, state->disk.writes_completed,
        state->disk.read_sectors * 512u, state->disk.write_sectors * 512u,
        state->disk.read_time_ms, state->disk.write_time_ms, state->disk.io_time_ms);
}

int sd_core_disks_json(const sd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"disks\":[");
    for (i = 0u; rc == 0 && i < core->disk_count; i++) {
        if (!core->disks[i].present) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : sd_append_disk_json(&core->disks[i], out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static bool sd_filesystem_allowed(const sd_core_t *core, const lt_host_filesystem_t *fs)
{
    if (core->config.include_mounts[0] != '\0' &&
        !sd_match_csv_glob(core->config.include_mounts, fs->target) &&
        !sd_match_csv_glob(core->config.include_mounts, fs->source)) {
        return false;
    }
    if (sd_match_csv_glob(core->config.exclude_mounts, fs->target) ||
        sd_match_csv_glob(core->config.exclude_mounts, fs->source) ||
        sd_match_csv_glob(core->config.exclude_mounts, fs->fstype)) {
        return false;
    }
    return true;
}

static double sd_fs_used_pct(const lt_host_filesystem_t *fs)
{
    if (fs->total_bytes == 0u || fs->total_bytes < fs->available_bytes) {
        return 0.0;
    }
    return (double)(fs->total_bytes - fs->available_bytes) * 100.0 / (double)fs->total_bytes;
}

static double sd_fs_inode_pct(const lt_host_filesystem_t *fs)
{
    if (fs->files == 0u || fs->files < fs->files_free) {
        return 0.0;
    }
    return (double)(fs->files - fs->files_free) * 100.0 / (double)fs->files;
}

static int sd_append_filesystem_json(const lt_host_filesystem_t *fs, lt_buf_t *out)
{
    int rc = lt_buf_append_cstr(out, "{");

    rc = rc != 0 ? rc : lt_json_append_key_string(out, "source", fs->source, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "target", fs->target, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "fstype", fs->fstype, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"total_bytes\":%" PRIu64 ",\"free_bytes\":%" PRIu64
        ",\"available_bytes\":%" PRIu64 ",\"used_pct\":%.2f"
        ",\"files\":%" PRIu64 ",\"files_free\":%" PRIu64 ",\"inode_used_pct\":%.2f}",
        fs->total_bytes, fs->free_bytes, fs->available_bytes, sd_fs_used_pct(fs),
        fs->files, fs->files_free, sd_fs_inode_pct(fs));
    return rc;
}

int sd_core_filesystems_json(const sd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"filesystems\":[");
    for (i = 0u; rc == 0 && i < core->snapshot.filesystem_count; i++) {
        if (!sd_filesystem_allowed(core, &core->snapshot.filesystems[i])) {
            continue;
        }
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : sd_append_filesystem_json(&core->snapshot.filesystems[i], out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static lt_proc_sort_t g_sd_proc_sort = LT_PROC_SORT_CPU;

static int sd_proc_compare(const void *a, const void *b)
{
    const sd_proc_sample_t *pa = (const sd_proc_sample_t *)a;
    const sd_proc_sample_t *pb = (const sd_proc_sample_t *)b;
    double da = 0.0;
    double db = 0.0;

    switch (g_sd_proc_sort) {
    case LT_PROC_SORT_MEM:
        if (pa->proc.rss_bytes < pb->proc.rss_bytes) {
            return 1;
        }
        if (pa->proc.rss_bytes > pb->proc.rss_bytes) {
            return -1;
        }
        break;
    case LT_PROC_SORT_IO:
        da = pa->io_bps;
        db = pb->io_bps;
        break;
    case LT_PROC_SORT_FD:
        if (pa->proc.fd_count < pb->proc.fd_count) {
            return 1;
        }
        if (pa->proc.fd_count > pb->proc.fd_count) {
            return -1;
        }
        break;
    case LT_PROC_SORT_PID:
        return pa->proc.pid - pb->proc.pid;
    case LT_PROC_SORT_CPU:
    default:
        da = pa->cpu_pct;
        db = pb->cpu_pct;
        break;
    }
    if (da < db) {
        return 1;
    }
    if (da > db) {
        return -1;
    }
    return pa->proc.pid - pb->proc.pid;
}

static int sd_append_proc_json(const sd_proc_sample_t *sample, lt_buf_t *out)
{
    const lt_proc_info_t *proc = &sample->proc;
    int rc = lt_buf_append_cstr(out, "{");

    rc = rc != 0 ? rc : lt_json_append_key_int(out, "pid", proc->pid, false);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "ppid", proc->ppid, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "uid", (int64_t)proc->uid, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"state\":\"%c\"", proc->state == '\0' ? '?' : proc->state);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"comm\":");
    rc = rc != 0 ? rc : lt_json_append_string(out, proc->comm);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"cmdline\":");
    rc = rc != 0 ? rc : lt_json_append_string(out, proc->cmdline);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"cgroup\":");
    rc = rc != 0 ? rc : lt_json_append_string(out, proc->cgroup);
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"threads\":%" PRIu64 ",\"fd_count\":%" PRIu64 ",\"cpu_pct\":%.2f"
        ",\"rss_bytes\":%" PRIu64 ",\"vsize_bytes\":%" PRIu64
        ",\"read_bytes\":%" PRIu64 ",\"write_bytes\":%" PRIu64
        ",\"io_bps\":%.2f,\"oom_score\":%d}",
        proc->threads, proc->fd_count, sample->cpu_pct,
        proc->rss_bytes, proc->vsize_bytes,
        proc->read_bytes, proc->write_bytes, sample->io_bps, proc->oom_score);
    return rc;
}

int sd_core_processes_json(const sd_core_t *core, lt_proc_sort_t sort, uint32_t limit, lt_buf_t *out)
{
    sd_proc_sample_t copy[SD_MAX_PROCS];
    size_t count;
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    count = core->proc_count;
    if (count > SD_MAX_PROCS) {
        count = SD_MAX_PROCS;
    }
    memcpy(copy, core->procs, sizeof(copy[0]) * count);
    g_sd_proc_sort = sort;
    qsort(copy, count, sizeof(copy[0]), sd_proc_compare);
    if (limit == 0u || limit > count) {
        limit = (uint32_t)count;
    }
    rc = lt_buf_appendf(out, "{\"sort\":\"%s\",\"limit\":%u,\"processes\":[",
                        lt_proc_sort_name(sort), limit);
    for (i = 0u; rc == 0 && i < count && i < limit; i++) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : sd_append_proc_json(&copy[i], out);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int sd_core_process_json(const sd_core_t *core, int pid, lt_buf_t *out)
{
    size_t i;

    if (core == NULL || out == NULL || pid <= 0) {
        return -EINVAL;
    }
    for (i = 0u; i < core->proc_count; i++) {
        if (core->procs[i].proc.pid == pid) {
            return sd_append_proc_json(&core->procs[i], out);
        }
    }
    return -ENOENT;
}

static bool sd_cgroup_allowed(const sd_core_t *core, const char *path)
{
    const char *name = path == NULL || path[0] == '\0' ? "/" : path;

    return sd_allowed(core->config.include_cgroups, core->config.exclude_cgroups, name);
}

static int sd_cgroup_compare(const void *a, const void *b)
{
    const sd_cgroup_summary_t *ca = (const sd_cgroup_summary_t *)a;
    const sd_cgroup_summary_t *cb = (const sd_cgroup_summary_t *)b;

    if (ca->rss_bytes < cb->rss_bytes) {
        return 1;
    }
    if (ca->rss_bytes > cb->rss_bytes) {
        return -1;
    }
    return strcmp(ca->path, cb->path);
}

int sd_core_cgroups_json(const sd_core_t *core, lt_buf_t *out)
{
    sd_cgroup_summary_t groups[SD_MAX_CGROUPS];
    size_t group_count = 0u;
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    memset(groups, 0, sizeof(groups));
    for (i = 0u; i < core->proc_count; i++) {
        const sd_proc_sample_t *sample = &core->procs[i];
        const char *path = sample->proc.cgroup[0] == '\0' ? "/" : sample->proc.cgroup;
        size_t j;

        if (!sd_cgroup_allowed(core, path)) {
            continue;
        }
        for (j = 0u; j < group_count; j++) {
            if (strcmp(groups[j].path, path) == 0) {
                break;
            }
        }
        if (j == group_count) {
            if (group_count >= SD_MAX_CGROUPS) {
                continue;
            }
            sd_copy(groups[j].path, sizeof(groups[j].path), path);
            group_count++;
        }
        groups[j].processes++;
        groups[j].threads += sample->proc.threads;
        groups[j].rss_bytes += sample->proc.rss_bytes;
        groups[j].vsize_bytes += sample->proc.vsize_bytes;
        groups[j].cpu_pct += sample->cpu_pct;
        groups[j].io_bps += sample->io_bps;
    }
    qsort(groups, group_count, sizeof(groups[0]), sd_cgroup_compare);
    rc = lt_buf_append_cstr(out, "{\"cgroups\":[");
    for (i = 0u; rc == 0 && i < group_count && i < core->config.top_n; i++) {
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "path", groups[i].path, false);
        rc = rc != 0 ? rc : lt_buf_appendf(out,
            ",\"processes\":%" PRIu64 ",\"threads\":%" PRIu64
            ",\"rss_bytes\":%" PRIu64 ",\"vsize_bytes\":%" PRIu64
            ",\"cpu_pct\":%.2f,\"io_bps\":%.2f}",
            groups[i].processes, groups[i].threads, groups[i].rss_bytes,
            groups[i].vsize_bytes, groups[i].cpu_pct, groups[i].io_bps);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

int sd_core_sensors_json(const sd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"sensors\":[");
    for (i = 0u; rc == 0 && i < core->snapshot.sensor_count; i++) {
        const lt_host_sensor_t *sensor = &core->snapshot.sensors[i];
        if (comma) {
            rc = lt_buf_append_cstr(out, ",");
        }
        rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", sensor->name, false);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "kind", sensor->kind, true);
        rc = rc != 0 ? rc : lt_json_append_key_string(out, "unit", sensor->unit, true);
        rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"value\":%.2f}", sensor->value);
        comma = true;
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static int sd_append_pressure_one(const char *name, const lt_host_pressure_t *pressure, lt_buf_t *out)
{
    int rc = lt_buf_append_cstr(out, "{");

    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", name, false);
    rc = rc != 0 ? rc : lt_json_append_key_bool(out, "available", pressure->available, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"some\":{\"avg10\":%.2f,\"avg60\":%.2f,\"avg300\":%.2f,\"total_us\":%" PRIu64 "}"
        ",\"full\":{\"avg10\":%.2f,\"avg60\":%.2f,\"avg300\":%.2f,\"total_us\":%" PRIu64 "}}",
        pressure->some_avg10, pressure->some_avg60, pressure->some_avg300, pressure->some_total_us,
        pressure->full_avg10, pressure->full_avg60, pressure->full_avg300, pressure->full_total_us);
    return rc;
}

int sd_core_pressure_json(const sd_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"pressure\":[");
    rc = rc != 0 ? rc : sd_append_pressure_one("cpu", &core->snapshot.cpu_pressure, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : sd_append_pressure_one("memory", &core->snapshot.memory_pressure, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : sd_append_pressure_one("io", &core->snapshot.io_pressure, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]}");
    return rc;
}

static int sd_append_alert(lt_buf_t *out, bool *comma, const char *level, const char *type,
                           const char *resource, double value, const char *message)
{
    int rc = 0;

    if (*comma) {
        rc = lt_buf_append_cstr(out, ",");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "level", level, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "type", type, true);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "resource", resource == NULL ? "" : resource, true);
    rc = rc != 0 ? rc : lt_buf_appendf(out, ",\"value\":%.2f", value);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"message\":");
    rc = rc != 0 ? rc : lt_json_append_string(out, message);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    *comma = true;
    return rc;
}

static int sd_append_alerts_array(const sd_core_t *core, lt_buf_t *out)
{
    size_t i;
    bool comma = false;
    int rc = lt_buf_append_cstr(out, "[");

    if (core->config.warn_cpu_pct > 0.0 && core->cpu_usage_pct >= core->config.warn_cpu_pct) {
        rc = sd_append_alert(out, &comma, "warn", "cpu", "total", core->cpu_usage_pct, "CPU usage is above threshold");
    }
    if (rc == 0 && core->config.warn_mem_pct > 0.0 && core->mem_used_pct >= core->config.warn_mem_pct) {
        rc = sd_append_alert(out, &comma, "warn", "memory", "ram", core->mem_used_pct, "Memory usage is above threshold");
    }
    if (rc == 0 && core->config.warn_swap_pct > 0.0 && core->swap_used_pct >= core->config.warn_swap_pct) {
        rc = sd_append_alert(out, &comma, "warn", "swap", "swap", core->swap_used_pct, "Swap usage is above threshold");
    }
    if (rc == 0 && core->config.warn_load_per_cpu > 0.0 && core->snapshot.cpu_count > 0u &&
        core->snapshot.load.load1 / (double)core->snapshot.cpu_count >= core->config.warn_load_per_cpu) {
        rc = sd_append_alert(out, &comma, "warn", "load", "load1",
                             core->snapshot.load.load1 / (double)core->snapshot.cpu_count,
                             "Load average per CPU is above threshold");
    }
    for (i = 0u; rc == 0 && i < core->snapshot.filesystem_count; i++) {
        const lt_host_filesystem_t *fs = &core->snapshot.filesystems[i];
        double used = sd_fs_used_pct(fs);
        double inode = sd_fs_inode_pct(fs);
        if (!sd_filesystem_allowed(core, fs)) {
            continue;
        }
        if (core->config.warn_disk_pct > 0.0 && used >= core->config.warn_disk_pct) {
            rc = sd_append_alert(out, &comma, "warn", "filesystem", fs->target, used, "Filesystem usage is above threshold");
        }
        if (rc == 0 && core->config.warn_inode_pct > 0.0 && inode >= core->config.warn_inode_pct) {
            rc = sd_append_alert(out, &comma, "warn", "inode", fs->target, inode, "Filesystem inode usage is above threshold");
        }
    }
    for (i = 0u; rc == 0 && i < core->snapshot.sensor_count; i++) {
        const lt_host_sensor_t *sensor = &core->snapshot.sensors[i];
        if (strcmp(sensor->unit, "celsius") == 0 &&
            core->config.warn_temp_c > 0.0 && sensor->value >= core->config.warn_temp_c) {
            rc = sd_append_alert(out, &comma, "warn", "temperature", sensor->name, sensor->value,
                                 "Sensor temperature is above threshold");
        }
    }
    if (rc == 0 && core->config.warn_psi_pct > 0.0 && core->snapshot.cpu_pressure.available &&
        core->snapshot.cpu_pressure.some_avg10 >= core->config.warn_psi_pct) {
        rc = sd_append_alert(out, &comma, "warn", "psi_cpu", "cpu",
                             core->snapshot.cpu_pressure.some_avg10, "CPU pressure is above threshold");
    }
    if (rc == 0 && core->config.warn_psi_pct > 0.0 && core->snapshot.memory_pressure.available &&
        core->snapshot.memory_pressure.some_avg10 >= core->config.warn_psi_pct) {
        rc = sd_append_alert(out, &comma, "warn", "psi_memory", "memory",
                             core->snapshot.memory_pressure.some_avg10, "Memory pressure is above threshold");
    }
    if (rc == 0 && core->config.warn_psi_pct > 0.0 && core->snapshot.io_pressure.available &&
        core->snapshot.io_pressure.some_avg10 >= core->config.warn_psi_pct) {
        rc = sd_append_alert(out, &comma, "warn", "psi_io", "io",
                             core->snapshot.io_pressure.some_avg10, "I/O pressure is above threshold");
    }
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "]");
    return rc;
}

int sd_core_alerts_json(const sd_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{\"alerts\":");
    rc = rc != 0 ? rc : sd_append_alerts_array(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int sd_append_network_json(const sd_core_t *core, lt_buf_t *out)
{
    return lt_buf_appendf(out,
        "\"network\":{\"available\":%s,\"interface_count\":%zu,"
        "\"rx_bps\":%.2f,\"tx_bps\":%.2f}",
        core->net_available ? "true" : "false",
        core->net_available ? core->net_snapshot.interface_count : 0u,
        core->net_rx_bps, core->net_tx_bps);
}

int sd_core_snapshot_json(const sd_core_t *core, lt_buf_t *out)
{
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "name", "sysdashd", false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "version", SD_VERSION, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "time_ms", core->snapshot.time_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "sample_ms", core->config.sample_ms, true);
    rc = rc != 0 ? rc : lt_json_append_key_int(out, "history_seconds", core->config.history_seconds, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : sd_append_info_json(&core->snapshot.info, &core->snapshot.uptime, out);
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"overview\":{\"cpu_usage_pct\":%.2f,\"load1\":%.2f,\"mem_used_pct\":%.2f,"
        "\"swap_used_pct\":%.2f,\"process_count\":%zu,\"disk_count\":%zu,"
        "\"filesystem_count\":%zu,\"sensor_count\":%zu,\"net_rx_bps\":%.2f,\"net_tx_bps\":%.2f}",
        core->cpu_usage_pct, core->snapshot.load.load1, core->mem_used_pct,
        core->swap_used_pct, core->proc_count, core->disk_count,
        core->snapshot.filesystem_count, core->snapshot.sensor_count,
        core->net_rx_bps, core->net_tx_bps);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"cpu\":");
    rc = rc != 0 ? rc : sd_core_cpu_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"memory\":");
    rc = rc != 0 ? rc : sd_core_memory_json(core, out);
    rc = rc != 0 ? rc : lt_buf_appendf(out,
        ",\"file_nr\":{\"available\":%s,\"allocated\":%" PRIu64
        ",\"unused\":%" PRIu64 ",\"max\":%" PRIu64 "}"
        ",\"entropy_available\":%s,\"entropy_available_bits\":%" PRIu64,
        core->snapshot.file_nr.available ? "true" : "false",
        core->snapshot.file_nr.allocated,
        core->snapshot.file_nr.unused,
        core->snapshot.file_nr.max,
        core->snapshot.entropy_available ? "true" : "false",
        core->snapshot.entropy_available_bits);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"disks\":");
    rc = rc != 0 ? rc : sd_core_disks_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"filesystems\":");
    rc = rc != 0 ? rc : sd_core_filesystems_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"processes\":");
    rc = rc != 0 ? rc : sd_core_processes_json(core, LT_PROC_SORT_CPU, core->config.top_n, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"cgroups\":");
    rc = rc != 0 ? rc : sd_core_cgroups_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"sensors\":");
    rc = rc != 0 ? rc : sd_core_sensors_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"pressure\":");
    rc = rc != 0 ? rc : sd_core_pressure_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",");
    rc = rc != 0 ? rc : sd_append_network_json(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"alerts\":");
    rc = rc != 0 ? rc : sd_append_alerts_array(core, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

int sd_core_history_json(const sd_core_t *core, const char *metric, const char *resource,
                         uint32_t seconds, lt_buf_t *out)
{
    const lt_sample_t *sample = NULL;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    if (metric == NULL || metric[0] == '\0' || strcmp(metric, "cpu_pct") == 0) {
        metric = "cpu_pct";
        sample = core->cpu_pct_history;
    } else if (strcmp(metric, "mem_pct") == 0) {
        sample = core->mem_pct_history;
    } else if (strcmp(metric, "swap_pct") == 0) {
        sample = core->swap_pct_history;
    } else if (strcmp(metric, "load1") == 0) {
        sample = core->load1_history;
    } else if (strcmp(metric, "net_rx_bps") == 0) {
        sample = core->net_rx_bps_history;
    } else if (strcmp(metric, "net_tx_bps") == 0) {
        sample = core->net_tx_bps_history;
    } else if (strcmp(metric, "disk_read_bps") == 0 || strcmp(metric, "disk_write_bps") == 0) {
        const sd_disk_state_t *disk;
        if (resource == NULL || resource[0] == '\0') {
            return -EINVAL;
        }
        disk = sd_find_disk_const(core, resource);
        if (disk == NULL) {
            return -ENOENT;
        }
        sample = strcmp(metric, "disk_read_bps") == 0 ? disk->read_bps_history : disk->write_bps_history;
    } else {
        return -EINVAL;
    }
    rc = lt_buf_append_cstr(out, "{");
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "metric", metric, false);
    rc = rc != 0 ? rc : lt_json_append_key_string(out, "resource", resource == NULL ? "" : resource, true);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, ",\"points\":");
    rc = rc != 0 ? rc : sd_append_history_json(sample, seconds, out);
    rc = rc != 0 ? rc : lt_buf_append_cstr(out, "}");
    return rc;
}

static int sd_metrics_label1(char *out, size_t out_size, const char *key, const char *value)
{
    char escaped[512];
    int rc;

    rc = lt_metrics_escape_label_value(value, escaped, sizeof(escaped));
    if (rc != 0) {
        return rc;
    }
    if ((size_t)snprintf(out, out_size, "%s=\"%s\"", key, escaped) >= out_size) {
        return -ENOSPC;
    }
    return 0;
}

int sd_core_metrics_text(const sd_core_t *core, lt_buf_t *out)
{
    size_t i;
    int rc;

    if (core == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = lt_metrics_append_help(out, "sysdash_cpu_usage_pct", "Total CPU usage percent.");
    rc = rc != 0 ? rc : lt_metrics_append_type(out, "sysdash_cpu_usage_pct", "gauge");
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_cpu_usage_pct", NULL, core->cpu_usage_pct);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_load1", NULL, core->snapshot.load.load1);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_memory_used_pct", NULL, core->mem_used_pct);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_swap_used_pct", NULL, core->swap_used_pct);
    rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_memory_total_bytes", NULL,
                                                   core->snapshot.mem.mem_total_kb * 1024u);
    rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_memory_available_bytes", NULL,
                                                   core->snapshot.mem.mem_available_kb * 1024u);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_process_count", NULL, (double)core->proc_count);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_network_rx_bps", NULL, core->net_rx_bps);
    rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_network_tx_bps", NULL, core->net_tx_bps);
    if (core->snapshot.file_nr.available) {
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_file_allocated", NULL,
                                                       core->snapshot.file_nr.allocated);
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_file_max", NULL,
                                                       core->snapshot.file_nr.max);
    }
    if (core->snapshot.entropy_available) {
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_entropy_available_bits", NULL,
                                                       core->snapshot.entropy_available_bits);
    }
    for (i = 0u; rc == 0 && i < core->disk_count; i++) {
        char labels[640];
        const sd_disk_state_t *disk = &core->disks[i];
        if (!disk->present || sd_metrics_label1(labels, sizeof(labels), "disk", disk->name) != 0) {
            continue;
        }
        rc = lt_metrics_append_sample(out, "sysdash_disk_read_bps", labels, disk->read_bps);
        rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_disk_write_bps", labels, disk->write_bps);
        rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_disk_util_pct", labels, disk->util_pct);
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_disk_read_bytes_total", labels,
                                                       disk->disk.read_sectors * 512u);
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_disk_write_bytes_total", labels,
                                                       disk->disk.write_sectors * 512u);
    }
    for (i = 0u; rc == 0 && i < core->snapshot.filesystem_count; i++) {
        char labels[640];
        const lt_host_filesystem_t *fs = &core->snapshot.filesystems[i];
        if (!sd_filesystem_allowed(core, fs) || sd_metrics_label1(labels, sizeof(labels), "mount", fs->target) != 0) {
            continue;
        }
        rc = lt_metrics_append_counter(out, "sysdash_filesystem_total_bytes", labels, fs->total_bytes);
        rc = rc != 0 ? rc : lt_metrics_append_counter(out, "sysdash_filesystem_available_bytes", labels, fs->available_bytes);
        rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_filesystem_used_pct", labels, sd_fs_used_pct(fs));
        rc = rc != 0 ? rc : lt_metrics_append_sample(out, "sysdash_filesystem_inode_used_pct", labels, sd_fs_inode_pct(fs));
    }
    for (i = 0u; rc == 0 && i < core->snapshot.sensor_count; i++) {
        char labels[640];
        const lt_host_sensor_t *sensor = &core->snapshot.sensors[i];
        if (sd_metrics_label1(labels, sizeof(labels), "sensor", sensor->name) != 0) {
            continue;
        }
        rc = lt_metrics_append_sample(out, "sysdash_sensor_value", labels, sensor->value);
    }
    if (rc == 0 && core->snapshot.cpu_pressure.available) {
        rc = lt_metrics_append_sample(out, "sysdash_psi_cpu_some_avg10", NULL, core->snapshot.cpu_pressure.some_avg10);
    }
    if (rc == 0 && core->snapshot.memory_pressure.available) {
        rc = lt_metrics_append_sample(out, "sysdash_psi_memory_some_avg10", NULL, core->snapshot.memory_pressure.some_avg10);
    }
    if (rc == 0 && core->snapshot.io_pressure.available) {
        rc = lt_metrics_append_sample(out, "sysdash_psi_io_some_avg10", NULL, core->snapshot.io_pressure.some_avg10);
    }
    return rc;
}

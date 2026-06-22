/*
 * lt_linux_only_stubs: non-Linux fallback implementations of the kernel
 * collector modules (host/net/proc/nflog/nft). These modules read /proc,
 * /sys, netlink, and spawn the `nft` binary, none of which exist (or behave
 * the same) on macOS/BSD.
 *
 * On Linux the real implementations in host.c/net.c/proc.c/nflog.c/nft.c are
 * compiled instead; CMake excludes this file there. Off Linux every collector
 * returns -ENOTSUP or an empty result so apps (sysdashd/netdashd/netaudit/
 * adfilterd/netprobe) compile and run, with their Linux-specific views
 * reporting "unavailable" — matching the documented degradation policy.
 *
 * Pure-logic parsers that operate on caller-supplied text (lt_host_parse_*,
 * lt_net_parse_*, lt_proc_parse_*) are still wired through here off Linux so
 * unit tests that feed fixture text keep working.
 */

#include <tools/tools.h>

#include <errno.h>
#include <string.h>

#ifndef __linux__

/* ---- host ---- */

void lt_host_snapshot_init(lt_host_snapshot_t *snapshot)
{
    if (snapshot != NULL) {
        memset(snapshot, 0, sizeof(*snapshot));
    }
}

uint64_t lt_host_cpu_total(const lt_host_cpu_times_t *cpu)
{
    if (cpu == NULL) {
        return 0u;
    }
    return cpu->user + cpu->nice + cpu->system + cpu->idle + cpu->iowait +
           cpu->irq + cpu->softirq + cpu->steal + cpu->guest + cpu->guest_nice;
}

uint64_t lt_host_cpu_idle(const lt_host_cpu_times_t *cpu)
{
    return cpu == NULL ? 0u : cpu->idle;
}

int lt_host_parse_proc_stat(const char *text, lt_host_cpu_times_t *out_cpu,
                            uint32_t *out_cpu_count, lt_host_vmstat_t *out_vmstat)
{
    (void)text;
    if (out_cpu != NULL) {
        memset(out_cpu, 0, sizeof(*out_cpu));
    }
    if (out_cpu_count != NULL) {
        *out_cpu_count = 0u;
    }
    if (out_vmstat != NULL) {
        memset(out_vmstat, 0, sizeof(*out_vmstat));
    }
    return -ENOTSUP;
}

int lt_host_parse_meminfo(const char *text, lt_host_mem_t *out_mem)
{
    (void)text;
    if (out_mem != NULL) {
        memset(out_mem, 0, sizeof(*out_mem));
    }
    return -ENOTSUP;
}

int lt_host_parse_loadavg(const char *text, lt_host_load_t *out_load)
{
    (void)text;
    if (out_load != NULL) {
        memset(out_load, 0, sizeof(*out_load));
    }
    return -ENOTSUP;
}

int lt_host_parse_uptime(const char *text, lt_host_uptime_t *out_uptime)
{
    (void)text;
    if (out_uptime != NULL) {
        memset(out_uptime, 0, sizeof(*out_uptime));
    }
    return -ENOTSUP;
}

int lt_host_parse_vmstat(const char *text, lt_host_vmstat_t *out_vmstat)
{
    (void)text;
    if (out_vmstat != NULL) {
        memset(out_vmstat, 0, sizeof(*out_vmstat));
    }
    return -ENOTSUP;
}

int lt_host_parse_diskstats(const char *text, lt_host_disk_t *out_disks,
                            size_t max_disks, size_t *out_count)
{
    (void)text;
    (void)out_disks;
    (void)max_disks;
    if (out_count != NULL) {
        *out_count = 0u;
    }
    return -ENOTSUP;
}

int lt_host_parse_pressure(const char *text, lt_host_pressure_t *out_pressure)
{
    (void)text;
    if (out_pressure != NULL) {
        memset(out_pressure, 0, sizeof(*out_pressure));
    }
    return -ENOTSUP;
}

int lt_host_parse_file_nr(const char *text, lt_host_file_nr_t *out_file_nr)
{
    (void)text;
    if (out_file_nr != NULL) {
        memset(out_file_nr, 0, sizeof(*out_file_nr));
    }
    return -ENOTSUP;
}

int lt_host_parse_os_release(const char *text, lt_host_info_t *info)
{
    (void)text;
    if (info != NULL) {
        memset(info, 0, sizeof(*info));
    }
    return -ENOTSUP;
}

int lt_host_collect(lt_host_snapshot_t *out_snapshot)
{
    if (out_snapshot != NULL) {
        lt_host_snapshot_init(out_snapshot);
    }
    return -ENOTSUP;
}

/* ---- net ---- */

void lt_net_snapshot_init(lt_net_snapshot_t *snapshot)
{
    if (snapshot != NULL) {
        memset(snapshot, 0, sizeof(*snapshot));
    }
}

int lt_net_parse_proc_net_dev(const char *text, lt_net_snapshot_t *snapshot)
{
    (void)text;
    (void)snapshot;
    return -ENOTSUP;
}

int lt_net_parse_snmp(const char *text, lt_net_proto_counters_t *out_proto)
{
    (void)text;
    if (out_proto != NULL) {
        memset(out_proto, 0, sizeof(*out_proto));
    }
    return -ENOTSUP;
}

int lt_net_parse_sockstat(const char *text, lt_net_sockstat_t *out_sockstat)
{
    (void)text;
    if (out_sockstat != NULL) {
        memset(out_sockstat, 0, sizeof(*out_sockstat));
    }
    return -ENOTSUP;
}

int lt_net_parse_softnet_stat(const char *text, lt_net_softnet_t *out_softnet)
{
    (void)text;
    if (out_softnet != NULL) {
        memset(out_softnet, 0, sizeof(*out_softnet));
    }
    return -ENOTSUP;
}

int lt_net_parse_conntrack_count(const char *count_text, const char *max_text,
                                 lt_net_conntrack_t *out_conntrack)
{
    (void)count_text;
    (void)max_text;
    if (out_conntrack != NULL) {
        memset(out_conntrack, 0, sizeof(*out_conntrack));
    }
    return -ENOTSUP;
}

int lt_net_parse_nf_conntrack(const char *text, lt_net_conntrack_t *conntrack)
{
    (void)text;
    if (conntrack != NULL) {
        memset(conntrack, 0, sizeof(*conntrack));
    }
    return -ENOTSUP;
}

int lt_net_collect(lt_net_snapshot_t *out_snapshot)
{
    if (out_snapshot != NULL) {
        lt_net_snapshot_init(out_snapshot);
    }
    return -ENOTSUP;
}

int lt_net_read_file(const char *path, char *out, size_t out_size, size_t *out_len)
{
    (void)path;
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    if (out_len != NULL) {
        *out_len = 0u;
    }
    return -ENOTSUP;
}

/* ---- proc ---- */

const char *lt_proc_sort_name(lt_proc_sort_t sort)
{
    switch (sort) {
    case LT_PROC_SORT_MEM:
        return "mem";
    case LT_PROC_SORT_IO:
        return "io";
    case LT_PROC_SORT_FD:
        return "fd";
    case LT_PROC_SORT_PID:
        return "pid";
    case LT_PROC_SORT_CPU:
    default:
        return "cpu";
    }
}

lt_proc_sort_t lt_proc_parse_sort(const char *text)
{
    if (text == NULL) {
        return LT_PROC_SORT_CPU;
    }
    if (strcmp(text, "mem") == 0) {
        return LT_PROC_SORT_MEM;
    }
    if (strcmp(text, "io") == 0) {
        return LT_PROC_SORT_IO;
    }
    if (strcmp(text, "fd") == 0) {
        return LT_PROC_SORT_FD;
    }
    if (strcmp(text, "pid") == 0) {
        return LT_PROC_SORT_PID;
    }
    return LT_PROC_SORT_CPU;
}

int lt_proc_parse_stat(const char *text, lt_proc_info_t *proc)
{
    (void)text;
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
    }
    return -ENOTSUP;
}

int lt_proc_parse_status(const char *text, lt_proc_info_t *proc)
{
    (void)text;
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
    }
    return -ENOTSUP;
}

int lt_proc_parse_io(const char *text, lt_proc_info_t *proc)
{
    (void)text;
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
    }
    return -ENOTSUP;
}

int lt_proc_parse_cgroup(const char *text, lt_proc_info_t *proc)
{
    (void)text;
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
    }
    return -ENOTSUP;
}

int lt_proc_read_pid(int pid, lt_proc_info_t *out_proc)
{
    (void)pid;
    if (out_proc != NULL) {
        memset(out_proc, 0, sizeof(*out_proc));
    }
    return -ENOTSUP;
}

int lt_proc_list(lt_proc_info_t *out_procs, size_t max_procs, size_t *out_count)
{
    (void)out_procs;
    (void)max_procs;
    if (out_count != NULL) {
        *out_count = 0u;
    }
    return -ENOTSUP;
}

void lt_proc_sort(lt_proc_info_t *procs, size_t count, lt_proc_sort_t sort)
{
    (void)procs;
    (void)count;
    (void)sort;
}

/* ---- nflog ---- */

int lt_nflog_open(uint16_t group, uint32_t snaplen, lt_nflog_t **out_log)
{
    (void)group;
    (void)snaplen;
    if (out_log == NULL) {
        return -EINVAL;
    }
    *out_log = NULL;
    return -ENOTSUP;
}

void lt_nflog_free(lt_nflog_t *log)
{
    (void)log;
}

int lt_nflog_fd(const lt_nflog_t *log)
{
    (void)log;
    return -1;
}

int lt_nflog_recv(lt_nflog_t *log, lt_nflog_packet_t *out_packet)
{
    (void)log;
    if (out_packet != NULL) {
        memset(out_packet, 0, sizeof(*out_packet));
    }
    return -ENOTSUP;
}

int lt_nflog_parse_message(const void *data, size_t len, lt_nflog_packet_t *out_packet)
{
    (void)data;
    (void)len;
    if (out_packet != NULL) {
        memset(out_packet, 0, sizeof(*out_packet));
    }
    return -ENOTSUP;
}

lt_packet_hook_t lt_nflog_hook_from_prefix(const char *prefix)
{
    (void)prefix;
    return LT_PACKET_HOOK_UNKNOWN;
}

lt_packet_stage_t lt_nflog_stage_from_prefix(const char *prefix)
{
    (void)prefix;
    return LT_PACKET_STAGE_UNKNOWN;
}

/* ---- nft ---- */

void lt_nft_audit_options_defaults(lt_nft_audit_options_t *options)
{
    if (options != NULL) {
        memset(options, 0, sizeof(*options));
    }
}

int lt_nft_audit_build_command(lt_nft_action_t action, const lt_nft_audit_options_t *options,
                               char *out, size_t out_size)
{
    (void)action;
    (void)options;
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    return -ENOTSUP;
}

int lt_nft_audit_run(lt_nft_action_t action, const lt_nft_audit_options_t *options,
                     char *out, size_t out_size)
{
    (void)action;
    (void)options;
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    return -ENOTSUP;
}

void lt_nft_dns_redirect_options_defaults(lt_nft_dns_redirect_options_t *options)
{
    if (options != NULL) {
        memset(options, 0, sizeof(*options));
    }
}

int lt_nft_dns_redirect_build_command(lt_nft_action_t action, const lt_nft_dns_redirect_options_t *options,
                                      char *out, size_t out_size)
{
    (void)action;
    (void)options;
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    return -ENOTSUP;
}

int lt_nft_dns_redirect_run(lt_nft_action_t action, const lt_nft_dns_redirect_options_t *options,
                            char *out, size_t out_size)
{
    (void)action;
    (void)options;
    if (out != NULL && out_size > 0u) {
        out[0] = '\0';
    }
    return -ENOTSUP;
}

#endif /* !__linux__ */

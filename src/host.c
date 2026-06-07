#include <tools/host.h>

#include <tools/time.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

static int lt_host_read_file(const char *path, char *out, size_t out_size, size_t *out_len)
{
    int fd;
    size_t off = 0u;

    if (path == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -errno;
    }
    while (off + 1u < out_size) {
        ssize_t n = read(fd, out + off, out_size - off - 1u);
        if (n < 0) {
            int rc;
            if (errno == EINTR) {
                continue;
            }
            rc = -errno;
            close(fd);
            return rc;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    close(fd);
    out[off] = '\0';
    if (out_len != NULL) {
        *out_len = off;
    }
    return 0;
}

static void lt_host_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static char *lt_host_trim(char *text)
{
    char *end;

    while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
        text++;
    }
    end = text + strlen(text);
    while (end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
        end--;
    }
    *end = '\0';
    return text;
}

static uint64_t lt_host_parse_u64_after_key(const char *line)
{
    const char *p = line;

    while (*p != '\0' && *p != ' ' && *p != '\t') {
        p++;
    }
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return (uint64_t)strtoull(p, NULL, 10);
}

void lt_host_snapshot_init(lt_host_snapshot_t *snapshot)
{
    if (snapshot != NULL) {
        memset(snapshot, 0, sizeof(*snapshot));
        snapshot->time_ms = lt_time_wall_ms();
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
    if (cpu == NULL) {
        return 0u;
    }
    return cpu->idle + cpu->iowait;
}

int lt_host_parse_proc_stat(const char *text, lt_host_cpu_times_t *out_cpu,
                            uint32_t *out_cpu_count, lt_host_vmstat_t *out_vmstat)
{
    char *copy;
    char *save = NULL;
    char *line;
    uint32_t cpus = 0u;

    if (text == NULL || out_cpu == NULL) {
        return -EINVAL;
    }
    memset(out_cpu, 0, sizeof(*out_cpu));
    if (out_vmstat != NULL) {
        memset(out_vmstat, 0, sizeof(*out_vmstat));
    }
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        if (strncmp(line, "cpu ", 4u) == 0) {
            (void)sscanf(line,
                         "cpu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                         " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
                         " %" SCNu64 " %" SCNu64,
                         &out_cpu->user, &out_cpu->nice, &out_cpu->system, &out_cpu->idle,
                         &out_cpu->iowait, &out_cpu->irq, &out_cpu->softirq, &out_cpu->steal,
                         &out_cpu->guest, &out_cpu->guest_nice);
        } else if (strncmp(line, "cpu", 3u) == 0 && line[3] >= '0' && line[3] <= '9') {
            cpus++;
        } else if (out_vmstat != NULL) {
            if (strncmp(line, "ctxt ", 5u) == 0) {
                out_vmstat->ctxt = lt_host_parse_u64_after_key(line);
            } else if (strncmp(line, "processes ", 10u) == 0) {
                out_vmstat->processes = lt_host_parse_u64_after_key(line);
            } else if (strncmp(line, "procs_running ", 14u) == 0) {
                out_vmstat->procs_running = lt_host_parse_u64_after_key(line);
            } else if (strncmp(line, "procs_blocked ", 14u) == 0) {
                out_vmstat->procs_blocked = lt_host_parse_u64_after_key(line);
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (out_cpu_count != NULL) {
        *out_cpu_count = cpus;
    }
    free(copy);
    return 0;
}

int lt_host_parse_meminfo(const char *text, lt_host_mem_t *out_mem)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || out_mem == NULL) {
        return -EINVAL;
    }
    memset(out_mem, 0, sizeof(*out_mem));
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        uint64_t value = 0u;
        char key[64];

        if (sscanf(line, "%63[^:]: %" SCNu64, key, &value) == 2) {
            if (strcmp(key, "MemTotal") == 0) {
                out_mem->mem_total_kb = value;
            } else if (strcmp(key, "MemFree") == 0) {
                out_mem->mem_free_kb = value;
            } else if (strcmp(key, "MemAvailable") == 0) {
                out_mem->mem_available_kb = value;
            } else if (strcmp(key, "Buffers") == 0) {
                out_mem->buffers_kb = value;
            } else if (strcmp(key, "Cached") == 0) {
                out_mem->cached_kb = value;
            } else if (strcmp(key, "SwapTotal") == 0) {
                out_mem->swap_total_kb = value;
            } else if (strcmp(key, "SwapFree") == 0) {
                out_mem->swap_free_kb = value;
            } else if (strcmp(key, "Dirty") == 0) {
                out_mem->dirty_kb = value;
            } else if (strcmp(key, "Slab") == 0) {
                out_mem->slab_kb = value;
            } else if (strcmp(key, "CommitLimit") == 0) {
                out_mem->commit_limit_kb = value;
            } else if (strcmp(key, "Committed_AS") == 0) {
                out_mem->committed_as_kb = value;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return out_mem->mem_total_kb == 0u ? -EINVAL : 0;
}

int lt_host_parse_loadavg(const char *text, lt_host_load_t *out_load)
{
    unsigned long long runnable = 0u;
    unsigned long long total = 0u;
    unsigned long long last_pid = 0u;

    if (text == NULL || out_load == NULL) {
        return -EINVAL;
    }
    memset(out_load, 0, sizeof(*out_load));
    if (sscanf(text, "%lf %lf %lf %llu/%llu %llu",
               &out_load->load1, &out_load->load5, &out_load->load15,
               &runnable, &total, &last_pid) < 3) {
        return -EINVAL;
    }
    out_load->runnable = (uint64_t)runnable;
    out_load->total_threads = (uint64_t)total;
    out_load->last_pid = (uint64_t)last_pid;
    return 0;
}

int lt_host_parse_uptime(const char *text, lt_host_uptime_t *out_uptime)
{
    if (text == NULL || out_uptime == NULL) {
        return -EINVAL;
    }
    memset(out_uptime, 0, sizeof(*out_uptime));
    return sscanf(text, "%lf %lf", &out_uptime->uptime_seconds, &out_uptime->idle_seconds) == 2 ?
        0 : -EINVAL;
}

int lt_host_parse_vmstat(const char *text, lt_host_vmstat_t *out_vmstat)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || out_vmstat == NULL) {
        return -EINVAL;
    }
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        uint64_t value = 0u;
        char key[64];

        if (sscanf(line, "%63s %" SCNu64, key, &value) == 2) {
            if (strcmp(key, "pgfault") == 0) {
                out_vmstat->pgfault = value;
            } else if (strcmp(key, "pgmajfault") == 0) {
                out_vmstat->pgmajfault = value;
            } else if (strcmp(key, "pswpin") == 0) {
                out_vmstat->pswpin = value;
            } else if (strcmp(key, "pswpout") == 0) {
                out_vmstat->pswpout = value;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return 0;
}

int lt_host_parse_diskstats(const char *text, lt_host_disk_t *out_disks,
                            size_t max_disks, size_t *out_count)
{
    char *copy;
    char *save = NULL;
    char *line;
    size_t count = 0u;

    if (text == NULL || out_disks == NULL || max_disks == 0u) {
        return -EINVAL;
    }
    memset(out_disks, 0, sizeof(out_disks[0]) * max_disks);
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL && count < max_disks) {
        unsigned major = 0u;
        unsigned minor = 0u;
        char name[LT_HOST_TEXT_LEN];
        lt_host_disk_t disk;
        unsigned long long reads = 0u;
        unsigned long long read_sectors = 0u;
        unsigned long long read_time = 0u;
        unsigned long long writes = 0u;
        unsigned long long write_sectors = 0u;
        unsigned long long write_time = 0u;
        unsigned long long io_time = 0u;

        memset(&disk, 0, sizeof(disk));
        if (sscanf(line,
                   " %u %u %127s %llu %*u %llu %llu %llu %*u %llu %llu %*u %llu",
                   &major, &minor, name, &reads, &read_sectors, &read_time,
                   &writes, &write_sectors, &write_time, &io_time) >= 10) {
            (void)major;
            (void)minor;
            lt_host_copy(disk.name, sizeof(disk.name), name);
            disk.reads_completed = (uint64_t)reads;
            disk.read_sectors = (uint64_t)read_sectors;
            disk.read_time_ms = (uint64_t)read_time;
            disk.writes_completed = (uint64_t)writes;
            disk.write_sectors = (uint64_t)write_sectors;
            disk.write_time_ms = (uint64_t)write_time;
            disk.io_time_ms = (uint64_t)io_time;
            out_disks[count++] = disk;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    if (out_count != NULL) {
        *out_count = count;
    }
    return 0;
}

static int lt_host_parse_pressure_line(const char *line, double *avg10, double *avg60,
                                       double *avg300, uint64_t *total_us)
{
    const char *p;
    unsigned long long total = 0u;

    if (line == NULL || avg10 == NULL || avg60 == NULL || avg300 == NULL || total_us == NULL) {
        return -EINVAL;
    }
    p = strstr(line, "avg10=");
    if (p == NULL || sscanf(p, "avg10=%lf avg60=%lf avg300=%lf total=%llu",
                            avg10, avg60, avg300, &total) != 4) {
        return -EINVAL;
    }
    *total_us = (uint64_t)total;
    return 0;
}

int lt_host_parse_pressure(const char *text, lt_host_pressure_t *out_pressure)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || out_pressure == NULL) {
        return -EINVAL;
    }
    memset(out_pressure, 0, sizeof(*out_pressure));
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        if (strncmp(line, "some ", 5u) == 0) {
            if (lt_host_parse_pressure_line(line + 5u, &out_pressure->some_avg10,
                                            &out_pressure->some_avg60,
                                            &out_pressure->some_avg300,
                                            &out_pressure->some_total_us) == 0) {
                out_pressure->available = true;
            }
        } else if (strncmp(line, "full ", 5u) == 0) {
            if (lt_host_parse_pressure_line(line + 5u, &out_pressure->full_avg10,
                                            &out_pressure->full_avg60,
                                            &out_pressure->full_avg300,
                                            &out_pressure->full_total_us) == 0) {
                out_pressure->available = true;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return out_pressure->available ? 0 : -EINVAL;
}

int lt_host_parse_file_nr(const char *text, lt_host_file_nr_t *out_file_nr)
{
    unsigned long long allocated = 0u;
    unsigned long long unused = 0u;
    unsigned long long maxv = 0u;

    if (text == NULL || out_file_nr == NULL) {
        return -EINVAL;
    }
    memset(out_file_nr, 0, sizeof(*out_file_nr));
    if (sscanf(text, "%llu %llu %llu", &allocated, &unused, &maxv) != 3) {
        return -EINVAL;
    }
    out_file_nr->available = true;
    out_file_nr->allocated = (uint64_t)allocated;
    out_file_nr->unused = (uint64_t)unused;
    out_file_nr->max = (uint64_t)maxv;
    return 0;
}

int lt_host_parse_os_release(const char *text, lt_host_info_t *info)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || info == NULL) {
        return -EINVAL;
    }
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        if (strncmp(line, "PRETTY_NAME=", 12u) == 0) {
            char *value = line + 12u;
            size_t len;

            value = lt_host_trim(value);
            len = strlen(value);
            if (len >= 2u && value[0] == '"' && value[len - 1u] == '"') {
                value[len - 1u] = '\0';
                value++;
            }
            lt_host_copy(info->os_pretty, sizeof(info->os_pretty), value);
            break;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return info->os_pretty[0] == '\0' ? -ENOENT : 0;
}

static bool lt_host_fs_ignored(const char *fstype)
{
    static const char *ignored[] = {
        "proc", "sysfs", "devtmpfs", "devpts", "tmpfs", "cgroup", "cgroup2",
        "pstore", "securityfs", "debugfs", "tracefs", "configfs", "overlay",
        "autofs", "mqueue", "hugetlbfs", "fusectl", "binfmt_misc", "rootfs",
        "ramfs", "rpc_pipefs", "nsfs", "efivarfs", NULL
    };
    size_t i;

    if (fstype == NULL) {
        return false;
    }
    for (i = 0u; ignored[i] != NULL; i++) {
        if (strcmp(fstype, ignored[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void lt_host_collect_filesystems(lt_host_snapshot_t *snapshot)
{
    char buf[1024u * 1024u];
    char *copy;
    char *save = NULL;
    char *line;

    if (lt_host_read_file("/proc/self/mounts", buf, sizeof(buf), NULL) != 0) {
        return;
    }
    copy = (char *)malloc(strlen(buf) + 1u);
    if (copy == NULL) {
        return;
    }
    strcpy(copy, buf);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL && snapshot->filesystem_count < LT_HOST_MAX_FILESYSTEMS) {
        char source[LT_HOST_LONG_TEXT_LEN];
        char target[LT_HOST_LONG_TEXT_LEN];
        char fstype[LT_HOST_TEXT_LEN];
        struct statvfs st;

        if (sscanf(line, "%511s %511s %127s", source, target, fstype) == 3 &&
            !lt_host_fs_ignored(fstype) &&
            statvfs(target, &st) == 0) {
            lt_host_filesystem_t *fs = &snapshot->filesystems[snapshot->filesystem_count++];
            lt_host_copy(fs->source, sizeof(fs->source), source);
            lt_host_copy(fs->target, sizeof(fs->target), target);
            lt_host_copy(fs->fstype, sizeof(fs->fstype), fstype);
            fs->total_bytes = (uint64_t)st.f_blocks * (uint64_t)st.f_frsize;
            fs->free_bytes = (uint64_t)st.f_bfree * (uint64_t)st.f_frsize;
            fs->available_bytes = (uint64_t)st.f_bavail * (uint64_t)st.f_frsize;
            fs->files = (uint64_t)st.f_files;
            fs->files_free = (uint64_t)st.f_ffree;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
}

static int lt_host_read_double_attr(const char *path, double scale, double *out)
{
    char text[128];
    char *end = NULL;
    double value;
    int rc;

    if (out == NULL) {
        return -EINVAL;
    }
    rc = lt_host_read_file(path, text, sizeof(text), NULL);
    if (rc != 0) {
        return rc;
    }
    value = strtod(text, &end);
    if (end == text) {
        return -EINVAL;
    }
    *out = value / scale;
    return 0;
}

static void lt_host_add_sensor(lt_host_snapshot_t *snapshot, const char *name,
                               const char *kind, const char *unit, double value)
{
    lt_host_sensor_t *sensor;

    if (snapshot->sensor_count >= LT_HOST_MAX_SENSORS) {
        return;
    }
    sensor = &snapshot->sensors[snapshot->sensor_count++];
    lt_host_copy(sensor->name, sizeof(sensor->name), name);
    lt_host_copy(sensor->kind, sizeof(sensor->kind), kind);
    lt_host_copy(sensor->unit, sizeof(sensor->unit), unit);
    sensor->value = value;
}

static void lt_host_collect_thermal(lt_host_snapshot_t *snapshot)
{
    DIR *dir = opendir("/sys/class/thermal");
    struct dirent *ent;

    if (dir == NULL) {
        return;
    }
    while ((ent = readdir(dir)) != NULL) {
        char temp_path[512];
        char type_path[512];
        char type[LT_HOST_TEXT_LEN];
        double value;

        if (strncmp(ent->d_name, "thermal_zone", 12u) != 0) {
            continue;
        }
        (void)snprintf(temp_path, sizeof(temp_path), "/sys/class/thermal/%s/temp", ent->d_name);
        if (lt_host_read_double_attr(temp_path, 1000.0, &value) != 0) {
            continue;
        }
        (void)snprintf(type_path, sizeof(type_path), "/sys/class/thermal/%s/type", ent->d_name);
        if (lt_host_read_file(type_path, type, sizeof(type), NULL) != 0) {
            lt_host_copy(type, sizeof(type), ent->d_name);
        }
        lt_host_trim(type);
        lt_host_add_sensor(snapshot, type, "thermal", "celsius", value);
    }
    closedir(dir);
}

static void lt_host_collect_entropy(lt_host_snapshot_t *snapshot)
{
    char text[64];
    char *end = NULL;
    unsigned long long bits;

    if (lt_host_read_file("/proc/sys/kernel/random/entropy_avail", text, sizeof(text), NULL) != 0) {
        return;
    }
    bits = strtoull(text, &end, 10);
    if (end != text) {
        snapshot->entropy_available = true;
        snapshot->entropy_available_bits = (uint64_t)bits;
    }
}

int lt_host_collect(lt_host_snapshot_t *out_snapshot)
{
    char buf[1024u * 1024u];
    struct utsname uts;

    if (out_snapshot == NULL) {
        return -EINVAL;
    }
    lt_host_snapshot_init(out_snapshot);
    if (gethostname(out_snapshot->info.hostname, sizeof(out_snapshot->info.hostname)) != 0) {
        out_snapshot->info.hostname[0] = '\0';
    }
    if (uname(&uts) == 0) {
        lt_host_copy(out_snapshot->info.kernel, sizeof(out_snapshot->info.kernel), uts.release);
        lt_host_copy(out_snapshot->info.machine, sizeof(out_snapshot->info.machine), uts.machine);
    }
    if (lt_host_read_file("/etc/os-release", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_os_release(buf, &out_snapshot->info);
    }
    if (lt_host_read_file("/proc/stat", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_proc_stat(buf, &out_snapshot->cpu, &out_snapshot->cpu_count,
                                      &out_snapshot->vmstat);
    }
    if (lt_host_read_file("/proc/meminfo", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_meminfo(buf, &out_snapshot->mem);
    }
    if (lt_host_read_file("/proc/loadavg", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_loadavg(buf, &out_snapshot->load);
    }
    if (lt_host_read_file("/proc/uptime", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_uptime(buf, &out_snapshot->uptime);
    }
    if (lt_host_read_file("/proc/vmstat", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_vmstat(buf, &out_snapshot->vmstat);
    }
    if (lt_host_read_file("/proc/diskstats", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_diskstats(buf, out_snapshot->disks, LT_HOST_MAX_DISKS,
                                      &out_snapshot->disk_count);
    }
    if (lt_host_read_file("/proc/pressure/cpu", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_pressure(buf, &out_snapshot->cpu_pressure);
    }
    if (lt_host_read_file("/proc/pressure/memory", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_pressure(buf, &out_snapshot->memory_pressure);
    }
    if (lt_host_read_file("/proc/pressure/io", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_pressure(buf, &out_snapshot->io_pressure);
    }
    if (lt_host_read_file("/proc/sys/fs/file-nr", buf, sizeof(buf), NULL) == 0) {
        (void)lt_host_parse_file_nr(buf, &out_snapshot->file_nr);
    }
    lt_host_collect_entropy(out_snapshot);
    lt_host_collect_filesystems(out_snapshot);
    lt_host_collect_thermal(out_snapshot);
    return 0;
}

#include <tools/proc.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static long lt_proc_page_size(void)
{
    long page = sysconf(_SC_PAGESIZE);

    return page > 0 ? page : 4096;
}

static int lt_proc_read_file(const char *path, char *out, size_t out_size, size_t *out_len)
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

static void lt_proc_copy(char *dst, size_t dst_size, const char *src)
{
    if (dst != NULL && dst_size > 0u) {
        (void)snprintf(dst, dst_size, "%s", src == NULL ? "" : src);
    }
}

static bool lt_proc_is_pid_name(const char *name)
{
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    while (*name != '\0') {
        if (*name < '0' || *name > '9') {
            return false;
        }
        name++;
    }
    return true;
}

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
    if (text == NULL || strcmp(text, "cpu") == 0) {
        return LT_PROC_SORT_CPU;
    }
    if (strcmp(text, "mem") == 0 || strcmp(text, "memory") == 0) {
        return LT_PROC_SORT_MEM;
    }
    if (strcmp(text, "io") == 0) {
        return LT_PROC_SORT_IO;
    }
    if (strcmp(text, "fd") == 0 || strcmp(text, "fds") == 0) {
        return LT_PROC_SORT_FD;
    }
    if (strcmp(text, "pid") == 0) {
        return LT_PROC_SORT_PID;
    }
    return LT_PROC_SORT_CPU;
}

int lt_proc_parse_stat(const char *text, lt_proc_info_t *proc)
{
    const char *openp;
    const char *closep;
    char comm[LT_PROC_TEXT_LEN];
    char *rest_copy;
    char *save = NULL;
    char *tok;
    char state = '?';
    int pid = 0;
    int ppid = 0;
    unsigned long long utime = 0u;
    unsigned long long stime = 0u;
    unsigned long long threads = 0u;
    unsigned long long vsize = 0u;
    long long rss_pages = 0;
    int field = 0;
    int n;

    if (text == NULL || proc == NULL) {
        return -EINVAL;
    }
    openp = strchr(text, '(');
    closep = strrchr(text, ')');
    if (openp == NULL || closep == NULL || closep <= openp ||
        sscanf(text, "%d", &pid) != 1) {
        return -EINVAL;
    }
    n = (int)(closep - openp - 1);
    if (n < 0) {
        return -EINVAL;
    }
    if ((size_t)n >= sizeof(comm)) {
        n = (int)sizeof(comm) - 1;
    }
    memcpy(comm, openp + 1, (size_t)n);
    comm[n] = '\0';
    rest_copy = (char *)malloc(strlen(closep + 2) + 1u);
    if (rest_copy == NULL) {
        return -ENOMEM;
    }
    strcpy(rest_copy, closep + 2);
    tok = strtok_r(rest_copy, " \t\r\n", &save);
    while (tok != NULL) {
        switch (field) {
        case 0:
            state = tok[0];
            break;
        case 1:
            ppid = atoi(tok);
            break;
        case 11:
            utime = strtoull(tok, NULL, 10);
            break;
        case 12:
            stime = strtoull(tok, NULL, 10);
            break;
        case 17:
            threads = strtoull(tok, NULL, 10);
            break;
        case 20:
            vsize = strtoull(tok, NULL, 10);
            break;
        case 21:
            rss_pages = strtoll(tok, NULL, 10);
            break;
        default:
            break;
        }
        field++;
        tok = strtok_r(NULL, " \t\r\n", &save);
    }
    free(rest_copy);
    if (field <= 21) {
        return -EINVAL;
    }
    proc->pid = pid;
    proc->ppid = ppid;
    proc->state = state;
    lt_proc_copy(proc->comm, sizeof(proc->comm), comm);
    proc->utime = (uint64_t)utime;
    proc->stime = (uint64_t)stime;
    proc->threads = (uint64_t)threads;
    proc->vsize_bytes = (uint64_t)vsize;
    proc->rss_bytes = rss_pages > 0 ? (uint64_t)rss_pages * (uint64_t)lt_proc_page_size() : 0u;
    return 0;
}

int lt_proc_parse_status(const char *text, lt_proc_info_t *proc)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || proc == NULL) {
        return -EINVAL;
    }
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        unsigned long long value = 0u;

        if (strncmp(line, "Uid:", 4u) == 0) {
            if (sscanf(line + 4, "%llu", &value) == 1) {
                proc->uid = (uid_t)value;
            }
        } else if (strncmp(line, "PPid:", 5u) == 0) {
            if (sscanf(line + 5, "%llu", &value) == 1) {
                proc->ppid = (int)value;
            }
        } else if (strncmp(line, "Threads:", 8u) == 0) {
            if (sscanf(line + 8, "%llu", &value) == 1) {
                proc->threads = (uint64_t)value;
            }
        } else if (strncmp(line, "VmRSS:", 6u) == 0) {
            if (sscanf(line + 6, "%llu", &value) == 1) {
                proc->rss_bytes = (uint64_t)value * 1024u;
            }
        } else if (strncmp(line, "VmSize:", 7u) == 0) {
            if (sscanf(line + 7, "%llu", &value) == 1) {
                proc->vsize_bytes = (uint64_t)value * 1024u;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return 0;
}

int lt_proc_parse_io(const char *text, lt_proc_info_t *proc)
{
    char *copy;
    char *save = NULL;
    char *line;

    if (text == NULL || proc == NULL) {
        return -EINVAL;
    }
    copy = (char *)malloc(strlen(text) + 1u);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, text);
    line = strtok_r(copy, "\n", &save);
    while (line != NULL) {
        unsigned long long value = 0u;

        if (sscanf(line, "read_bytes: %llu", &value) == 1) {
            proc->read_bytes = (uint64_t)value;
        } else if (sscanf(line, "write_bytes: %llu", &value) == 1) {
            proc->write_bytes = (uint64_t)value;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(copy);
    return 0;
}

int lt_proc_parse_cgroup(const char *text, lt_proc_info_t *proc)
{
    const char *path;
    const char *nl;

    if (text == NULL || proc == NULL) {
        return -EINVAL;
    }
    path = strrchr(text, ':');
    if (path == NULL) {
        return -EINVAL;
    }
    path++;
    nl = strchr(path, '\n');
    if (nl == NULL) {
        lt_proc_copy(proc->cgroup, sizeof(proc->cgroup), path);
    } else {
        size_t len = (size_t)(nl - path);
        if (len >= sizeof(proc->cgroup)) {
            len = sizeof(proc->cgroup) - 1u;
        }
        memcpy(proc->cgroup, path, len);
        proc->cgroup[len] = '\0';
    }
    return 0;
}

static void lt_proc_read_cmdline(int pid, lt_proc_info_t *proc)
{
    char path[64];
    char data[LT_PROC_LONG_TEXT_LEN];
    size_t len = 0u;
    size_t i;

    (void)snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    if (lt_proc_read_file(path, data, sizeof(data), &len) != 0 || len == 0u) {
        lt_proc_copy(proc->cmdline, sizeof(proc->cmdline), proc->comm);
        return;
    }
    for (i = 0u; i < len; i++) {
        if (data[i] == '\0') {
            data[i] = ' ';
        }
    }
    while (len > 0u && data[len - 1u] == ' ') {
        len--;
    }
    data[len] = '\0';
    lt_proc_copy(proc->cmdline, sizeof(proc->cmdline), data);
}

static void lt_proc_read_fd_count(int pid, lt_proc_info_t *proc)
{
    char path[64];
    DIR *dir;
    struct dirent *ent;
    uint64_t count = 0u;

    (void)snprintf(path, sizeof(path), "/proc/%d/fd", pid);
    dir = opendir(path);
    if (dir == NULL) {
        return;
    }
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            count++;
        }
    }
    closedir(dir);
    proc->fd_count = count;
}

static void lt_proc_read_oom_score(int pid, lt_proc_info_t *proc)
{
    char path[64];
    char text[64];

    (void)snprintf(path, sizeof(path), "/proc/%d/oom_score", pid);
    if (lt_proc_read_file(path, text, sizeof(text), NULL) == 0) {
        proc->oom_score = atoi(text);
    }
}

int lt_proc_read_pid(int pid, lt_proc_info_t *out_proc)
{
    char path[64];
    char buf[8192];
    int rc;

    if (pid <= 0 || out_proc == NULL) {
        return -EINVAL;
    }
    memset(out_proc, 0, sizeof(*out_proc));
    out_proc->pid = pid;
    out_proc->oom_score = -1;
    (void)snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    rc = lt_proc_read_file(path, buf, sizeof(buf), NULL);
    if (rc != 0) {
        return rc;
    }
    rc = lt_proc_parse_stat(buf, out_proc);
    if (rc != 0) {
        return rc;
    }
    (void)snprintf(path, sizeof(path), "/proc/%d/status", pid);
    if (lt_proc_read_file(path, buf, sizeof(buf), NULL) == 0) {
        (void)lt_proc_parse_status(buf, out_proc);
    }
    (void)snprintf(path, sizeof(path), "/proc/%d/io", pid);
    if (lt_proc_read_file(path, buf, sizeof(buf), NULL) == 0) {
        (void)lt_proc_parse_io(buf, out_proc);
    }
    (void)snprintf(path, sizeof(path), "/proc/%d/cgroup", pid);
    if (lt_proc_read_file(path, buf, sizeof(buf), NULL) == 0) {
        (void)lt_proc_parse_cgroup(buf, out_proc);
    }
    lt_proc_read_cmdline(pid, out_proc);
    lt_proc_read_fd_count(pid, out_proc);
    lt_proc_read_oom_score(pid, out_proc);
    return 0;
}

int lt_proc_list(lt_proc_info_t *out_procs, size_t max_procs, size_t *out_count)
{
    DIR *dir;
    struct dirent *ent;
    size_t count = 0u;

    if (out_procs == NULL || max_procs == 0u) {
        return -EINVAL;
    }
    dir = opendir("/proc");
    if (dir == NULL) {
        return -errno;
    }
    while ((ent = readdir(dir)) != NULL && count < max_procs) {
        int pid;

        if (!lt_proc_is_pid_name(ent->d_name)) {
            continue;
        }
        pid = atoi(ent->d_name);
        if (lt_proc_read_pid(pid, &out_procs[count]) == 0) {
            count++;
        }
    }
    closedir(dir);
    if (out_count != NULL) {
        *out_count = count;
    }
    return 0;
}

static uint64_t lt_proc_sort_value(const lt_proc_info_t *proc, lt_proc_sort_t sort)
{
    switch (sort) {
    case LT_PROC_SORT_MEM:
        return proc->rss_bytes;
    case LT_PROC_SORT_IO:
        return proc->read_bytes + proc->write_bytes;
    case LT_PROC_SORT_FD:
        return proc->fd_count;
    case LT_PROC_SORT_PID:
        return (uint64_t)proc->pid;
    case LT_PROC_SORT_CPU:
    default:
        return proc->utime + proc->stime;
    }
}

static lt_proc_sort_t g_lt_proc_sort = LT_PROC_SORT_CPU;

static int lt_proc_compare(const void *a, const void *b)
{
    const lt_proc_info_t *pa = (const lt_proc_info_t *)a;
    const lt_proc_info_t *pb = (const lt_proc_info_t *)b;
    uint64_t va = lt_proc_sort_value(pa, g_lt_proc_sort);
    uint64_t vb = lt_proc_sort_value(pb, g_lt_proc_sort);

    if (g_lt_proc_sort == LT_PROC_SORT_PID) {
        return pa->pid - pb->pid;
    }
    if (va < vb) {
        return 1;
    }
    if (va > vb) {
        return -1;
    }
    return pa->pid - pb->pid;
}

void lt_proc_sort(lt_proc_info_t *procs, size_t count, lt_proc_sort_t sort)
{
    if (procs == NULL || count == 0u) {
        return;
    }
    g_lt_proc_sort = sort;
    qsort(procs, count, sizeof(procs[0]), lt_proc_compare);
}

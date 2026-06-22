#include <tools/proc.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
int main(void)
{
    static const char stat_text[] =
        "123 (demo worker) S 1 2 3 4 5 0 0 0 0 0 11 22 0 0 20 0 4 0 100 409600 10 0 0\n";
    static const char status_text[] =
        "Name:\tdemo\n"
        "State:\tS (sleeping)\n"
        "PPid:\t7\n"
        "Uid:\t1000\t1000\t1000\t1000\n"
        "VmSize:\t2048 kB\n"
        "VmRSS:\t1024 kB\n"
        "Threads:\t3\n";
    static const char io_text[] =
        "read_bytes: 4096\n"
        "write_bytes: 8192\n";
    static const char cgroup_text[] =
        "0::/system.slice/demo.service\n";
    lt_proc_info_t proc;
    lt_proc_info_t procs[3];

    memset(&proc, 0, sizeof(proc));
    CHECK(lt_proc_parse_stat(stat_text, &proc) == 0);
    CHECK(proc.pid == 123 && proc.ppid == 1 && proc.state == 'S');
    CHECK(strcmp(proc.comm, "demo worker") == 0);
    CHECK(proc.utime == 11u && proc.stime == 22u);
    CHECK(proc.threads == 4u);
    CHECK(proc.vsize_bytes == 409600u);
    CHECK(proc.rss_bytes > 0u);

    CHECK(lt_proc_parse_status(status_text, &proc) == 0);
    CHECK(proc.ppid == 7);
    CHECK(proc.uid == 1000u);
    CHECK(proc.threads == 3u);
    CHECK(proc.vsize_bytes == 2048u * 1024u);
    CHECK(proc.rss_bytes == 1024u * 1024u);

    CHECK(lt_proc_parse_io(io_text, &proc) == 0);
    CHECK(proc.read_bytes == 4096u && proc.write_bytes == 8192u);
    CHECK(lt_proc_parse_cgroup(cgroup_text, &proc) == 0);
    CHECK(strcmp(proc.cgroup, "/system.slice/demo.service") == 0);

    CHECK(strcmp(lt_proc_sort_name(LT_PROC_SORT_MEM), "mem") == 0);
    CHECK(lt_proc_parse_sort("fd") == LT_PROC_SORT_FD);
    CHECK(lt_proc_parse_sort("memory") == LT_PROC_SORT_MEM);
    CHECK(lt_proc_parse_stat("bad", &proc) == -EINVAL);

    memset(procs, 0, sizeof(procs));
    procs[0].pid = 10;
    procs[0].rss_bytes = 100;
    procs[0].fd_count = 2;
    procs[0].utime = 1;
    procs[1].pid = 20;
    procs[1].rss_bytes = 300;
    procs[1].fd_count = 1;
    procs[1].utime = 10;
    procs[2].pid = 5;
    procs[2].rss_bytes = 200;
    procs[2].fd_count = 9;
    procs[2].utime = 2;
    lt_proc_sort(procs, 3u, LT_PROC_SORT_MEM);
    CHECK(procs[0].pid == 20 && procs[1].pid == 5 && procs[2].pid == 10);
    lt_proc_sort(procs, 3u, LT_PROC_SORT_PID);
    CHECK(procs[0].pid == 5 && procs[2].pid == 20);

    CHECK(lt_proc_read_pid(0, &proc) == -EINVAL);
    return 0;
}
#else
/* Linux /proc, netlink, and nft ABIs are unavailable off Linux; the
 * collector APIs return -ENOTSUP. Skip the fixture tests (77 = CTest SKIP). */
int main(void)
{
    return 77;
}
#endif

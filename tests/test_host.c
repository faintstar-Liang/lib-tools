#include <tools/host.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

#ifdef __linux__
int main(void)
{
    static const char proc_stat[] =
        "cpu  100 1 20 300 4 5 6 7 8 9\n"
        "cpu0 50 0 10 150 2 3 4 5 0 0\n"
        "cpu1 50 1 10 150 2 2 2 2 0 0\n"
        "ctxt 12345\n"
        "processes 77\n"
        "procs_running 2\n"
        "procs_blocked 1\n";
    static const char meminfo[] =
        "MemTotal:        1000000 kB\n"
        "MemFree:          100000 kB\n"
        "MemAvailable:     700000 kB\n"
        "Buffers:           10000 kB\n"
        "Cached:           200000 kB\n"
        "SwapTotal:        500000 kB\n"
        "SwapFree:         400000 kB\n"
        "Dirty:              1024 kB\n"
        "Slab:              2048 kB\n"
        "CommitLimit:     1500000 kB\n"
        "Committed_AS:     300000 kB\n";
    static const char vmstat[] =
        "pgfault 1000\n"
        "pgmajfault 7\n"
        "pswpin 3\n"
        "pswpout 4\n";
    static const char diskstats[] =
        "   8       0 sda 10 1 200 30 40 2 800 90 0 100 120\n"
        " 259       0 nvme0n1 100 0 5000 60 200 0 9000 70 0 80 90\n";
    static const char pressure[] =
        "some avg10=1.23 avg60=0.50 avg300=0.10 total=123456\n"
        "full avg10=0.20 avg60=0.10 avg300=0.00 total=789\n";
    static const char osrel[] =
        "NAME=TestOS\n"
        "PRETTY_NAME=\"Test OS 1.0\"\n";
    lt_host_cpu_times_t cpu;
    lt_host_vmstat_t vm;
    lt_host_mem_t mem;
    lt_host_load_t load;
    lt_host_uptime_t uptime;
    lt_host_disk_t disks[4];
    lt_host_pressure_t psi;
    lt_host_file_nr_t files;
    lt_host_info_t info;
    lt_host_snapshot_t live;
    uint32_t cpu_count = 0;
    size_t disk_count = 0;

    CHECK(lt_host_parse_proc_stat(proc_stat, &cpu, &cpu_count, &vm) == 0);
    CHECK(cpu_count == 2u);
    CHECK(cpu.user == 100u && cpu.idle == 300u && cpu.guest_nice == 9u);
    CHECK(lt_host_cpu_total(&cpu) == 460u);
    CHECK(lt_host_cpu_idle(&cpu) == 304u);
    CHECK(vm.ctxt == 12345u && vm.processes == 77u);
    CHECK(vm.procs_running == 2u && vm.procs_blocked == 1u);

    CHECK(lt_host_parse_meminfo(meminfo, &mem) == 0);
    CHECK(mem.mem_total_kb == 1000000u);
    CHECK(mem.mem_available_kb == 700000u);
    CHECK(mem.swap_free_kb == 400000u);
    CHECK(mem.committed_as_kb == 300000u);

    CHECK(lt_host_parse_loadavg("0.12 0.34 0.56 2/345 999\n", &load) == 0);
    CHECK(load.runnable == 2u && load.total_threads == 345u && load.last_pid == 999u);
    CHECK(lt_host_parse_uptime("123.45 678.90\n", &uptime) == 0);
    CHECK(uptime.uptime_seconds > 123.0 && uptime.idle_seconds > 678.0);

    memset(&vm, 0, sizeof(vm));
    CHECK(lt_host_parse_vmstat(vmstat, &vm) == 0);
    CHECK(vm.pgfault == 1000u && vm.pgmajfault == 7u);
    CHECK(vm.pswpin == 3u && vm.pswpout == 4u);

    CHECK(lt_host_parse_diskstats(diskstats, disks, 4u, &disk_count) == 0);
    CHECK(disk_count == 2u);
    CHECK(strcmp(disks[0].name, "sda") == 0);
    CHECK(disks[0].reads_completed == 10u && disks[0].read_sectors == 200u);
    CHECK(disks[0].writes_completed == 40u && disks[0].write_sectors == 800u);
    CHECK(disks[0].io_time_ms == 100u);

    CHECK(lt_host_parse_pressure(pressure, &psi) == 0);
    CHECK(psi.available);
    CHECK(psi.some_total_us == 123456u && psi.full_total_us == 789u);
    CHECK(lt_host_parse_file_nr("100 20 1000\n", &files) == 0);
    CHECK(files.available && files.allocated == 100u && files.unused == 20u && files.max == 1000u);

    memset(&info, 0, sizeof(info));
    CHECK(lt_host_parse_os_release(osrel, &info) == 0);
    CHECK(strcmp(info.os_pretty, "Test OS 1.0") == 0);
    CHECK(lt_host_parse_meminfo("MemFree: 1 kB\n", &mem) == -EINVAL);

    lt_host_snapshot_init(&live);
    CHECK(lt_host_collect(&live) == 0);
    CHECK(live.time_ms > 0);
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

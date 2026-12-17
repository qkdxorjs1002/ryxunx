/* SPDX-License-Identifier: GPL-2.0-only */
/* One laptop pack. Send measurements only. Never forward a manufacturer
 * serial, Linux device path, power-supply name, or a guessed capacity. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include "battery_proto.h"
#include "rx_battery_convert.h"

static volatile sig_atomic_t stopping;
static void finish(int sig) { (void)sig; stopping = 1; }

static int read_text(int dir, const char *key, char *buf, size_t bytes)
{
    int fd = openat(dir, key, O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, bytes);
    close(fd);
    if (n <= 0 || (size_t)n == bytes) return -1;
    if (buf[n-1] == '\n') --n;
    buf[n] = 0;
    return n ? 0 : -1;
}

static int measure(int dir, const char *key)
{
    char buf[32], *end;
    if (read_text(dir,key,buf,sizeof(buf))) return -1;
    errno=0;
    long result = strtol(buf,&end,10);
    if (errno || *end || end == buf || result < 0 || result > INT_MAX) return -1;
    return (int)result;
}

static int snapshot(const char *path, struct xbat_state *out)
{
    DIR *root=opendir(path);
    struct fki_power sample={.online=-1, .present=-1, .charging=-1, .percent=-1};
    int design=-1, packs=0, full=0;
    if (!root) return -1;
    for (struct dirent *e; (e=readdir(root)); ) {
        if (e->d_name[0]=='.') continue;
        int d=openat(dirfd(root),e->d_name,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
        if (d<0) continue;
        char type[48], status[36];
        if (read_text(d,"type",type,sizeof(type))) {
            close(d);
            continue;
        }
        if (!strcmp(type,"Mains") || !strncmp(type,"USB",3)) {
            int online=measure(d,"online");
            if ((online==1 || online==0) && online>sample.online) sample.online=online;
        } else if (!strcmp(type,"Battery") && measure(d,"present")==1 &&
                   !read_text(d,"status",status,sizeof(status))) {
            char scope[32];
            if (!read_text(d,"scope",scope,sizeof(scope)) && !strcmp(scope,"Device")) {
                close(d);
                continue;
            }
            ++packs;
            sample.present=1;
            sample.percent=measure(d,"capacity");
            sample.direction=!strcmp(status,"Discharging") ? -1 : !strcmp(status,"Charging");
            sample.charging=sample.direction>0;
            full=!strcmp(status,"Full");
            sample.design_uv=measure(d,"voltage_min_design");
            sample.voltage_uv=measure(d,"voltage_now");
            sample.charge_uah=measure(d,"charge_now");
            sample.full_uah=measure(d,"charge_full");
            sample.energy_uwh=measure(d,"energy_now");
            sample.full_uwh=measure(d,"energy_full");
            sample.current_ua=measure(d,"current_now");
            sample.power_uw=measure(d,"power_now");
            sample.cycles=measure(d,"cycle_count");
            sample.remaining_sec=measure(d,sample.charging?"time_to_full_now":"time_to_empty_now");
            design=rx_milli(measure(d,"charge_full_design"));
            if (design<=0)
                design=rx_per_volt(measure(d,"energy_full_design"),sample.design_uv);
        }
        close(d);
    }
    closedir(root);
    struct rx_battery b=rx_convert_battery(&sample);
    if (packs!=1 || !rx_battery_valid(&b) || b.online<0 || b.percent<0 || b.full_mah<=0 ||
        b.voltage_mv<=0 || (b.charging && !b.online) || (sample.direction && !(b.flags & RX_CURRENT_VALID))) {
        static int warned;
        if (!warned) {
            fprintf(stderr,"RX POWER waiting packs=%d ac=%d level=%d charging=%d "
                    "full=%d voltage=%d current_valid=%u\n", packs, b.online,
                    b.percent, b.charging, b.full_mah, b.voltage_mv, b.flags & RX_CURRENT_VALID);
            warned=1;
        }
        return -1;
    }
    *out=(struct xbat_state){
        .magic=XBAT_MAGIC, .flags=XBAT_BATT_PRESENT|(b.online?XBAT_AC_ONLINE:0)|
            (b.charging?XBAT_CHARGING:0)|(full?XBAT_FULLY_CHARGED:0),
        .pct=b.percent, .current_mah=b.current_mah, .max_mah=b.full_mah,
        .design_mah=design>0?design:0, .voltage_mv=b.voltage_mv,
        .amperage_ma=b.amperage_ma, .time_min=b.minutes,
        .cycle_count=b.cycles>0?b.cycles:0,
    };
    return 0;
}

static void describe(const struct xbat_state *s)
{
    printf("RX POWER host level=%u ac=%u capacity=%u full=%u current=%d\n",
           s->pct,!!(s->flags & XBAT_AC_ONLINE),s->current_mah,s->max_mah,s->amperage_ma);
    fflush(stdout);
}

int main(int argc, char **argv)
{
    struct xbat_state cur, prev={0};
    if (argc==3 && !strcmp(argv[1],"--check")) {
        if (snapshot(argv[2],&cur)) return 1;
        describe(&cur);
        return 0;
    }
    if (argc!=1) return 2;
    signal(SIGTERM,finish);
    signal(SIGINT,finish);
    signal(SIGPIPE,SIG_IGN);
    int fd=open("/dev/xnu-chan0", O_WRONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) { perror("RX POWER channel open"); return 1; }
    /* A character device exists as soon as FKI loads. Its write side
     * becomes ready only after IOKit has matched and opened channel 0. */
    struct pollfd p={.fd=fd, .events=POLLOUT};
    unsigned age=0;
    while (!stopping) {
        int ready=poll(&p,1,1000);
        if (ready<0 && errno==EINTR) continue;
        if (ready<0 || p.revents&(POLLERR|POLLNVAL)) { close(fd); return 1; }
        if (p.revents&POLLHUP) break;
        if (!(p.revents&POLLOUT)) continue;
        if (!snapshot("/sys/class/power_supply",&cur) &&
            (memcmp(&prev,&cur,sizeof(prev))!=0 || ++age>=4)) {
            size_t done=0;
            while (done<sizeof(cur)) {
                ssize_t n=write(fd,(uint8_t *)&cur+done,sizeof(cur)-done);
                if (n<0 && errno==EINTR && !stopping) continue;
                if (n<0 && errno==EAGAIN && !stopping) {
                    int rc=poll(&p,1,1000);
                    if (!rc || (rc>0 && (p.revents&POLLOUT))) continue;
                    close(fd);
                    return (stopping || (p.revents&POLLHUP))?0:1;
                }
                if (n<=0) {
                    if (!stopping && errno!=EPIPE) perror("RX POWER channel write");
                    int ended=(n<0 && errno==EPIPE);
                    close(fd);
                    return (stopping || ended)?0:1;
                }
                done+=(size_t)n;
            }
            if (memcmp(&prev,&cur,sizeof(prev))) describe(&cur);
            prev=cur;
            age=0;
        }
        sleep(1);
    }
    close(fd);
    return 0;
}

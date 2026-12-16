// SPDX-License-Identifier: GPL-2.0-only
/* Run only in the disposable test guest. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

struct ranges { uint64_t addr, count; };
#define FOREIGN _IOW('X', 4, struct ranges)
#define HELD _IOW('X', 5, struct ranges)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "service:%d %s (errno %d)\n", \
	__LINE__, #x, errno); return 1; } } while (0)

int main(void)
{
	int ctl = open("/dev/xnu-hostcall", O_RDWR | O_CLOEXEC);
	int chan = open("/dev/xnu-chan1", O_RDWR | O_CLOEXEC);
	uint64_t req[2], r[2];
	struct ranges pages = { (uintptr_t)r, 1 };
	char buf[8], reply[11];
	int status, fd;
	char *p;
	pid_t child;

	CHECK(ctl >= 0 && chan >= 0);
	child = fork();
	CHECK(child >= 0);
	if (!child) {
		execl("/bin/busybox", "insmod", "/rx_test.ko", NULL);
		_exit(127);
	}
	alarm(15);
	CHECK(read(ctl, req, sizeof(req)) == sizeof(req));
	CHECK(read(chan, buf, 8) == 8 && !memcmp(buf, "from-fki", 8));
	CHECK(write(chan, "from-svc", 8) == 8);
	r[0] = req[1] + 8192;
	r[1] = 4096;
	CHECK(ioctl(ctl, HELD, &pages) == -1 && errno == EFAULT);
	r[0] = req[1];
	CHECK(ioctl(ctl, HELD, &pages) == 0);
	fd = ioctl(ctl, FOREIGN, &pages);
	CHECK(fd >= 0 && ioctl(ctl, HELD, &pages) == 1);
	p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(p != MAP_FAILED);
	memcpy(p, "shared", 6);
	CHECK(munmap(p, 4096) == 0 && close(fd) == 0);
	CHECK(ioctl(ctl, HELD, &pages) == 0);
	memcpy(reply, req, 8);
	memcpy(reply + 8, "ack", 3);
	reply[0] ^= 1;
	CHECK(write(ctl, reply, sizeof(reply)) < 0 && errno == ESTALE);
	reply[0] ^= 1;
	CHECK(write(ctl, reply, sizeof(reply)) == sizeof(reply));
	CHECK(waitpid(child, &status, 0) == child);
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	puts("RX PASS fki cpu=128-roundtrips time file channel hostcall shared-page bounds");
	return 0;
}

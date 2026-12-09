/* SPDX-License-Identifier: GPL-3.0-or-later */
/* /dev/input/event* scanner and kernel-only NETLINK_KOBJECT_UEVENT monitor
 * for input hotplug (zero libudev dependency). */
#include "input_internal.h"
#include <dirent.h>
#include <errno.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static bool parse_event_num(const char *name, unsigned long *out_num) {
	if (!name || strncmp(name, "event", 5) != 0 || name[5] == '\0')
		return false;
	const char *p = name + 5;
	unsigned long val = 0;
	while (*p) {
		if (*p < '0' || *p > '9')
			return false;
		if (val > 100000UL)
			return false;
		val = val * 10UL + (unsigned long)(*p - '0');
		p++;
	}
	*out_num = val;
	return true;
}

static int cmp_event_path(const void *a, const void *b) {
	const char *pa = (const char *)a;
	const char *pb = (const char *)b;
	const char *ba = strrchr(pa, '/');
	const char *bb = strrchr(pb, '/');
	unsigned long na = 0, nb = 0;
	if (ba && bb && parse_event_num(ba + 1, &na) && parse_event_num(bb + 1, &nb)) {
		if (na < nb)
			return -1;
		if (na > nb)
			return 1;
		return 0;
	}
	return strcmp(pa, pb);
}

int tp_input_scan_dev_dir(char paths[][TP_INPUT_PATH_MAX], size_t max_paths) {
	if (!paths || max_paths == 0)
		return 0;
	DIR *dir = opendir("/dev/input");
	if (!dir)
		return -1;

	size_t count = 0;
	struct dirent *ent;
	while ((ent = readdir(dir)) != NULL && count < max_paths) {
		unsigned long num = 0;
		if (!parse_event_num(ent->d_name, &num))
			continue;
		int n = snprintf(paths[count], TP_INPUT_PATH_MAX,
			"/dev/input/%s", ent->d_name);
		if (n > 0 && (size_t)n < TP_INPUT_PATH_MAX)
			count++;
	}
	closedir(dir);

	if (count > 1)
		qsort(paths, count, TP_INPUT_PATH_MAX, cmp_event_path);
	return (int)count;
}

int tp_input_uevent_open(void) {
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
		NETLINK_KOBJECT_UEVENT);
	if (fd < 0)
		return -1;

	struct sockaddr_nl sa;
	memset(&sa, 0, sizeof(sa));
	sa.nl_family = AF_NETLINK;
	sa.nl_groups = 1; /* Kernel uevents only */

	if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

bool tp_input_uevent_read(int netlink_fd,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz) {
	if (netlink_fd < 0 || !out_action || action_sz == 0 ||
		!out_devpath || devpath_sz == 0)
		return false;

	char buf[2048];
	for (;;) {
		struct sockaddr_nl sa;
		struct iovec iov = {.iov_base = buf, .iov_len = sizeof(buf) - 1};
		struct msghdr msg;
		memset(&msg, 0, sizeof(msg));
		msg.msg_name = &sa;
		msg.msg_namelen = sizeof(sa);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;

		ssize_t n;
		do {
			n = recvmsg(netlink_fd, &msg, 0);
		} while (n < 0 && errno == EINTR);

		if (n <= 0)
			return false;

		/* Reject userspace-spoofed netlink messages. */
		if (sa.nl_pid != 0)
			continue;

		buf[n] = '\0';

		const char *action = NULL;
		const char *subsystem = NULL;
		const char *devname = NULL;

		size_t off = 0;
		while (off < (size_t)n) {
			const char *line = buf + off;
			size_t len = strlen(line);
			if (strncmp(line, "ACTION=", 7) == 0)
				action = line + 7;
			else if (strncmp(line, "SUBSYSTEM=", 10) == 0)
				subsystem = line + 10;
			else if (strncmp(line, "DEVNAME=", 8) == 0)
				devname = line + 8;
			off += len + 1;
		}

		if (!action || !subsystem || !devname)
			continue;
		if (strcmp(subsystem, "input") != 0)
			continue;
		if (strcmp(action, "add") != 0 && strcmp(action, "remove") != 0)
			continue;
		if (strncmp(devname, "input/", 6) != 0)
			continue;

		unsigned long evnum = 0;
		if (!parse_event_num(devname + 6, &evnum))
			continue;

		int na = snprintf(out_action, action_sz, "%s", action);
		int nd = snprintf(out_devpath, devpath_sz, "/dev/%s", devname);
		if (na <= 0 || (size_t)na >= action_sz ||
			nd <= 0 || (size_t)nd >= devpath_sz)
			continue;
		return true;
	}
}

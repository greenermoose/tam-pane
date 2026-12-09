/* SPDX-License-Identifier: GPL-3.0-or-later */
/* /dev/input/event* scanner and udev-monitor NETLINK_KOBJECT_UEVENT reader
 * for input hotplug (zero libudev dependency).
 *
 * B25: listen to udevd's broadcasts (group 2), not the kernel's (group 1).
 * A kernel "add" arrives before udevd has tagged the device, and
 * libinput_path_add_device then polls with msleep() for up to 2 s until
 * udev finishes, freezing the compositor (dropping the device after
 * that). udevd sends its message only once the device is initialized. */
#define _GNU_SOURCE /* struct ucred */
#include "input_internal.h"
#include <dirent.h>
#include <errno.h>
#include <arpa/inet.h>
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
	sa.nl_groups = TP_UEVENT_GROUP_UDEV;

	int on = 1;
	if (setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &on, sizeof(on)) < 0 ||
		bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* libudev's monitor header (systemd device-monitor.c), host byte order
 * except the magic, which is big-endian. */
struct tp_udev_monitor_header {
	char prefix[8]; /* "libudev" */
	uint32_t magic;
	uint32_t header_size;
	uint32_t properties_off;
	uint32_t properties_len;
	uint32_t filter_subsystem_hash;
	uint32_t filter_devtype_hash;
	uint32_t filter_tag_bloom_hi;
	uint32_t filter_tag_bloom_lo;
};

#define TP_UDEV_MONITOR_MAGIC 0xfeedcafeu

bool tp_input_uevent_parse(const char *buf, size_t len,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz) {
	struct tp_udev_monitor_header hdr;
	if (!buf || len < sizeof(hdr) || !out_action || action_sz == 0 ||
		!out_devpath || devpath_sz == 0)
		return false;
	memcpy(&hdr, buf, sizeof(hdr));
	if (memcmp(hdr.prefix, "libudev", 8) != 0 ||
		ntohl(hdr.magic) != TP_UDEV_MONITOR_MAGIC)
		return false;
	if (hdr.properties_off < sizeof(hdr) || hdr.properties_off > len ||
		hdr.properties_len > len - hdr.properties_off ||
		hdr.properties_len == 0)
		return false;

	const char *props = buf + hdr.properties_off;
	size_t plen = hdr.properties_len;
	const char *action = NULL, *subsystem = NULL, *devname = NULL;
	size_t off = 0;
	while (off < plen) {
		const char *line = props + off;
		const char *nul = memchr(line, '\0', plen - off);
		if (!nul)
			return false; /* unterminated property */
		if (strncmp(line, "ACTION=", 7) == 0)
			action = line + 7;
		else if (strncmp(line, "SUBSYSTEM=", 10) == 0)
			subsystem = line + 10;
		else if (strncmp(line, "DEVNAME=", 8) == 0)
			devname = line + 8;
		off = (size_t)(nul - props) + 1;
	}

	if (!action || !subsystem || !devname || strcmp(subsystem, "input") != 0)
		return false;
	if (strcmp(action, "add") != 0 && strcmp(action, "remove") != 0)
		return false;
	/* udevd sends an absolute node path. */
	if (strncmp(devname, "/dev/input/", 11) != 0)
		return false;
	unsigned long evnum = 0;
	if (!parse_event_num(devname + 11, &evnum))
		return false;

	int na = snprintf(out_action, action_sz, "%s", action);
	int nd = snprintf(out_devpath, devpath_sz, "%s", devname);
	return na > 0 && (size_t)na < action_sz && nd > 0 &&
		(size_t)nd < devpath_sz;
}

bool tp_input_uevent_read(int netlink_fd,
	char *out_action, size_t action_sz,
	char *out_devpath, size_t devpath_sz) {
	if (netlink_fd < 0 || !out_action || action_sz == 0 ||
		!out_devpath || devpath_sz == 0)
		return false;

	/* udev messages carry the whole property set: up to 8 KiB. */
	char buf[8192];
	for (;;) {
		struct sockaddr_nl sa;
		struct iovec iov = {.iov_base = buf, .iov_len = sizeof(buf)};
		union {
			struct cmsghdr align;
			char space[CMSG_SPACE(sizeof(struct ucred))];
		} control;
		struct msghdr msg;
		memset(&msg, 0, sizeof(msg));
		msg.msg_name = &sa;
		msg.msg_namelen = sizeof(sa);
		msg.msg_iov = &iov;
		msg.msg_iovlen = 1;
		msg.msg_control = &control;
		msg.msg_controllen = sizeof(control);

		ssize_t n;
		do {
			n = recvmsg(netlink_fd, &msg, 0);
		} while (n < 0 && errno == EINTR);
		if (n <= 0)
			return false;
		if (msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC))
			continue;

		/* Only udevd (a root userspace sender on the udev group) is
		 * trusted, as libudev does: reject kernel and non-root senders. */
		if (sa.nl_groups != TP_UEVENT_GROUP_UDEV || sa.nl_pid == 0)
			continue;
		struct cmsghdr *cm = CMSG_FIRSTHDR(&msg);
		if (!cm || cm->cmsg_level != SOL_SOCKET ||
			cm->cmsg_type != SCM_CREDENTIALS)
			continue;
		struct ucred cred;
		memcpy(&cred, CMSG_DATA(cm), sizeof(cred));
		if (cred.uid != 0)
			continue;

		if (tp_input_uevent_parse(buf, (size_t)n, out_action, action_sz,
				out_devpath, devpath_sz))
			return true;
	}
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "capture_internal.h"
#include "surface_internal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <tam_wire_protocol.h>
#include <unistd.h>

struct tp_wire_pool {
	int fd, write_fd;
	size_t size, refs;
	void *mapping, *write_mapping;
	bool sealed;
};

static void pool_unref(void *data) {
	struct tp_wire_pool *pool = data;
	if (--pool->refs)
		return;
	if (pool->mapping)
		munmap(pool->mapping, pool->size);
	if (pool->write_mapping)
		munmap(pool->write_mapping, pool->size);
	if (pool->write_fd >= 0)
		close(pool->write_fd);
	close(pool->fd);
	free(pool);
}

void tp_wire_buffer_ref(struct tp_wire_buffer *buffer) {
	if (buffer)
		buffer->refs++;
}

void tp_wire_buffer_unref(struct tp_wire_buffer *buffer) {
	if (!buffer || --buffer->refs)
		return;
	if (buffer->pool)
		pool_unref(buffer->pool);
	else
		for (unsigned i = 0; i < buffer->dmabuf.planes; i++)
			close(buffer->dmabuf.fd[i]);
	free(buffer);
}

struct tp_wire_buffer *tp_wire_buffer_lock(struct tp_wire_buffer *buffer) {
	if (buffer) {
		tp_wire_buffer_ref(buffer);
		buffer->busy++;
	}
	return buffer;
}

void tp_wire_buffer_unlock(struct tp_wire_buffer *buffer) {
	if (!buffer)
		return;
	if (!--buffer->busy && buffer->client)
		tp_wire_event(buffer->client, buffer->id, 0, NULL, 0);
	tp_wire_buffer_unref(buffer);
}

static void buffer_destroy(void *data) {
	struct tp_wire_buffer *buffer = data;
	buffer->client = NULL;
	tp_wire_buffer_unref(buffer);
}

const struct tp_wire_handlers tp_wire_buffer_handlers = {
	.request = tp_wire_destroy_request,
	.destroy = buffer_destroy,
};

void tp_wire_buffer_publish(struct tp_wire_client *client, uint32_t id,
							struct tp_wire_buffer *buffer) {
	buffer->client = client;
	buffer->id = id;
	buffer->refs = 1;
	if (!tp_wire_resource_set(client, id, &tp_wire_buffer_handlers, buffer)) {
		tp_wire_buffer_unref(buffer);
		tp_wire_nomem(client);
	}
}

const struct tp_wire_dmabuf *tp_wire_buffer_dmabuf(const struct tp_wire_buffer *b) {
	return b && !b->pool ? &b->dmabuf : NULL;
}

static bool read_pool(struct tp_wire_buffer *b, char *pixels, size_t size, size_t start) {
	struct tp_wire_pool *pool = b->pool;
	for (size_t offset = start; offset < size;) {
		ssize_t n = pread(pool->fd, pixels + offset, size - offset,
						  (off_t)b->offset + (off_t)offset);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return false;
		offset += (size_t)n;
	}
	return true;
}

/* A packed unsealed pool can be read straight into the owned snapshot.
 * Never map a file the client can shrink. Padded input stays row-wise. */
bool tp_wire_shm_snapshot(struct tp_wire_buffer *b, void *dst, size_t size,
	const struct tp_box32 *damage) {
	if (!b || !b->pool || !dst)
		return false;
	size_t pitch = (size_t)b->width * 4;
	if (!pitch || (size_t)b->height > size / pitch)
		return false;
	/* One contiguous transfer avoids a syscall per damaged row. */
	size_t start = 0, end = pitch * b->height;
	if (damage->y1 >= 0 && damage->y1 < damage->y2 && damage->y2 <= b->height) {
		start = pitch * damage->y1;
		end = pitch * damage->y2;
	}
	if (pitch == b->stride && !b->pool->sealed)
		return read_pool(b, dst, end, start);
	const char *src;
	char *tmp = NULL;
	if (b->pool->sealed) {
		src = (char *)b->pool->mapping + b->offset;
	} else {
		size_t bytes = (size_t)b->stride * b->height;
		tmp = malloc(bytes);
		if (!tmp || !read_pool(b, tmp, bytes, 0)) {
			free(tmp);
			return false;
		}
		src = tmp;
	}
	if (pitch == b->stride)
		memcpy((char *)dst + start, src + start, end - start);
	else
		for (int32_t y = 0; y < b->height; y++)
			memcpy((char *)dst + pitch * y, src + (size_t)y * b->stride, pitch);
	free(tmp);
	return true;
}

bool tp_wire_buffer_read_shm(struct tp_wire_buffer *b,
	bool (*visit)(const void *, uint32_t, size_t, void *), void *data) {
	if (!b || !b->pool || !visit)
		return false;
	struct tp_wire_pool *pool = b->pool;
	if (pool->sealed)
		return visit((char *)pool->mapping + b->offset, b->format, b->stride, data);

	size_t size = (size_t)b->stride * b->height;
	char *pixels = malloc(size);
	if (!pixels)
		return false;
	if (!read_pool(b, pixels, size, 0)) {
		free(pixels);
		return false;
	}
	bool ok = visit(pixels, b->format, b->stride, data);
	free(pixels);
	return ok;
}

static bool file_covers(int fd, size_t size) {
	struct stat stat;
	return fstat(fd, &stat) == 0 && S_ISREG(stat.st_mode) &&
		stat.st_size >= (off_t)size;
}

static bool pool_grow(struct tp_wire_pool *pool, int32_t size) {
	if (size <= 0 || (size_t)size < pool->size || !file_covers(pool->fd, size))
		return false;
	if ((size_t)size == pool->size)
		return true;
	if (pool->sealed) {
		void *mapping = mmap(NULL, size, PROT_READ, MAP_SHARED, pool->fd, 0);
		if (mapping == MAP_FAILED)
			return false;
		if (pool->mapping)
			munmap(pool->mapping, pool->size);
		pool->mapping = mapping;
	}
	if (pool->write_mapping) {
		munmap(pool->write_mapping, pool->size);
		pool->write_mapping = NULL;
	}
	pool->size = size;
	return true;
}

static void pool_request(struct tp_wire_client *client, struct tam_wire_closure *r,
						 void *data) {
	struct tp_wire_pool *pool = data;
	const union tam_wire_arg *a = r->args;
	switch (r->opcode) {
	case 0: { /* create_buffer */
		int32_t offset = a[1].i, width = a[2].i, height = a[3].i, stride = a[4].i;
		if (a[5].u > 1) {
			tp_wire_error(client, r->object_id, 0, "unsupported SHM format");
			return;
		}
		if (offset < 0 || width <= 0 || height <= 0 ||
			(int64_t)stride < (int64_t)width * 4 ||
			(uint64_t)offset + (uint64_t)stride * height > pool->size) {
			tp_wire_error(client, r->object_id, 1, "invalid SHM buffer extent");
			return;
		}
		struct tp_wire_buffer *buffer = calloc(1, sizeof(*buffer));
		if (!buffer) {
			tp_wire_nomem(client);
			return;
		}
		pool->refs++;
		buffer->pool = pool;
		buffer->offset = offset;
		buffer->width = width;
		buffer->height = height;
		buffer->stride = stride;
		buffer->format = a[5].u;
		tp_wire_buffer_publish(client, a[0].n, buffer);
		break;
	}
	case 1: /* destroy */
		tp_wire_resource_destroy(client, r->object_id);
		break;
	case 2: /* resize */
		if (a[0].i <= 0 || (size_t)a[0].i < pool->size)
			tp_wire_error(client, r->object_id, 1, "SHM pool cannot shrink");
		else if (!pool_grow(pool, a[0].i))
			tp_wire_error(client, r->object_id, 2, "invalid SHM pool backing file");
		break;
	}
}

static const struct tp_wire_handlers pool_handlers = {
	.request = pool_request, .destroy = pool_unref,
};

static void shm_request(struct tp_wire_client *client, struct tam_wire_closure *r,
						void *data) {
	if (r->opcode == 1) { /* release */
		tp_wire_resource_destroy(client, r->object_id);
		return;
	}
	int fd = r->args[1].h;
	int seals = fcntl(fd, F_GET_SEALS);
	int flags = fcntl(fd, F_GETFL);
	int32_t size = r->args[2].i;
	if (flags < 0 || flags & O_PATH || (flags & O_ACCMODE) == O_WRONLY ||
		size <= 0 || !file_covers(fd, size)) {
		tp_wire_error(client, r->object_id, 2, "invalid SHM pool fd or size");
		return;
	}
	struct tp_wire_pool *pool = calloc(1, sizeof(*pool));
	if (!pool) {
		tp_wire_nomem(client);
		return;
	}
	pool->fd = tam_wire_closure_take_fd(r, 1);
	pool->write_fd = -1;
	pool->refs = 1;
	pool->sealed = seals >= 0 && (seals & F_SEAL_SHRINK);
	if (!pool_grow(pool, size)) {
		pool_unref(pool);
		tp_wire_error(client, r->object_id, 2, "cannot open SHM pool storage");
		return;
	}
	if (!tp_wire_resource_set(client, r->args[0].n, &pool_handlers, pool)) {
		pool_unref(pool);
		tp_wire_nomem(client);
	}
}

static const struct tp_wire_handlers shm_handlers = { .request = shm_request };

static void shm_bind(struct tp_wire_client *client, uint32_t id, uint32_t version,
					 void *data) {
	if (!tp_wire_resource_set(client, id, &shm_handlers, NULL)) {
		tp_wire_nomem(client);
		return;
	}
	for (uint32_t format = 0; format < 2; format++) {
		union tam_wire_arg arg = { .u = format };
		if (!tp_wire_event(client, id, 0, &arg, 1))
			break;
	}
}

uint32_t tp_wire_shm_global(struct tp_wire_display *display) {
	return tp_wire_global_add(display, &tam_wire_shm_interface, 2,
							  shm_bind, NULL, NULL);
}

bool tp_wire_capture_write_shm(struct tp_wire_buffer *b, const void *pixels,
	size_t stride, const struct tp_wire_capture_box *src,
	const struct tp_wire_capture_box *damage) {
	struct tp_wire_pool *pool = b->pool;
	size_t bytes = (size_t)damage->width * 4;
	size_t end = b->offset + (size_t)b->stride * b->height;
	if (pool->sealed && !pool->write_mapping) {
		void *mapping = mmap(NULL, pool->size, PROT_WRITE, MAP_SHARED, pool->fd, 0);
		if (mapping != MAP_FAILED)
			pool->write_mapping = mapping;
	}
	if (!pool->write_mapping && pool->write_fd < 0) {
		/* Reopen to give capture an independent file description. The
		 * client can change O_APPEND on its original description. */
		char path[64];
		snprintf(path, sizeof(path), "/proc/self/fd/%d", pool->fd);
		pool->write_fd = open(path, O_WRONLY | O_CLOEXEC | O_NONBLOCK);
		if (pool->write_fd < 0)
			return false;
	}
	bool ok = pool->write_mapping || file_covers(pool->write_fd, end);
	const char *first = (const char *)pixels +
		(size_t)(src->y + damage->y) * stride + (size_t)(src->x + damage->x) * 4;
	size_t offset = b->offset + (size_t)damage->y * b->stride + (size_t)damage->x * 4;
	int32_t rows = damage->height;
	if (stride == bytes && (size_t)b->stride == bytes) {
		bytes *= (size_t)rows;
		rows = 1;
	}
	for (int32_t y = 0; ok && y < rows; y++) {
		const char *row = first + (size_t)y * stride;
		size_t start = offset + (size_t)y * b->stride;
		if (pool->write_mapping) {
			memcpy((char *)pool->write_mapping + start, row, bytes);
			continue;
		}
		for (size_t written = 0; written < bytes;) {
			ssize_t n = pwrite(pool->write_fd, row + written, bytes - written, start + written);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0) {
				ok = false;
				break;
			}
			written += (size_t)n;
		}
	}
	return ok;
}

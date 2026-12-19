/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _GNU_SOURCE
#include "output_control_internal.h"
#include "shell_internal.h"
#include "tam-pane/wire/wlr-output-power-management-unstable-v1.h"
#include "tam-pane/wire/wlr-gamma-control-unstable-v1.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

struct tp_wire_power {
	struct tp_wire_control_head *head;
	struct tp_wire_client *client;
	uint32_t id;
};

struct tp_wire_gamma {
	struct tp_wire_control_head *head;
	struct tp_wire_client *client;
	uint32_t id;
	uint64_t token;
	bool applied;
};

enum gamma_result { GAMMA_OK, GAMMA_IO, GAMMA_SIZE, GAMMA_MEMORY };
enum { MAX_GAMMA_JOBS = 16 };

struct gamma_job {
	struct gamma_job *next;
	uint16_t *table;
	uint64_t token;
	uint32_t size;
	int fd;
	enum gamma_result result;
};

struct tp_wire_gamma_reader {
	pthread_mutex_t mutex;
	pthread_cond_t ready;
	struct gamma_job *pending, **pending_tail, *done, **done_tail;
	size_t count;
	int event;
	bool stop;
};

static void power_drop(struct tp_wire_power *power, bool failed) {
	if (!power->head)
		return;
	power->head->power = NULL;
	power->head = NULL;
	if (failed)
		tp_wire_event(power->client, power->id, 1, NULL, 0);
}

static void power_destroy(void *data) {
	struct tp_wire_power *power = data;
	power_drop(power, false);
	free(power);
}

static void power_mode(struct tp_wire_power *power, bool enabled) {
	tp_wire_event(power->client, power->id, 0, &(union tam_wire_arg){.u = enabled}, 1);
}

void tp_wire_output_power_changed(struct tp_wire_output *output, bool powered) {
	struct tp_wire_control_head *h = tp_wire_output_control_head(output);
	if (!h || h->powered == powered)
		return;
	h->powered = powered;
	if (h->power)
		power_mode(h->power, powered);
}

static void power_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	struct tp_wire_power *power = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_control_head *h = power->head;
	if (!h)
		return;
	uint32_t mode = r->args[0].u;
	if (mode > 1) {
		tp_wire_error(c, r->object_id, 1, "invalid output power mode");
		return;
	}
	if (h->powered == (bool)mode)
		return;
	struct tp_wire_output_control_options *o = &h->control->options;
	if (o->set_power(h->state.output, mode, o->data))
		tp_wire_output_power_changed(h->state.output, mode);
	else
		power_drop(power, true);
}

static const struct tp_wire_handlers power_handlers = {
	.request = power_request, .destroy = power_destroy,
};

static void power_manager_request(struct tp_wire_client *c,
	struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_output *out = tp_wire_output_from_resource(c, r->args[1].o);
	struct tp_wire_control_head *h = tp_wire_output_control_head(out);
	struct tp_wire_power *power = calloc(1, sizeof(*power));
	if (!power) {
		tp_wire_nomem(c);
		return;
	}
	*power = (struct tp_wire_power){.client = c, .id = r->args[0].n};
	if (!tp_wire_bind_child(c, power->id, &power_handlers, power)) {
		free(power);
		return;
	}
	if (!h || h->power || !h->power_supported || !h->control->options.set_power) {
		tp_wire_event(c, power->id, 1, NULL, 0);
		return;
	}
	power->head = h;
	h->power = power;
	power_mode(power, h->powered);
}

static const struct tp_wire_handlers power_manager_handlers = {
	.request = power_manager_request,
};

static void gamma_drop(struct tp_wire_gamma *gamma, bool failed) {
	struct tp_wire_control_head *h = gamma->head;
	if (!h)
		return;
	h->gamma = NULL;
	gamma->head = NULL;
	if (gamma->applied) {
		struct tp_wire_output_control_options *o = &h->control->options;
		o->set_gamma(h->state.output, NULL, h->gamma_size, o->data);
	}
	if (failed)
		tp_wire_event(gamma->client, gamma->id, 1, NULL, 0);
}

static void gamma_destroy(void *data) {
	struct tp_wire_gamma *gamma = data;
	gamma_drop(gamma, false);
	free(gamma);
}

static void job_free(struct gamma_job *job) {
	if (job->fd >= 0)
		close(job->fd);
	free(job->table);
	free(job);
}

static void jobs_free(struct gamma_job *job) {
	while (job) {
		struct gamma_job *next = job->next;
		job_free(job);
		job = next;
	}
}

static enum gamma_result read_table(struct gamma_job *job) {
	struct stat st;
	size_t bytes = (size_t)job->size * 3 * sizeof(*job->table);
	if (fstat(job->fd, &st) < 0 || !S_ISREG(st.st_mode))
		return GAMMA_IO;
	if (st.st_size != (off_t)bytes)
		return GAMMA_SIZE;
	/* The extra byte detects growth between fstat and the read. */
	job->table = malloc(bytes + 1);
	if (!job->table)
		return GAMMA_MEMORY;
	ssize_t read_bytes;
	do {
		read_bytes = pread(job->fd, job->table, bytes + 1, 0);
	} while (read_bytes < 0 && errno == EINTR);
	if (read_bytes < 0)
		return GAMMA_IO;
	return (size_t)read_bytes == bytes ? GAMMA_OK : GAMMA_SIZE;
}

static void *read_gamma(void *data) {
	struct tp_wire_gamma_reader *reader = data;
	pthread_mutex_lock(&reader->mutex);
	while (!reader->stop) {
		struct gamma_job *job = reader->pending;
		if (!job) {
			pthread_cond_wait(&reader->ready, &reader->mutex);
			continue;
		}
		reader->pending = job->next;
		if (!reader->pending)
			reader->pending_tail = &reader->pending;
		pthread_mutex_unlock(&reader->mutex);
		job->result = read_table(job);
		close(job->fd);
		job->fd = -1;
		job->next = NULL;
		pthread_mutex_lock(&reader->mutex);
		*reader->done_tail = job;
		reader->done_tail = &job->next;
		int status;
		do {
			status = eventfd_write(reader->event, 1);
		} while (status < 0 && errno == EINTR);
	}
	pthread_mutex_unlock(&reader->mutex);
	jobs_free(reader->pending);
	jobs_free(reader->done);
	close(reader->event);
	pthread_cond_destroy(&reader->ready);
	pthread_mutex_destroy(&reader->mutex);
	free(reader);
	return NULL;
}

static void finish_job(struct tp_wire_output_control *control, struct gamma_job *job) {
	for (struct tp_wire_control_head *h = control->heads; h; h = h->next) {
		struct tp_wire_gamma *gamma = h->gamma;
		if (!gamma || gamma->token != job->token)
			continue;
		if (gamma->client->fatal || gamma->client->dead)
			return;
		switch (job->result) {
		case GAMMA_SIZE:
			tp_wire_error(gamma->client, gamma->id, 1, "invalid gamma table length");
			return;
		case GAMMA_MEMORY:
			tp_wire_nomem(gamma->client);
			return;
		case GAMMA_OK:
			if (control->options.set_gamma(h->state.output, job->table,
					job->size, control->options.data)) {
				gamma->applied = true;
				return;
			}
			break;
		case GAMMA_IO:
			break;
		}
		gamma_drop(gamma, true);
		return;
	}
}

static void gamma_ready(int fd, unsigned events, void *data) {
	struct tp_wire_output_control *control = data;
	struct tp_wire_gamma_reader *reader = control->reader;
	eventfd_t ready;
	int status;
	do {
		status = eventfd_read(fd, &ready);
	} while (status < 0 && errno == EINTR);
	pthread_mutex_lock(&reader->mutex);
	struct gamma_job *jobs = reader->done;
	reader->done = NULL;
	reader->done_tail = &reader->done;
	for (struct gamma_job *job = jobs; job; job = job->next)
		--reader->count;
	pthread_mutex_unlock(&reader->mutex);
	while (jobs) {
		struct gamma_job *job = jobs;
		jobs = job->next;
		finish_job(control, job);
		job_free(job);
	}
}

static bool gamma_reader_start(struct tp_wire_output_control *control) {
	struct tp_wire_gamma_reader *r = calloc(1, sizeof(*r));
	if (!r)
		return false;
	r->pending_tail = &r->pending;
	r->done_tail = &r->done;
	r->event = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	if (r->event < 0)
		goto free_reader;
	if (pthread_mutex_init(&r->mutex, NULL))
		goto close_event;
	if (pthread_cond_init(&r->ready, NULL))
		goto destroy_mutex;
	if (tam_loop_watch(control->display->loop, r->event, TAM_FD_READ, gamma_ready, control) < 0)
		goto destroy_cond;
	pthread_attr_t attr;
	if (pthread_attr_init(&attr))
		goto unwatch;
	pthread_t thread;
	sigset_t mask;
	sigfillset(&mask);
	int error = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	/* The worker inherits the creator's mask, including on musl. */
	sigset_t previous;
	if (!error)
		error = pthread_sigmask(SIG_BLOCK, &mask, &previous);
	if (!error) {
		error = pthread_create(&thread, &attr, read_gamma, r);
		pthread_sigmask(SIG_SETMASK, &previous, NULL);
	}
	pthread_attr_destroy(&attr);
	if (error)
		goto unwatch;
	control->reader = r;
	return true;

unwatch:
	tam_loop_unwatch(control->display->loop, r->event);
destroy_cond:
	pthread_cond_destroy(&r->ready);
destroy_mutex:
	pthread_mutex_destroy(&r->mutex);
close_event:
	close(r->event);
free_reader:
	free(r);
	return false;
}

void tp_wire_gamma_reader_finish(struct tp_wire_output_control *control) {
	struct tp_wire_gamma_reader *r = control->reader;
	if (!r)
		return;
	tam_loop_unwatch(control->display->loop, r->event);
	/* The worker has no display references and owns its final cleanup.
	 * A slow backing filesystem must not hold up display destruction. */
	pthread_mutex_lock(&r->mutex);
	r->stop = true;
	pthread_cond_signal(&r->ready);
	pthread_mutex_unlock(&r->mutex);
}

static bool queue_gamma(struct tp_wire_gamma *gamma, struct tam_wire_closure *r) {
	struct tp_wire_output_control *c = gamma->head->control;
	if (!c->reader && !gamma_reader_start(c))
		return false;
	struct tp_wire_gamma_reader *reader = c->reader;
	struct gamma_job *job = calloc(1, sizeof(*job));
	if (!job)
		return false;
	job->token = gamma->token;
	job->size = gamma->head->gamma_size;
	pthread_mutex_lock(&reader->mutex);
	if (reader->count == MAX_GAMMA_JOBS) {
		pthread_mutex_unlock(&reader->mutex);
		free(job);
		return false;
	}
	job->fd = tam_wire_closure_take_fd(r, 0);
	*reader->pending_tail = job;
	reader->pending_tail = &job->next;
	++reader->count;
	pthread_cond_signal(&reader->ready);
	pthread_mutex_unlock(&reader->mutex);
	return true;
}

static void gamma_request(struct tp_wire_client *c, struct tam_wire_closure *r,
	void *data) {
	struct tp_wire_gamma *gamma = data;
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	if (gamma->head && !queue_gamma(gamma, r))
		gamma_drop(gamma, true);
}

static const struct tp_wire_handlers gamma_handlers = {
	.request = gamma_request, .destroy = gamma_destroy,
};

static void gamma_manager_request(struct tp_wire_client *c,
	struct tam_wire_closure *r, void *data) {
	if (r->opcode == 1) {
		tp_wire_destroy_request(c, r, data);
		return;
	}
	struct tp_wire_output *out = tp_wire_output_from_resource(c, r->args[1].o);
	struct tp_wire_control_head *h = tp_wire_output_control_head(out);
	struct tp_wire_gamma *gamma = calloc(1, sizeof(*gamma));
	if (!gamma) {
		tp_wire_nomem(c);
		return;
	}
	*gamma = (struct tp_wire_gamma){.client = c, .id = r->args[0].n};
	if (!tp_wire_bind_child(c, gamma->id, &gamma_handlers, gamma)) {
		free(gamma);
		return;
	}
	if (!h || h->gamma || !h->gamma_size || !h->control->options.set_gamma) {
		tp_wire_event(c, gamma->id, 1, NULL, 0);
		return;
	}
	gamma->head = h;
	gamma->token = ++h->control->gamma_token;
	h->gamma = gamma;
	tp_wire_event(c, gamma->id, 0, &(union tam_wire_arg){.u = h->gamma_size}, 1);
}

static const struct tp_wire_handlers gamma_manager_handlers = {
	.request = gamma_manager_request,
};

static void bind_control(struct tp_wire_client *c, uint32_t id, uint32_t version,
	void *data) {
	tp_wire_bind_child(c, id, data, NULL);
}

bool tp_wire_power_gamma_init(struct tp_wire_output_control *c, uint32_t globals[2]) {
	globals[0] = tp_wire_global_add(c->display, &tam_wire_zwlr_output_power_manager_v1_interface,
		1, bind_control, (void *)&power_manager_handlers, NULL);
	globals[1] = tp_wire_global_add(c->display, &tam_wire_zwlr_gamma_control_manager_v1_interface,
		1, bind_control, (void *)&gamma_manager_handlers, NULL);
	return globals[0] && globals[1];
}

void tp_wire_power_gamma_update(struct tp_wire_control_head *h, bool supported,
	bool powered, uint32_t size) {
	if (!supported && h->power)
		power_drop(h->power, true);
	if (size != h->gamma_size && h->gamma)
		gamma_drop(h->gamma, true);
	h->power_supported = supported;
	h->gamma_size = size;
	tp_wire_output_power_changed(h->state.output, powered);
}

void tp_wire_power_gamma_remove(struct tp_wire_control_head *h) {
	if (h->power)
		power_drop(h->power, true);
	if (h->gamma)
		gamma_drop(h->gamma, true);
}

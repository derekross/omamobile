// SPDX-License-Identifier: MIT
/*
 * Exercise the FARF additions without a DSP: adspmsgd_apps.log() through the
 * listener's dispatcher, and the wire format of the calls that ask the DSP
 * process for FARF (enable_dsp_farf), against a fake FastRPC ioctl.
 *
 * The last case runs the listener with the FARF hook. Its fake DSP answers an
 * open only after the listener has asked for work, as a DSP that loads a
 * skeleton through the listener would; FARF calls made before the listener
 * runs wait for that and the test aborts, as the leap sensor PD hung on
 * 2026-12-01.
 */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <sys/ioctl.h>
#include <misc/fastrpc.h>
#include <stdarg.h>
#include <string.h>
#include "farf.h"
#include "listener.c"

#define H_MSGD1 0x101
#define H_MSGD 0x102
#define H_PROC1 0x201
#define H_PROC 0x202

static bool know_v1;	/* whether the fake process has the "1" interfaces */
static int fail_calls;	/* errno for every non-remotectl call, or 0 */
static char trace[1024];

/* The listener case: the fake DSP's open needs a listener asking for work. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static bool need_listener, listener_asked, farf_done;

/* Wait up to two seconds for *flag; the caller holds lock. */
static bool wait_for(bool *flag)
{
	struct timespec until;

	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += 2;
	while (!*flag)
		if (pthread_cond_timedwait(&changed, &lock, &until) == ETIMEDOUT)
			return *flag;
	return true;
}

static void set(bool *flag)
{
	pthread_mutex_lock(&lock);
	*flag = true;
	pthread_cond_broadcast(&changed);
	pthread_mutex_unlock(&lock);
}

static void note(const char *fmt, ...)
{
	size_t len = strlen(trace);
	va_list list;

	va_start(list, fmt);
	vsnprintf(trace + len, sizeof(trace) - len, fmt, list);
	va_end(list);
}

int __wrap_ioctl(int fd, unsigned long operation, ...)
{
	struct fastrpc_invoke *rpc;
	struct fastrpc_invoke_args *args;
	va_list list;

	assert(fd == 7 && operation == FASTRPC_IOCTL_INVOKE);
	va_start(list, operation);
	rpc = (void *)(uintptr_t)va_arg(list, __u64);
	va_end(list);
	args = (void *)(uintptr_t)rpc->args;

	if (rpc->handle == ADSP_LISTENER) {
		/* init2 succeeds; next2 waits for the FARF calls, then fails */
		assert(need_listener);
		if (REMOTE_SCALARS_METHOD(rpc->sc) == 3)
			return 0;
		assert(REMOTE_SCALARS_METHOD(rpc->sc) == 4);
		set(&listener_asked);
		pthread_mutex_lock(&lock);
		if (!wait_for(&farf_done)) {
			fprintf(stderr, "the FARF calls did not finish\n");
			abort();
		}
		pthread_mutex_unlock(&lock);
		errno = ECONNRESET;
		return -1;
	}

	if (need_listener && rpc->handle == 0) {
		pthread_mutex_lock(&lock);
		if (!wait_for(&listener_asked)) {
			fprintf(stderr, "deadlock: FARF opened an interface before the listener ran\n");
			abort();
		}
		pthread_mutex_unlock(&lock);
	}

	if (rpc->handle == 0 && rpc->sc == REMOTE_SCALARS_MAKE(0, 2, 2)) {
		/* remotectl open: name in, handle and dlerror out */
		const uint32_t *in = (void *)(uintptr_t)args[0].ptr;
		const char *name = (void *)(uintptr_t)args[1].ptr;
		uint32_t *out = (void *)(uintptr_t)args[2].ptr;
		char *err = (void *)(uintptr_t)args[3].ptr;
		uint32_t h = 0;

		assert(args[0].length == 8 && in[0] == args[1].length);
		assert(name[in[0] - 1] == '\0' && args[2].length == 8);
		if (!strcmp(name, "adspmsgd_adsp1") && know_v1)
			h = H_MSGD1;
		else if (!strcmp(name, "adspmsgd_adsp") && !know_v1)
			h = H_MSGD;
		else if (!strcmp(name, "adsp_current_process1") && know_v1)
			h = H_PROC1;
		else if (!strcmp(name, "adsp_current_process") && !know_v1)
			h = H_PROC;
		note("open %s%s\n", name, h ? "" : " (unknown)");
		out[0] = h;
		out[1] = h ? 0 : 1;
		if (!h)
			snprintf(err, args[3].length, "no %s", name);
		return 0;
	}

	if (rpc->handle == 0 && rpc->sc == REMOTE_SCALARS_MAKE(1, 1, 2)) {
		note("close 0x%x\n", *(uint32_t *)(uintptr_t)args[0].ptr);
		return 0;
	}

	if (rpc->handle == H_MSGD1 || rpc->handle == H_MSGD) {
		/* init2: no buffers at all */
		uint32_t method = rpc->handle == H_MSGD1 ? 2 : 1;

		assert(rpc->sc == REMOTE_SCALARS_MAKE(method, 0, 0));
		note("init2 on 0x%x\n", rpc->handle);
	} else {
		/* set_logging_params2: {mask, 0 names} and an empty length buffer */
		uint32_t method = rpc->handle == H_PROC1 ? 8 : 6;
		const uint32_t *in = (void *)(uintptr_t)args[0].ptr;

		assert(rpc->handle == H_PROC1 || rpc->handle == H_PROC);
		assert(rpc->sc == REMOTE_SCALARS_MAKE(method, 2, 0));
		assert(args[0].length == 8 && in[1] == 0 && args[1].length == 0);
		note("set_logging_params2 on 0x%x mask 0x%x\n", rpc->handle, in[0]);
		if (need_listener)
			set(&farf_done);
	}

	if (fail_calls) {
		errno = fail_calls;
		return -1;
	}
	return 0;
}

static void farf_case(bool v1, int fail, int expect_ret, const char *expect)
{
	know_v1 = v1;
	fail_calls = fail;
	trace[0] = '\0';
	assert(enable_dsp_farf(7, 0x1f001f) == expect_ret);
	if (strcmp(trace, expect)) {
		fprintf(stderr, "unexpected call sequence:\n%s", trace);
		abort();
	}
}

static void listener_case(void)
{
	struct fastrpc_interface *iface = (struct fastrpc_interface *) &adspmsgd_apps_interface;
	struct farf_request req = { .fd = 7, .mask = 0x1f001f };

	know_v1 = true;
	fail_calls = 0;
	trace[0] = '\0';
	need_listener = true;
	assert(run_fastrpc_listener_ready(7, 1, &iface, farf_on_listener_ready, &req) != 0);
	assert(req.started && pthread_join(req.thread, NULL) == 0);
	need_listener = false;
	if (strcmp(trace, "open adspmsgd_adsp1\n"
			  "init2 on 0x101\n"
			  "open adsp_current_process1\n"
			  "set_logging_params2 on 0x201 mask 0x1f001f\n")) {
		fprintf(stderr, "unexpected call sequence:\n%s", trace);
		abort();
	}
}

static void put_node(unsigned char *p, uint32_t level, uint16_t line,
		     uint16_t tid, const char *str, size_t str_len,
		     const char *file, size_t file_len)
{
	memset(p, 0, 256);
	memcpy(p, &level, 4);
	memcpy(p + 4, &line, 2);
	memcpy(p + 6, &tid, 2);
	memcpy(p + 8, str, str_len);
	memcpy(p + 226, file, file_len);
}

static uint32_t log_call(unsigned char *buf, uint32_t len)
{
	struct fastrpc_interface *iface = (struct fastrpc_interface *) &adspmsgd_apps_interface;
	struct fastrpc_io_buffer in[] = {
		{ .p = &len, .s = sizeof(len) }, { .p = buf, .s = len },
	}, *out;
	uint32_t result;

	assert(invoke_requested_procedure(1, &iface, 0, REMOTE_SCALARS_MAKE(0, 2, 0),
					  &result, in, &out) == 0);
	iobuf_free(0, out);
	return result;
}

int main(void)
{
	static unsigned char buf[4 * 256 + 17];
	char full_str[218], full_file[30];

	memset(full_str, 'x', sizeof(full_str));
	memset(full_file, 'f', sizeof(full_file));

	/* Records as the DSP packs them, including fields with no terminator. */
	put_node(buf, 3, 412, 0x2a, "lsm6dso: whoami 0x00\n", 21, "sns_lsm6dso.c", 13);
	put_node(buf + 256, 9, 7, 1, "ctl\x01\x1b[0m", 8, "a.c", 3);
	put_node(buf + 512, 0, 1, 2, full_str, sizeof(full_str), full_file, sizeof(full_file));
	put_node(buf + 768, 1, 0, 0, "", 0, "", 0);
	assert(log_call(buf, 4 * 256 + 17) == 0);
	assert(log_call(buf, 0) == 0);
	assert(log_call(buf, 100) == 0);
	fflush(stdout);

	farf_case(true, 0, 0,
		  "open adspmsgd_adsp1\n"
		  "init2 on 0x101\n"
		  "open adsp_current_process1\n"
		  "set_logging_params2 on 0x201 mask 0x1f001f\n");
	farf_case(false, 0, 0,
		  "open adspmsgd_adsp1 (unknown)\n"
		  "open adspmsgd_adsp\n"
		  "init2 on 0x102\n"
		  "open adsp_current_process1 (unknown)\n"
		  "open adsp_current_process\n"
		  "set_logging_params2 on 0x202 mask 0x1f001f\n");
	farf_case(true, EINVAL, -1,
		  "open adspmsgd_adsp1\n"
		  "init2 on 0x101\n"
		  "close 0x101\n"
		  "open adspmsgd_adsp (unknown)\n"
		  "open adsp_current_process1\n"
		  "set_logging_params2 on 0x201 mask 0x1f001f\n"
		  "close 0x201\n"
		  "open adsp_current_process (unknown)\n");
	fflush(stdout);

	listener_case();
	fflush(stdout);

	fprintf(stderr, "PASS: adspmsgd_apps records, FARF request wire format, FARF after the listener\n");
	return 0;
}

// SPDX-License-Identifier: MIT
/* Feed a synthetic registry write to the listener without opening a FastRPC device. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <misc/fastrpc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "interface/adsp_listener.h"
#include "listener.h"

enum { INLINE_SIZE = 256, WRITE_HEADER = 24, CONTEXT = 73, END_OF_FIXTURE = 77 };

struct transfer {
	uint32_t size, reported;
	int error;
};

static const struct transfer *current;
static unsigned fetches, next_calls;
static unsigned char request[1024];

int __wrap_ioctl(int fd, unsigned long operation, ...)
{
	va_list list;
	assert(fd == -1 && operation == FASTRPC_IOCTL_INVOKE);
	va_start(list, operation);
	struct fastrpc_invoke *rpc = (void *)(uintptr_t)va_arg(list, __u64);
	va_end(list);
	assert(rpc->handle == ADSP_LISTENER);
	if (rpc->sc == REMOTE_SCALARS_MAKE(3, 0, 0))
		return 0; /* init2 */

	struct fastrpc_invoke_args *args = (void *)(uintptr_t)rpc->args;
	uint32_t *in = (void *)(uintptr_t)args[0].ptr;
	if (rpc->sc == REMOTE_SCALARS_MAKE(4, 2, 2)) {
		if (++next_calls == 2) {
			assert(in[0] == CONTEXT && in[1] == 0);
			return END_OF_FIXTURE; /* The listener answered the write. */
		}
		assert(next_calls == 1 && args[2].length == 4 * sizeof(uint32_t));
		assert(args[3].length == INLINE_SIZE);
		uint32_t reply[] = { CONTEXT, 0, REMOTE_SCALARS_MAKE(5, 2, 1), current->size };
		memcpy((void *)(uintptr_t)args[2].ptr, reply, sizeof(reply));
		memcpy((void *)(uintptr_t)args[3].ptr, request, INLINE_SIZE);
		return 0;
	}

	assert(rpc->sc == REMOTE_SCALARS_MAKE(5, 1, 2)); /* get_in_bufs2 */
	assert(++fetches == 1 && in[0] == CONTEXT && in[1] == INLINE_SIZE);
	assert(in[2] == current->size - INLINE_SIZE && in[2] == args[2].length);
	assert(args[1].length == sizeof(uint32_t));
	if (current->error) {
		errno = EIO;
		return current->error;
	}
	/* Each test supplies the full synthetic payload; only the length report varies. */
	memcpy((void *)(uintptr_t)args[2].ptr, request + INLINE_SIZE, in[2]);
	*(uint32_t *)(uintptr_t)args[1].ptr = current->reported;
	return 0;
}

void test_sensor_continuations(struct fastrpc_interface *iface, int file, const char *root)
{
	const struct transfer cases[] = {
		{ 256, 256, 0 }, { 257, 257, 0 }, { 1024, 1024, 0 },
		{ 257, 0, 0 }, { 257, 256, 0 }, { 257, 258, 0 },
		{ 257, 0, -1 }, { 257, 0, 1 },
	};
	unsigned char payload[sizeof(request)];
	unsigned char expected[2048] = "kept", actual[sizeof(expected)];
	size_t expected_size = 4;
	int dir = open(root, O_RDONLY | O_DIRECTORY);
	assert(dir >= 0);
	int disk_file = openat(dir, "sensors/registry-scratch/continuation.bin", O_RDONLY);
	assert(disk_file >= 0);
	close(dir);
	for (size_t i = 0; i < sizeof(payload); i++)
		payload[i] = (unsigned char)(17 + i * 37);

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		current = &cases[i];
		uint32_t words[] = { file, current->size - WRITE_HEADER };
		struct fastrpc_io_buffer input[] = {
			{ .s = sizeof(words), .p = words }, { .s = words[1], .p = payload },
		};
		assert(outbufs_calculate_size(2, input) == current->size);
		outbufs_encode(2, input, request);
		fetches = next_calls = 0;
		int ret = run_fastrpc_listener(-1, 1, &iface);
		assert(fetches == (unsigned)(current->size > INLINE_SIZE));
		if (!current->error && current->reported == current->size) {
			assert(ret == END_OF_FIXTURE && next_calls == 2);
			assert(expected_size + words[1] < sizeof(expected));
			memcpy(expected + expected_size, payload, words[1]);
			expected_size += words[1];
		} else {
			assert(ret != 0 && next_calls == 1);
		}
		assert(pread(disk_file, actual, sizeof(actual), 0) == (ssize_t)expected_size);
		assert(!memcmp(actual, expected, expected_size));
	}
	close(disk_file);
	puts("PASS: three complete requests, three length mismatches and two fetch errors");
}

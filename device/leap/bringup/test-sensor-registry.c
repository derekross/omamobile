// SPDX-License-Identifier: MIT
/* Exercise the listener's normal buffer allocation and dispatch without a DSP. */
#include <assert.h>
#include <string.h>
#include "apps_std.h"
#include "listener.c"
#include "rpcd_builder.h"

void test_sensor_continuations(struct fastrpc_interface *iface, int file, const char *root);

static uint32_t call(struct fastrpc_interface *iface, uint32_t method,
		     unsigned nin, struct fastrpc_io_buffer *in,
		     unsigned nout, struct fastrpc_io_buffer **out)
{
	uint32_t sc = REMOTE_SCALARS_MAKE(method > 30 ? 31 : method, nin, nout);
	uint32_t result;

	assert(invoke_requested_procedure(1, &iface, 0, sc, &result, in, out) == 0);
	return result;
}

/* Method 33 travels as method 31 with its real number in the first word. */
static uint32_t rename_path(struct fastrpc_interface *iface, char *from, char *to)
{
	uint32_t words[] = { 33, strlen(from) + 1, strlen(to) + 1 };
	struct fastrpc_io_buffer in[] = {
		{ .p = words, .s = sizeof(words) }, { .p = from, .s = words[1] },
		{ .p = to, .s = words[2] },
	}, *out;
	uint32_t result = call(iface, 33, 3, in, 0, &out);

	iobuf_free(0, out);
	return result;
}

static uint32_t remove_path(struct fastrpc_interface *iface, char *path, uint32_t len)
{
	struct fastrpc_io_buffer in[] = {
		{ .p = &len, .s = sizeof(len) }, { .p = path, .s = len },
	}, *out;
	uint32_t result = call(iface, 24, 2, in, 0, &out);

	iobuf_free(0, out);
	return result;
}

static void property(char *name, uint32_t capacity, const char *expected)
{
	struct fastrpc_interface iface = sns_registry_interface;
	uint32_t sizes[] = { strlen(name) + 1, capacity };
	struct fastrpc_io_buffer in[] = {
		{ .p = sizes, .s = sizeof(sizes) }, { .p = name, .s = sizes[0] },
	};
	struct fastrpc_io_buffer *out;
	uint32_t result = call(&iface, 0, 2, in, 1, &out);

	if (expected) {
		assert(result == 0 && out[0].s == capacity);
		assert(strcmp(out[0].p, expected) == 0);
	} else {
		assert(result == AEE_EBADPARM);
	}
	iobuf_free(1, out);
}

static int open_file(struct fastrpc_interface *iface, char *path, char *mode)
{
	char search[] = "ADSP_LIBRARY_PATH", delim[] = ";";
	uint32_t sizes[] = { sizeof(search), sizeof(delim), strlen(path) + 1, strlen(mode) + 1 };
	struct fastrpc_io_buffer in[] = {
		{ .p = sizes, .s = sizeof(sizes) }, { .p = search, .s = sizes[0] },
		{ .p = delim, .s = sizes[1] }, { .p = path, .s = sizes[2] },
		{ .p = mode, .s = sizes[3] },
	};
	struct fastrpc_io_buffer *out;
	uint32_t result = call(iface, 19, 5, in, 1, &out);
	int fd = result ? -1 : *(int32_t *)out[0].p;

	iobuf_free(1, out);
	return fd;
}

static void flush_or_close(struct fastrpc_interface *iface, int fd, uint32_t method)
{
	struct fastrpc_io_buffer in = { .p = &fd, .s = sizeof(fd) }, *out;

	assert(call(iface, method, 1, &in, 0, &out) == 0);
	iobuf_free(0, out);
}

static void write_file(struct fastrpc_interface *iface, char *path, char *mode, char *text)
{
	int fd = open_file(iface, path, mode);
	uint32_t words[] = { fd, strlen(text) };
	struct fastrpc_io_buffer in[] = {
		{ .p = words, .s = sizeof(words) }, { .p = text, .s = words[1] },
	}, *out;

	assert(fd >= 0);
	assert(call(iface, 5, 2, in, 1, &out) == 0);
	assert(((uint32_t *)out[0].p)[0] == words[1]);
	assert(((uint32_t *)out[0].p)[1] == 0);
	iobuf_free(1, out);
	flush_or_close(iface, fd, 2);
	flush_or_close(iface, fd, 3);
}

static void read_file(struct fastrpc_interface *iface, char *path, const char *expected)
{
	int fd = open_file(iface, path, "rb");
	uint32_t words[] = { fd, 32 };
	struct fastrpc_io_buffer in = { .p = words, .s = sizeof(words) }, *out;

	assert(fd >= 0);
	assert(call(iface, 4, 1, &in, 2, &out) == 0);
	assert(((uint32_t *)out[0].p)[0] == strlen(expected));
	assert(!memcmp(out[1].p, expected, strlen(expected)));
	iobuf_free(2, out);
	flush_or_close(iface, fd, 3);
}

#define REG "/persist/sensors/registry/"

/* The DSP's sequence: write a temporary file, then rename it over a group. */
static void test_rename_and_remove(struct fastrpc_interface *iface)
{
	char tmp[] = REG "fstempfile", group[] = "/mnt/vendor" REG "registry/GROUP";
	char keep[] = REG "keep", stale[] = REG "stale";
	char *bad_targets[] = {
		"/vendor/etc/sensors/config/input", REG "symlink", REG "hardlink",
		REG "pipe", REG "registry", REG "linkdir/moved", REG "../escape",
		REG "registry/", REG ".", REG "..", "relative", "/escape",
	};
	char *bad_sources[] = {
		"/vendor/etc/sensors/config/input", REG "symlink", REG "hardlink",
		REG "pipe", REG "registry", REG "absent", REG "linkdir/input", "relative",
	};
	char *bad_removals[] = {
		"/vendor/etc/sensors/config/input", REG "symlink", REG "hardlink",
		REG "pipe", REG "registry", REG "absent", REG "linkdir/input",
		REG "../config", REG "registry/", "relative",
	};
	size_t i;

	write_file(iface, tmp, "wb", "fresh-group");
	assert(rename_path(iface, tmp, group) == 0);
	read_file(iface, group, "fresh-group");
	assert(open_file(iface, tmp, "rb") < 0);

	write_file(iface, tmp, "wb", "x");
	assert(rename_path(iface, tmp, REG "registry/NEW") == 0);

	write_file(iface, keep, "wb", "keep");
	for (i = 0; i < HRPC_ARRAY_SIZE(bad_targets); i++)
		assert(rename_path(iface, keep, bad_targets[i]) != 0);
	for (i = 0; i < HRPC_ARRAY_SIZE(bad_sources); i++)
		assert(rename_path(iface, bad_sources[i], REG "moved") != 0);
	read_file(iface, keep, "keep");

	for (i = 0; i < HRPC_ARRAY_SIZE(bad_removals); i++)
		assert(remove_path(iface, bad_removals[i], strlen(bad_removals[i]) + 1) != 0);
	assert(remove_path(iface, stale, strlen(stale)) == AEE_EBADPARM);
	assert(remove_path(iface, stale, sizeof(stale)) == 0);
	assert(open_file(iface, stale, "rb") < 0);
}

int main(int argc, char **argv)
{
	char dir[] = "/mnt/vendor/persist/sensors/registry/registry/DIR";
	struct fastrpc_interface *iface;
	uint32_t i;

	assert(argc == 2);
	for (i = 0; i < apps_std_interface.n_procs; i++)
		assert(!apps_std_interface.procs[i].def ||
		       apps_std_interface.procs[i].def->msg_id == i);
	property("vendor.sensor.use_prc_config", 92, "false");
	property("unknown", 92, "");
	property("vendor.sensor.use_prc_config", 91, NULL);

	iface = fastrpc_apps_std_init(construct_root_dir(argv[1], "adsp", false));
	assert(iface && open_file(iface, dir, "wb") < 0);
	read_file(iface, dir, "immutable");
	assert(rename_path(iface, dir, REG "registry/NEW") == AEE_EUNSUPPORTED);
	assert(remove_path(iface, dir, sizeof(dir)) == AEE_EUNSUPPORTED);
	fastrpc_apps_std_deinit(iface);

	iface = fastrpc_apps_std_init(construct_root_dir(argv[1], "adsp", true));
	assert(iface);
	char sample[] = "/persist/sensors/registry/continuation.bin";
	write_file(iface, sample, "wb", "kept");
	int file = open_file(iface, sample, "ab");
	assert(file >= 0);
	test_sensor_continuations(iface, file, argv[1]);
	flush_or_close(iface, file, 3);
	read_file(iface, "/persist/sensors/registry/sns_reg_version", "25\n");
	write_file(iface, dir, "wb", "he");
	write_file(iface, "/persist/sensors/registry/registry/DIR", "ab", "llo");
	read_file(iface, dir, "hello");
	write_file(iface, "/persist/sensors/registry/parsed_file_list.csv", "w+", "new");
	assert(open_file(iface, "/persist/sensors/registry/absent", "r+") < 0);
	assert(open_file(iface, "/vendor/etc/sensors/config/input", "r+") < 0);
	assert(open_file(iface, "/persist/sensors/registry/../input", "w") < 0);
	assert(open_file(iface, "/persist/sensors/registry/linkdir/input", "w") < 0);
	assert(open_file(iface, "/persist/sensors/registry/symlink", "w") < 0);
	assert(open_file(iface, "/persist/sensors/registry/hardlink", "w") < 0);
	assert(open_file(iface, "/persist/sensors/registry/pipe", "w") < 0);
	assert(open_file(iface, "/persist/sensors/registry/registry/", "w") < 0);
	assert(open_file(iface, "relative", "w") < 0);
	test_rename_and_remove(iface);
	fastrpc_apps_std_deinit(iface);
	return 0;
}

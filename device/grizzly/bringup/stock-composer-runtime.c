// SPDX-License-Identifier: MIT
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#define ROOT "/grizzly-composer-root"
#define SUBCONTEXT_ALIAS ROOT "/grizzly-composer-root"
#define TIMER "/grizzly-composer/.timer-armed"
#define EXEC_MARKER "/grizzly-inventory/ram-composer-exec-trace"
#define LATE_USB_MARKER "/grizzly-inventory/ram-composer-late-usb"
#define BIND_MARKER "/grizzly-inventory/ram-composer-binds-verified"

struct outer_label_pair {
	const char *source;
	const char *target;
	const char *context;
	off_t size;
};

static const struct outer_label_pair outer_labels[] = {
	{
		ROOT "/.outer-labels/linkerconfig/ld.config.txt",
		"/linkerconfig/ld.config.txt",
		"u:object_r:linkerconfig_file:s0", 0,
	},
	{
		ROOT "/.outer-labels/system/etc/ld.config.txt",
		"/system/etc/ld.config.txt",
		"u:object_r:system_linker_config_file:s0", 356,
	},
	{
		ROOT "/.outer-labels/system/lib64/ld-android.so",
		"/system/lib64/ld-android.so",
		"u:object_r:system_lib_file:s0", 34256,
	},
	{
		ROOT "/.outer-labels/system/lib64/libbase.so",
		"/system/lib64/libbase.so",
		"u:object_r:system_lib_file:s0", 234984,
	},
	{
		ROOT "/.outer-labels/system/lib64/libc++.so",
		"/system/lib64/libc++.so",
		"u:object_r:system_lib_file:s0", 1154016,
	},
	{
		ROOT "/.outer-labels/system/lib64/libc.so",
		"/system/lib64/libc.so",
		"u:object_r:system_lib_file:s0", 1338664,
	},
	{
		ROOT "/.outer-labels/system/lib64/libcrypto.so",
		"/system/lib64/libcrypto.so",
		"u:object_r:system_lib_file:s0", 2034328,
	},
	{
		ROOT "/.outer-labels/system/lib64/libcrypto_utils.so",
		"/system/lib64/libcrypto_utils.so",
		"u:object_r:system_lib_file:s0", 35504,
	},
	{
		ROOT "/.outer-labels/system/lib64/libcutils.so",
		"/system/lib64/libcutils.so",
		"u:object_r:system_lib_file:s0", 118464,
	},
	{
		ROOT "/.outer-labels/system/lib64/libdl.so",
		"/system/lib64/libdl.so",
		"u:object_r:system_lib_file:s0", 50912,
	},
	{
		ROOT "/.outer-labels/system/lib64/libext2_uuid.so",
		"/system/lib64/libext2_uuid.so",
		"u:object_r:system_lib_file:s0", 51536,
	},
	{
		ROOT "/.outer-labels/system/lib64/libext4_utils.so",
		"/system/lib64/libext4_utils.so",
		"u:object_r:system_lib_file:s0", 51456,
	},
	{
		ROOT "/.outer-labels/system/lib64/libfec.so",
		"/system/lib64/libfec.so",
		"u:object_r:system_lib_file:s0", 86768,
	},
	{
		ROOT "/.outer-labels/system/lib64/libfec_rs.so",
		"/system/lib64/libfec_rs.so",
		"u:object_r:system_lib_file:s0", 51784,
	},
	{
		ROOT "/.outer-labels/system/lib64/libfs_mgr.so",
		"/system/lib64/libfs_mgr.so",
		"u:object_r:system_lib_file:s0", 598200,
	},
	{
		ROOT "/.outer-labels/system/lib64/libgsi.so",
		"/system/lib64/libgsi.so",
		"u:object_r:system_lib_file:s0", 35880,
	},
	{
		ROOT "/.outer-labels/system/lib64/libjsoncpp.so",
		"/system/lib64/libjsoncpp.so",
		"u:object_r:system_lib_file:s0", 200648,
	},
	{
		ROOT "/.outer-labels/system/lib64/liblog.so",
		"/system/lib64/liblog.so",
		"u:object_r:system_lib_file:s0", 102552,
	},
	{
		ROOT "/.outer-labels/system/lib64/liblogwrap.so",
		"/system/lib64/liblogwrap.so",
		"u:object_r:system_lib_file:s0", 51592,
	},
	{
		ROOT "/.outer-labels/system/lib64/liblp.so",
		"/system/lib64/liblp.so",
		"u:object_r:system_lib_file:s0", 201568,
	},
	{
		ROOT "/.outer-labels/system/lib64/liblzma.so",
		"/system/lib64/liblzma.so",
		"u:object_r:system_lib_file:s0", 216640,
	},
	{
		ROOT "/.outer-labels/system/lib64/libm.so",
		"/system/lib64/libm.so",
		"u:object_r:system_lib_file:s0", 265496,
	},
	{
		ROOT "/.outer-labels/system/lib64/libpackagelistparser.so",
		"/system/lib64/libpackagelistparser.so",
		"u:object_r:system_lib_file:s0", 51720,
	},
	{
		ROOT "/.outer-labels/system/lib64/libpcre2.so",
		"/system/lib64/libpcre2.so",
		"u:object_r:system_lib_file:s0", 412792,
	},
	{
		ROOT "/.outer-labels/system/lib64/libprocessgroup.so",
		"/system/lib64/libprocessgroup.so",
		"u:object_r:system_lib_file:s0", 333184,
	},
	{
		ROOT "/.outer-labels/system/lib64/libprocessgroup_setup.so",
		"/system/lib64/libprocessgroup_setup.so",
		"u:object_r:system_lib_file:s0", 53488,
	},
	{
		ROOT "/.outer-labels/system/lib64/libselinux.so",
		"/system/lib64/libselinux.so",
		"u:object_r:system_lib_file:s0", 135616,
	},
	{
		ROOT "/.outer-labels/system/lib64/libsparse.so",
		"/system/lib64/libsparse.so",
		"u:object_r:system_lib_file:s0", 52488,
	},
	{
		ROOT "/.outer-labels/system/lib64/libunwindstack.so",
		"/system/lib64/libunwindstack.so",
		"u:object_r:system_lib_file:s0", 738752,
	},
	{
		ROOT "/.outer-labels/system/lib64/libutils.so",
		"/system/lib64/libutils.so",
		"u:object_r:system_lib_file:s0", 168896,
	},
	{
		ROOT "/.outer-labels/system/lib64/libvendorsupport.so",
		"/system/lib64/libvendorsupport.so",
		"u:object_r:system_lib_file:s0", 35472,
	},
	{
		ROOT "/.outer-labels/system/lib64/libz.so",
		"/system/lib64/libz.so",
		"u:object_r:system_lib_file:s0", 151008,
	},
};

static int expected_context(const char *path, const char *expected)
{
	char value[96];
	size_t length = strlen(expected);
	ssize_t actual = lgetxattr(path, "security.selinux", value, sizeof(value));

	return actual < 0 ||
		((size_t)actual != length &&
		 ((size_t)actual != length + 1 || value[length] != '\0')) ||
		memcmp(value, expected, length);
}

static int check_bootstrap_linker(void)
{
	const char *path = ROOT "/system/bin/bootstrap/linker64";
	struct stat target;

	if (lstat(path, &target) < 0 || !S_ISREG(target.st_mode))
		return 2;
	if ((target.st_mode & 07777) != 0755)
		return 3;
	if (expected_context(path, "u:object_r:system_linker_exec:s0"))
		return 4;
	return 0;
}

static int check_outer_labels(int bound)
{
	struct stat root, source, target, marker;
	size_t index;

	if (lstat("/grizzly-inventory/ram-composer-outer-labels", &marker) < 0 ||
	    !S_ISREG(marker.st_mode) || marker.st_uid != 0 ||
	    lstat("/", &root) < 0)
		return 1;
	for (index = 0; index < sizeof(outer_labels) / sizeof(outer_labels[0]); index++) {
		const struct outer_label_pair *pair = &outer_labels[index];

		if (lstat(pair->source, &source) < 0 ||
		    lstat(pair->target, &target) < 0 ||
		    !S_ISREG(source.st_mode) || !S_ISREG(target.st_mode) ||
		    source.st_size != pair->size || target.st_size != pair->size ||
		    expected_context(pair->source, pair->context))
			return 1;
		if (bound) {
			if (source.st_dev != target.st_dev ||
			    source.st_ino != target.st_ino ||
			    expected_context(pair->target, pair->context))
				return 1;
		} else if (target.st_dev != root.st_dev || source.st_dev == root.st_dev) {
			return 1;
		}
	}
	if (bound) {
		int marker = open(BIND_MARKER, O_WRONLY | O_CREAT | O_EXCL |
				  O_NOFOLLOW | O_CLOEXEC, 0600);

		if (marker < 0 || close(marker))
			return 1;
	}
	return 0;
}

/* The arm64 userspace ABI for the stock binderfs control device. */
struct binderfs_device {
	char name[256];
	unsigned int major;
	unsigned int minor;
};

#define BINDER_CTL_ADD _IOWR('b', 1, struct binderfs_device)

static int timed_return(void)
{
	char message[96];
	struct timespec deadline = { .tv_sec = 90 };
	struct stat marker_state;
	struct timespec now;
	int log, marker, wait_status;

	if (lstat(EXEC_MARKER, &marker_state) == 0) {
		if (!S_ISREG(marker_state.st_mode) || marker_state.st_uid != 0)
			return 1;
		deadline.tv_sec = 50;
	} else if (errno != ENOENT) {
		return 1;
	}
	if (lstat(LATE_USB_MARKER, &marker_state) == 0) {
		if (deadline.tv_sec != 50 || !S_ISREG(marker_state.st_mode) ||
		    marker_state.st_uid != 0)
			return 1;
		deadline.tv_sec = 120;
	} else if (errno != ENOENT) {
		return 1;
	}

	if (setsid() < 0 || signal(SIGTERM, SIG_IGN) == SIG_ERR ||
	    clock_gettime(CLOCK_BOOTTIME, &now) < 0 || now.tv_sec >= deadline.tv_sec)
		return 1;
	log = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	if (log < 0)
		return 1;
	marker = open(TIMER, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (marker < 0)
		return 1;
	close(marker);

	do {
		wait_status = clock_nanosleep(CLOCK_BOOTTIME, TIMER_ABSTIME, &deadline, NULL);
	} while (wait_status == EINTR);
	if (wait_status)
		return 1;

	int binds = lstat(BIND_MARKER, &marker_state) == 0 &&
		S_ISREG(marker_state.st_mode) && marker_state.st_uid == 0 &&
		(marker_state.st_mode & 0777) == 0600;
	int length = snprintf(message, sizeof(message),
			      "<6>grizzly-composer: timed warm return requested deadline_s=%ld outer_binds_verified=%d\n",
			      deadline.tv_sec, binds);
	if (length > 0 && length < (int)sizeof(message))
		(void)write(log, message, (size_t)length);
	return reboot(RB_AUTOBOOT) < 0;
}

static int add_binders(void)
{
	static const char *const names[] = { "binder", "hwbinder", "vndbinder" };
	int control = open(ROOT "/dev/binderfs/binder-control", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct binderfs_device device;
	struct stat st;
	char path[sizeof(ROOT) + 48], target[48];
	unsigned int i;

	if (control < 0)
		return 1;
	for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		snprintf(path, sizeof(path), ROOT "/dev/binderfs/%s", names[i]);
		if (lstat(path, &st) < 0) {
			if (errno != ENOENT)
				return 1;
			memset(&device, 0, sizeof(device));
			snprintf(device.name, sizeof(device.name), "%s", names[i]);
			if (ioctl(control, BINDER_CTL_ADD, &device) < 0 || lstat(path, &st) < 0)
				return 1;
		}
		if (!S_ISCHR(st.st_mode) || chmod(path, 0666) < 0)
			return 1;
		snprintf(path, sizeof(path), ROOT "/dev/%s", names[i]);
		snprintf(target, sizeof(target), "/dev/binderfs/%s", names[i]);
		if (symlink(target, path) < 0)
			return 1;
	}
	return close(control) < 0;
}

static int boot_android(void)
{
	int log;
	char *const argv[] = { "/system/bin/init", "selinux_setup", NULL };
	char *const env[] = {
		"PATH=/system/bin:/vendor/bin",
		"ANDROID_ROOT=/system",
		"ANDROID_DATA=/data",
		"ANDROID_RUNTIME_ROOT=/apex/com.android.runtime",
		"INIT_FORCE_NORMAL_BOOT=1",
		"INIT_STARTED_AT=0",
		NULL,
	};

	if (getpid() != 1)
		return 1;
	log = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	/* The stock linker runs before init installs kernel logging. Preserve its
	 * diagnostic on a failed load instead of losing it with the old console. */
	if (log >= 0 && dup2(log, STDERR_FILENO) == STDERR_FILENO &&
	    fcntl(STDERR_FILENO, F_SETFD, 0) == 0 &&
	    chroot(ROOT) == 0 && chdir("/") == 0)
		execve(argv[0], argv, env);
	if (log >= 0)
		(void)dprintf(log, "<3>grizzly-composer: restricted init exec failed errno=%d\n", errno);
	/* PID 1 must not exit if the final exec unexpectedly fails. */
	for (;;)
		pause();
}

/* /proc/self/exe reports the init ELF's pre-chroot absolute path. Stock init
 * reuses that path for vendor_init, so give it an alias inside the RAM root.
 * This process alone enters the chroot to verify both names are one inode. */
static int prepare_subcontext_path(void)
{
	struct stat before, after;
	char target[2];
	int length;

	if (lstat(SUBCONTEXT_ALIAS, &before) == 0 || errno != ENOENT ||
	    symlink("/", SUBCONTEXT_ALIAS) < 0)
		return 1;
	length = readlink(SUBCONTEXT_ALIAS, target, sizeof(target));
	if (length != 1 || target[0] != '/' ||
	    chroot(ROOT) < 0 || chdir("/") < 0 ||
	    stat("/system/bin/init", &before) < 0 ||
	    stat("/grizzly-composer-root/system/bin/init", &after) < 0)
		return 1;
	return !S_ISREG(before.st_mode) || before.st_dev != after.st_dev ||
	       before.st_ino != after.st_ino;
}

int main(int argc, char **argv)
{
	if (argc != 2)
		return 2;
	if (!strcmp(argv[1], "return"))
		return timed_return();
	if (!strcmp(argv[1], "binder"))
		return add_binders();
	if (!strcmp(argv[1], "android"))
		return boot_android();
	if (!strcmp(argv[1], "subcontext-path"))
		return prepare_subcontext_path();
	if (!strcmp(argv[1], "bootstrap-linker"))
		return check_bootstrap_linker();
	if (!strcmp(argv[1], "outer-label-sources"))
		return check_outer_labels(0);
	if (!strcmp(argv[1], "outer-label-binds"))
		return check_outer_labels(1);
	return 2;
}

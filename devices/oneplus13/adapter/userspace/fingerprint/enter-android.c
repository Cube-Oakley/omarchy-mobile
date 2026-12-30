/* SPDX-License-Identifier: MIT
 * Enter the fingerprint lab's Android chroot, drop every capability and run
 * a stock program through Bionic's linker, like the Pixel's enter-gnss.c.
 * Run it under unshare --mount --pid --fork --mount-proc=ROOT/proc
 * (scripts/fingerprint/fp-hal-lab.sh); the root is a RAM-only tmpfs.
 *
 *   [ENTER_UID=N ENTER_GID=N] [ENTER_LIBS=PATH] [ENTER_PRELOAD=LIBS]
 *       enter-android ROOT PROGRAM [ARGS]
 *
 * ENTER_LIBS is the program's library search path (vendor programs by
 * default: /odm/lib64:/vendor/lib64:/system/lib64); the lab's shim is
 * preloaded into every program (ENTER_PRELOAD: a different list).
 * ENTER_CAPS keeps the listed capabilities (numbers, comma-separated) as
 * ambient ones, as stock's init grants some services (the camera provider:
 * SYS_NICE for its real-time threads, IPC_LOCK); every other one goes. The environment is cleared except for the
 * variables ENTER_KEEP names (space-separated), e.g. fp-client's settings.
 */
#define _GNU_SOURCE
#include <grp.h>
#include <linux/capability.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static void fail(const char *what)
{
	perror(what);
	exit(1);
}

int main(int argc, char **argv)
{
	struct __user_cap_header_struct header = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct data[2] = { 0 };
	const char *uid = getenv("ENTER_UID"), *gid = getenv("ENTER_GID");
	const char *libs = getenv("ENTER_LIBS");
	const char *preload = getenv("ENTER_PRELOAD");
	const char *caps = getenv("ENTER_CAPS");
	unsigned long long ambient = 0;
	char **command, *names;
	struct kept_variable { char *name, *value; } *keep = NULL;
	size_t kept = 0;

	if (argc < 3) {
		fprintf(stderr, "usage: enter-android ROOT PROGRAM [args]\n");
		return 2;
	}
	if (!libs)
		libs = "/odm/lib64:/vendor/lib64:/system/lib64";
	if (chroot(argv[1]) || chdir("/"))
		fail("chroot");
	if (setgroups(0, NULL))
		fail("setgroups");
	for (const char *c = caps; c && *c; c = strchr(c, ',') ? strchr(c, ',') + 1 : "")
		if (atoi(c) >= 0 && atoi(c) <= CAP_LAST_CAP)
			ambient |= 1ULL << atoi(c);
	for (int cap = 0; cap <= CAP_LAST_CAP; cap++)
		if (!(ambient & (1ULL << cap)) && prctl(PR_CAPBSET_DROP, cap, 0, 0, 0))
			fail("drop capability");
	if (ambient && prctl(PR_SET_KEEPCAPS, 1, 0, 0, 0))
		fail("keepcaps");
	/* After the bounding set (that needs CAP_SETPCAP), before the rest go. */
	if (gid && setresgid(atoi(gid), atoi(gid), atoi(gid)))
		fail("setresgid");
	if (uid && setresuid(atoi(uid), atoi(uid), atoi(uid)))
		fail("setresuid");
	data[0].permitted = data[0].effective = data[0].inheritable = (__u32)ambient;
	data[1].permitted = data[1].effective = data[1].inheritable = (__u32)(ambient >> 32);
	if (syscall(SYS_capset, &header, data))
		fail("capset");
	for (int cap = 0; cap <= CAP_LAST_CAP; cap++)	/* across the exec below */
		if ((ambient & (1ULL << cap)) &&
		    prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, cap, 0, 0))
			fail("ambient capability");
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0))
		fail("no_new_privs");
	names = getenv("ENTER_KEEP") ? strdup(getenv("ENTER_KEEP")) : NULL;
	if (getenv("ENTER_KEEP") && !names)
		fail("copy environment names");
	for (char *n = names ? strtok(names, " ") : NULL; n; n = strtok(NULL, " ")) {
		const char *value = getenv(n);
		if (value) {
			struct kept_variable *grown = realloc(keep, (kept + 1) * sizeof(*keep));
			if (!grown)
				fail("allocate environment");
			keep = grown;
			keep[kept].name = n;
			keep[kept].value = strdup(value);
			if (!keep[kept].value)
				fail("copy environment value");
			kept++;
		}
	}
	if (clearenv())
		fail("clearenv");
	for (size_t i = 0; i < kept; i++) {
		if (setenv(keep[i].name, keep[i].value, 1))
			fail("restore environment");
		free(keep[i].value);
	}
	free(keep);
	free(names);
	setenv("PATH", "/system/bin:/vendor/bin", 1);
	setenv("LD_LIBRARY_PATH", libs, 1);
	setenv("LD_PRELOAD", preload ? preload : "/system/lib64/omarchy-android-shim.so", 1);
	command = calloc(argc, sizeof(*command));
	if (!command)
		fail("calloc");
	command[0] = "/system/bin/linker64";
	for (int i = 2; i < argc; i++)
		command[i - 1] = argv[i];
	execv(command[0], command);
	fail("exec");
}

/* SPDX-License-Identifier: MIT
 * Lab OplusTouch bridge. Node 31 selects host-side fingerprint touch routing;
 * fp-client reads the native touchscreen and forwards sensor-region events.
 * No touchscreen firmware mode is claimed. Other nodes are unsupported.
 * Build with the same Bionic/libbinder_ndk flags as fp-client.c.
 */
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* --- Bionic start-up --- */

typedef struct {
	void (**preinit_array)(void);
	void (**init_array)(void);
	void (**fini_array)(void);
	size_t preinit_array_count;
	size_t init_array_count;
	size_t fini_array_count;
} structors_array_t;

extern void __libc_init(void *raw_args, void (*onexit)(void),
			int (*slingshot)(int, char **, char **),
			structors_array_t const *const structors) __attribute__((noreturn));
int main(int argc, char **argv, char **envp);

/* The linker runs DT_INIT_ARRAY itself for a dynamic executable. */
static const structors_array_t structors;

__attribute__((used, noreturn)) static void start_main(void *raw_args)
{
	__libc_init(raw_args, NULL, main, &structors);
}

__asm__(".text\n"
	".global _start\n"
	".type _start, %function\n"
	"_start:\n"
	"	mov x0, sp\n"
	"	b start_main\n");

/* --- libbinder_ndk --- */

typedef struct AIBinder AIBinder;
typedef struct AIBinder_Class AIBinder_Class;
typedef struct AParcel AParcel;
typedef struct AStatus AStatus;
typedef int32_t binder_status_t;
typedef uint32_t transaction_code_t;

AIBinder_Class *AIBinder_Class_define(const char *descriptor, void *(*on_create)(void *),
				      void (*on_destroy)(void *),
				      binder_status_t (*on_transact)(AIBinder *, transaction_code_t,
								     const AParcel *, AParcel *));
AIBinder *AIBinder_new(const AIBinder_Class *clazz, void *args);
bool AIBinder_associateClass(AIBinder *binder, const AIBinder_Class *clazz);
void AIBinder_markVintfStability(AIBinder *binder);
binder_status_t AIBinder_prepareTransaction(AIBinder *binder, AParcel **in);
binder_status_t AIBinder_transact(AIBinder *binder, transaction_code_t code, AParcel **in,
				  AParcel **out, uint32_t flags);
AIBinder *AServiceManager_waitForService(const char *instance);
void ABinderProcess_startThreadPool(void);
bool ABinderProcess_setThreadPoolMaxThreadCount(uint32_t threads);
void AParcel_delete(AParcel *parcel);
binder_status_t AParcel_readStatusHeader(const AParcel *parcel, AStatus **status);
binder_status_t AParcel_writeStatusHeader(AParcel *parcel, const AStatus *status);
AStatus *AStatus_newOk(void);
bool AStatus_isOk(const AStatus *status);
const char *AStatus_getDescription(const AStatus *status);
void AStatus_deleteDescription(const char *description);
void AStatus_delete(AStatus *status);
int32_t AStatus_getServiceSpecificError(const AStatus *status);
int32_t AParcel_getDataPosition(const AParcel *parcel);
binder_status_t AParcel_setDataPosition(const AParcel *parcel, int32_t position);
int32_t AParcel_getDataSize(const AParcel *parcel);
binder_status_t AParcel_writeInt32(AParcel *parcel, int32_t value);
binder_status_t AParcel_writeInt64(AParcel *parcel, int64_t value);
binder_status_t AParcel_writeFloat(AParcel *parcel, float value);
binder_status_t AParcel_writeBool(AParcel *parcel, bool value);
binder_status_t AParcel_writeString(AParcel *parcel, const char *string, int32_t length);
binder_status_t AParcel_writeByteArray(AParcel *parcel, const int8_t *array, int32_t length);
binder_status_t AParcel_writeInt32Array(AParcel *parcel, const int32_t *array, int32_t length);
binder_status_t AParcel_writeStrongBinder(AParcel *parcel, AIBinder *binder);
binder_status_t AParcel_readInt32(const AParcel *parcel, int32_t *value);
binder_status_t AParcel_readInt64(const AParcel *parcel, int64_t *value);
binder_status_t AParcel_readStrongBinder(const AParcel *parcel, AIBinder **binder);
binder_status_t AParcel_readByteArray(const AParcel *parcel, void *data,
				      bool (*allocator)(void *data, int32_t length, int8_t **buffer));

#define STATUS_OK			0
#define STATUS_UNKNOWN_TRANSACTION	(-74)	/* -EBADMSG */
#define STATUS_DEAD_OBJECT		(-32)	/* -EPIPE */
#define GET_INTERFACE_VERSION		0x00ffffffu
#define GET_INTERFACE_HASH		0x00fffffeu


#define TOUCH_DESC "vendor.oplus.hardware.touch.IOplusTouch"
#define MODE "/data/vendor/fingerprint/touch-mode"
extern binder_status_t AServiceManager_addService(AIBinder *, const char *);
extern void ABinderProcess_joinThreadPool(void);
extern binder_status_t AParcel_readString(const AParcel *, void *, bool (*)(void *, int32_t, char **));
static void *created(void *p) { return p; }
static void destroyed(void *p) { (void)p; }
static bool string_buffer(void *data, int32_t size, char **out)
{
    if (size < 1 || size > 32) return false;
    *out = data; return true;
}
static binder_status_t transact(AIBinder *binder, transaction_code_t code,
                                const AParcel *in, AParcel *out)
{
    int32_t device = -1, node = -1, result = 0;
    char value[32] = {0};
    (void)binder;
    if (code >= 2 && code <= 4) {
        if (AParcel_readInt32(in, &device) || AParcel_readInt32(in, &node)) return -22;
        if (code == 4 && AParcel_readString(in, value, string_buffer)) return -22;
    }
    fprintf(stderr, "touch: method=%u device=%d node=%d value=%s\n", code, device, node, value);
    if (code != 1 && code != 2 && code != 3 && code != 4 &&
        code != GET_INTERFACE_VERSION && code != GET_INTERFACE_HASH) return STATUS_UNKNOWN_TRANSACTION;
    bool supported = device == 0 && node == 31;
    if (code == 2) result = supported ? 1 : 0;
    if (code == 4) {
        result = -95;
        if (supported && (!strcmp(value, "0") || !strcmp(value, "1"))) {
            int fd = open(MODE, O_WRONLY | O_TRUNC | O_CLOEXEC);
            result = fd >= 0 && write(fd, value, 1) == 1 ? 0 : -5;
            if (fd >= 0) close(fd);
        }
    }
    AStatus *status = AStatus_newOk();
    binder_status_t ret = AParcel_writeStatusHeader(out, status);
    AStatus_delete(status);
    if (ret) return ret;
    if (code == GET_INTERFACE_VERSION) return AParcel_writeInt32(out, 2);
    if (code == GET_INTERFACE_HASH) return AParcel_writeString(out, "ef41c5fab372bb5ad6a417f606845c87cf0e9b17", 40);
    if (code == 3) {
        if (supported) {
            int fd = open(MODE, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) { if (read(fd, value, 1) != 1) value[0] = 0; close(fd); }
        }
        return AParcel_writeString(out, value, strlen(value));
    }
    return AParcel_writeInt32(out, result);
}
int main(int argc, char **argv, char **envp)
{
    (void)argc; (void)argv; (void)envp;
    int fd = open(MODE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0 || write(fd, "0", 1) != 1) return 1;
    close(fd);
    AIBinder_Class *type = AIBinder_Class_define(TOUCH_DESC, created, destroyed, transact);
    AIBinder *binder = AIBinder_new(type, NULL);
    AIBinder_markVintfStability(binder);
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    if (AServiceManager_addService(binder, TOUCH_DESC "/default")) return 1;
    ABinderProcess_joinThreadPool();
    return 1;
}

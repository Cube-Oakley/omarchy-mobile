// SPDX-License-Identifier: MIT
/* Diagnostic only: stock APS's native command ABI, without ART or JNI.
 * Built against Android's platform libc++ (__1), as libAlgoProcess is.
 * The ABI was inspected on CPH2655_16.0.10.501; it is not a public SDK.
 * No camera is opened, no algorithm initialised, no image submitted.
 */
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <string>
#include <vector>

using Map = std::map<std::string, std::vector<std::string>>;
using Transact = int (*)(int, Map &, Map &);
using Callback = int (*)(int, Map &, Map &);
// JNIAction uses an integer; the input/output maps may be null.
using RequestAction = void (*)(int, Map *, Map *);
static std::atomic<unsigned> unsupportedCallbacks{0};
static std::atomic<unsigned> unavailableJvmRequests{0};

static void dump(const Map &map)
{
	for (const auto &[key, values] : map) {
		std::printf("  %s:", key.c_str());
		for (const auto &value : values)
			std::printf(" [%s]", value.c_str());
		std::puts("");
	}
}

static int callback(int code, Map &, Map &)
{
	// 11 requests OPLUS thread scheduling hints. Linux keeps its scheduler.
	if (code == 11)
		return 0;
	++unsupportedCallbacks;
	std::fprintf(stderr, "unsupported APS callback: %d\n", code);
	return -1;
}

static void requestAction(int action, Map *, Map *out)
{
	switch (action) {
	case 14: // JNI_ACTION_GET_HEIF_FLAG: no Java HEIF encoder in this host.
		if (out) {
			(*out)["jni_data_bool_heif_appflag"] = {"0"};
			return;
		}
		break;
	case 8: // Attach JVM thread: deliberately leave its JNIEnv unavailable.
		++unavailableJvmRequests;
		return;
	case 9: // Detach JVM thread: no JVM was attached.
		return;
	}
	++unsupportedCallbacks;
	std::fprintf(stderr, "unsupported APS JNI action: %d\n", action);
}

template <typename T>
static T symbol(void *library, const char *name)
{
	dlerror();
	auto value = reinterpret_cast<T>(dlsym(library, name));
	const char *error = dlerror();
	if (error || !value) {
		std::fprintf(stderr, "%s: %s\n", name, error ? error : "null symbol");
		std::exit(1);
	}
	return value;
}

static std::string key(void *library, const char *name, const char *expected)
{
	// Read the library's own std::string, and check the inspected protocol.
	const auto &value = *symbol<const std::string *>(library, name);
	if (value != expected) {
		std::fprintf(stderr, "unsupported APS key ABI: %s\n", name);
		std::exit(1);
	}
	return value;
}

static bool call(Transact transact, int code, Map &in, Map &out)
{
	out.clear();
	const int status = transact(code, in, out);
	std::printf("transact %d: %d\n", code, status);
	dump(out);
	return status == 0;
}

static bool hasResult(const Map &out, const std::string &key, const char *value)
{
	const auto entry = out.find(key);
	return entry != out.end() && entry->second.size() == 1 && entry->second[0] == value;
}

int main(int argc, char **argv)
{
	const bool lifecycle = argc == 2 && !std::strcmp(argv[1], "--lifecycle");
	if (argc > 2 || (argc == 2 && !lifecycle && std::strcmp(argv[1], "--inventory"))) {
		std::fprintf(stderr, "usage: aps-probe [--inventory|--lifecycle]\n");
		return 2;
	}
	std::setbuf(stdout, nullptr);
	void *library = dlopen("/odm/lib64/libAlgoProcess.so", RTLD_NOW | RTLD_GLOBAL);
	if (!library) {
		std::fprintf(stderr, "libAlgoProcess: %s\n", dlerror());
		return 1;
	}
	auto transact = symbol<Transact>(library, "onTransact");
	const auto versionKey = key(library, "g_KeyGetApsVersion_result", "getapsversion_result_STRING_BASIC_");
	const auto listParam = key(library, "g_KeyGetDumpAlgoList_params", "getdumpalgolist_params_INT_BASIC_");
	const auto listResult = key(library, "g_KeyGetDumpAlgoList_result", "getdumpalgolist_result_STRING_BASIC_ARRAYVALUE_");
	// Resolve all keys and callbacks before creating a client.
	const auto userId = key(library, "g_KeyCreate_userId", "create_userId_INT_BASIC_");
	const auto cameraUnit = key(library, "g_KeyCreate_isCameraUnit", "create_isCameraUnit_BOOLEAN_BASIC_");
	const auto apsVersion = key(library, "g_KeyCreate_apsVersion", "create_apsVersion_INT_BASIC_");
	const auto createResult = key(library, "g_KeyCreate_result", "create_result_INT_BASIC_");
	auto setCallback = symbol<void (*)(Callback)>(library, "setOnTransactCallback");
	auto setRequest = symbol<void (*)(RequestAction)>(library, "setRequestActionCallback");
	Map in, out;
	if (!call(transact, 23, in, out) || !hasResult(out, versionKey, "V001.000.000")) {
		std::fprintf(stderr, "unsupported or missing APS protocol version\n");
		return 1;
	}
	bool ok = true;
	if (lifecycle) {
		setCallback(callback);
		setRequest(requestAction);
		in = {{userId, {"0"}}, {cameraUnit, {"1"}}, {apsVersion, {"2"}}};
		ok = call(transact, 2, in, out) && hasResult(out, createResult, "0");
	}
	if (ok) {
		for (int type : {0, 1}) {
			std::printf("%s registry (not a capability test):\n", type ? "capture" : "preview");
			in = {{listParam, {std::to_string(type)}}};
			bool called = call(transact, 24, in, out);
			auto entry = out.find(listResult);
			ok = called && entry != out.end() && !entry->second.empty() && ok;
		}
	}
	if (lifecycle) {
		in.clear();
		// The dispatcher returns status; destroy has no result map in this ABI.
		const bool destroyed = call(transact, 3, in, out);
		ok = destroyed && ok;
	}
	ok = ok && !unsupportedCallbacks.load();
	std::printf("diagnostic=%s unsupported_callbacks=%u unavailable_jvm_requests=%u\n",
		ok ? "pass" : "fail", unsupportedCallbacks.load(), unavailableJvmRequests.load());
	std::puts("image_processing=unverified; registry/lifecycle success does not enable camera modes");
	// No dlclose: APS has global destructors and owns background threads.
	return ok ? 0 : 1;
}

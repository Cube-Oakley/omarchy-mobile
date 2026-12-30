// SPDX-License-Identifier: MIT
/*
 * stub-services NAME[=DESCRIPTOR]...: registers each NAME with the service
 * manager as a Binder object that answers every call with
 * UNKNOWN_TRANSACTION, and stays. DESCRIPTOR (default NAME) is the interface
 * it claims, for clients that check it (an AIDL proxy's fromBinder()).
 *
 * For the camera lab (scripts/camera-stock/cam-hal-lab.sh): stock's camera
 * libraries look up Android services that do not run here (OPLUS's
 * osensemanager) through libbinder's getService(), which retries a missing
 * service for 5 s each time, or retry themselves (OPLUS's charger HAL); with
 * a stub there the lookup answers at once and the calls fail, which those
 * libraries carry on from.
 */
#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdio>
#include <string>

namespace {

void *create(void *args)
{
	return args;
}

void destroy(void *)
{
}

binder_status_t transact(AIBinder *, transaction_code_t, const AParcel *, AParcel *)
{
	return STATUS_UNKNOWN_TRANSACTION;
}

} // namespace

int main(int argc, char **argv)
{
	ABinderProcess_setThreadPoolMaxThreadCount(1);
	for (int i = 1; i < argc; i++) {
		const std::string arg = argv[i];
		const size_t equals = arg.find('=');
		const std::string name = arg.substr(0, equals);
		/* Classes live as long as the process: never freed. */
		auto *descriptor = new std::string(equals == std::string::npos ? name : arg.substr(equals + 1));
		AIBinder_Class *stub = AIBinder_Class_define(descriptor->c_str(), create, destroy, transact);
		AIBinder *binder = AIBinder_new(stub, nullptr);
		binder_exception_t result = AServiceManager_addService(binder, name.c_str());
		std::fprintf(stderr, "stub-services: %s (%s) %s\n", name.c_str(), descriptor->c_str(),
			     result == EX_NONE ? "registered" : "not registered");
	}
	ABinderProcess_joinThreadPool();
	return 1;
}

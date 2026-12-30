// SPDX-License-Identifier: MIT
/*
 * C++ half of the camera lab's compatibility layer, preloaded beside
 * cam-shim.c into stock's camera provider. In the lab's single linker
 * namespace the vendor libbase serves every library, but the system side
 * of EGL (libgraphicsenv) needs two android::base::Join instantiations
 * only the system libbase exports. OPLUS's EIS library links EGL, so
 * without them it does not load and its node calls a null function.
 * Built like cam-client (build-client.sh): the platform libc++ ABI.
 */
#include <string>
#include <vector>

namespace android {
namespace base {

template <typename ContainerT, typename SeparatorT>
std::string Join(ContainerT &&things, SeparatorT separator);

template <typename SeparatorT>
static std::string join(const std::vector<std::string> &things, SeparatorT separator)
{
	std::string result;
	for (size_t i = 0; i < things.size(); i++) {
		if (i)
			result += separator;
		result += things[i];
	}
	return result;
}

template <>
__attribute__((visibility("default"))) std::string
Join<std::vector<std::string> &, char>(std::vector<std::string> &things, char separator)
{
	return join(things, separator);
}

template <>
__attribute__((visibility("default"))) std::string
Join<std::vector<std::string> &, const char *>(std::vector<std::string> &things,
					       const char *separator)
{
	return join(things, separator);
}

} // namespace base
} // namespace android

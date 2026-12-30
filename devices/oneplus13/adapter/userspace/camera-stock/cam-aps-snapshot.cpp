// SPDX-License-Identifier: MIT
// Read-only camera metadata snapshot for the experimental APS worker.
// No provider callback registration and no camera session is opened.
#include "cam-hal.h"
#include <cerrno>
#include <climits>

static bool writeNew(const std::string &path, const void *data, size_t size)
{
	int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) {
		std::fprintf(stderr, "%s: %s\n", path.c_str(), strerror(errno));
		return false;
	}
	const char *p = static_cast<const char *>(data);
	bool ok = true;
	while (size) {
		ssize_t n = write(fd, p, size);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { ok = false; break; }
		p += n;
		size -= n;
	}
	if (close(fd) != 0) ok = false;
	if (!ok) {
		std::fprintf(stderr, "%s: incomplete write\n", path.c_str());
		unlink(path.c_str());
	}
	return ok;
}

static bool saveMetadata(const std::string &path, const CameraMetadata &value)
{
	size_t size = value.metadata.size();
	if (size == 0 || validate_camera_metadata_structure(metadata(value), &size) != 0 ||
	    get_camera_metadata_size(metadata(value)) != size) {
		std::fprintf(stderr, "%s: invalid or empty metadata\n", path.c_str());
		return false;
	}
	std::printf("%s: %zu bytes, %zu entries\n", path.c_str(), size,
		    get_camera_metadata_entry_count(metadata(value)));
	return writeNew(path, value.metadata.data(), size);
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		std::fprintf(stderr, "usage: cam-aps-snapshot CAMERA_INDEX OUTPUT_PREFIX\n");
		return 2;
	}
	char *end = nullptr;
	errno = 0;
	long index = strtol(argv[1], &end, 10);
	if (errno || end == argv[1] || *end || index < 0 || index > INT_MAX) return 2;
	ABinderProcess_setThreadPoolMaxThreadCount(2);
	ABinderProcess_startThreadPool();
	ndk::SpAIBinder binder(AServiceManager_checkService(kProvider));
	auto provider = ICameraProvider::fromBinder(binder);
	if (!provider) { std::fprintf(stderr, "camera provider unavailable\n"); return 1; }
	std::vector<std::string> ids;
	if (!provider->getCameraIdList(&ids).isOk() || static_cast<size_t>(index) >= ids.size()) return 1;
	std::shared_ptr<ICameraDevice> device;
	if (!provider->getCameraDeviceInterface(ids[index], &device).isOk() || !device) return 1;
	CameraMetadata logical;
	if (!device->getCameraCharacteristics(&logical).isOk()) return 1;
	const std::string prefix = argv[2];
	if (!saveMetadata(prefix + ".metadata", logical)) return 1;
	std::vector<aidl::android::hardware::camera::common::VendorTagSection> sections;
	if (!provider->getVendorTags(&sections).isOk()) return 1;
	std::string tags;
	uint32_t apsIds = 0, apsNames = 0;
	for (const auto &section : sections)
		for (const auto &tag : section.tags) {
			const auto name = section.sectionName + "." + tag.tagName;
			if (name == "com.oplus.vendor.tag.ids") apsIds = static_cast<uint32_t>(tag.tagId);
			if (name == "com.oplus.vendor.tag.names") apsNames = static_cast<uint32_t>(tag.tagId);
			tags += std::to_string(tag.tagId) + "\t" + std::to_string(static_cast<int>(tag.tagType)) +
				"\t" + name + "\n";
		}
	if (!writeNew(prefix + ".vendor.tsv", tags.data(), tags.size())) return 1;
	// APS uses OPLUS's embedded tag map, not simply all provider vendor tags.
	camera_metadata_ro_entry_t tagIds, tagNames;
	if (!apsIds || !apsNames ||
	    find_camera_metadata_ro_entry(metadata(logical), apsIds, &tagIds) ||
	    find_camera_metadata_ro_entry(metadata(logical), apsNames, &tagNames) ||
	    tagIds.type != TYPE_INT32 || tagNames.type != TYPE_BYTE) {
		std::fprintf(stderr, "OPLUS APS vendor tag map unavailable\n");
		return 1;
	}
	std::string apsTags, name;
	size_t tagIndex = 0;
	for (size_t i = 0; i <= tagNames.count; ++i) {
		const char c = i == tagNames.count ? ';' : static_cast<char>(tagNames.data.u8[i]);
		if (c == ';') {
			if (name.empty()) continue;
			if (tagIndex >= tagIds.count) return 1;
			apsTags += name + "\t" + std::to_string(tagIds.data.i32[tagIndex++]) + "\n";
			name.clear();
		} else if (c != ' ' && c != '\0') {
			if (c == '\t' || c == '\n' || c == '\r') return 1;
			name += c;
		}
	}
	if (tagIndex != tagIds.count || !tagIndex) return 1;
	if (!writeNew(prefix + ".aps-tags.tsv", apsTags.data(), apsTags.size())) return 1;
	std::printf("APS vendor tags: %zu\n", tagIndex);
	camera_metadata_ro_entry_t entry;
	std::string manifest = "camera=" + ids[index] + "\n";
	if (!find_camera_metadata_ro_entry(metadata(logical), ANDROID_LOGICAL_MULTI_CAMERA_PHYSICAL_IDS, &entry)) {
		for (size_t start = 0; start < entry.count;) {
			size_t stop = start;
			while (stop < entry.count && entry.data.u8[stop]) ++stop;
			if (stop == entry.count || stop == start) return 1;
			std::string id(reinterpret_cast<const char *>(entry.data.u8 + start), stop - start);
			// IDs are used in filenames; refuse separators and unusual characters.
			if (id.find_first_not_of("0123456789") != std::string::npos) return 1;
			CameraMetadata physical;
			// AIDL only accepts hidden IDs in getPhysicalCameraCharacteristics.
			// Public physical cameras must be queried through their own device.
			std::shared_ptr<ICameraDevice> publicDevice;
			const std::string suffix = "/" + id;
			for (const auto &name : ids)
				if (name.size() >= suffix.size() &&
				    name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
					if (!provider->getCameraDeviceInterface(name, &publicDevice).isOk()) return 1;
					break;
				}
			auto status = publicDevice ? publicDevice->getCameraCharacteristics(&physical) :
				device->getPhysicalCameraCharacteristics(id, &physical);
			if (!status.isOk()) {
				std::fprintf(stderr, "physical %s: %s\n", id.c_str(), status.getDescription().c_str());
				return 1;
			}
			if (!saveMetadata(prefix + ".physical-" + id + ".metadata", physical)) return 1;
			manifest += "physical=" + id + "\n";
			start = stop + 1;
		}
	}
	// Written last: absence of this file means the snapshot is incomplete.
	return writeNew(prefix + ".complete", manifest.data(), manifest.size()) ? 0 : 1;
}

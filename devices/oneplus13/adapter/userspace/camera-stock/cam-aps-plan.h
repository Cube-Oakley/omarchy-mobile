// SPDX-License-Identifier: MIT
// Experimental request generation from a saved, genuine APS decision.
// Inspected rear-common Turbo HDR, telephoto Hybrid RAW and 1x night HDR plans.
#pragma once
#include <fstream>
#include <sstream>
#include <climits>
#include <set>
#include <cmath>
#include <cstdlib>

namespace aps_plan {
struct Tag { std::string section, name; int type; };
static std::map<uint32_t, Tag> tags;
static std::map<std::string, uint32_t> ids;
static int count(const vendor_tag_ops_t *) { return static_cast<int>(tags.size()); }
static void all(const vendor_tag_ops_t *, uint32_t *out) { for (const auto &v : tags) *out++ = v.first; }
static const char *section(const vendor_tag_ops_t *, uint32_t id) {
    auto it = tags.find(id); return it == tags.end() ? nullptr : it->second.section.c_str();
}
static const char *name(const vendor_tag_ops_t *, uint32_t id) {
    auto it = tags.find(id); return it == tags.end() ? nullptr : it->second.name.c_str();
}
static int type(const vendor_tag_ops_t *, uint32_t id) {
    auto it = tags.find(id); return it == tags.end() ? -1 : it->second.type;
}
extern "C" int set_camera_metadata_vendor_ops(const vendor_tag_ops_t *);
static vendor_tag_ops_t ops = {count, all, section, name, type, {}};

static bool registerTags(const std::shared_ptr<ICameraProvider> &provider)
{
    std::vector<aidl::android::hardware::camera::common::VendorTagSection> sections;
    if (!provider->getVendorTags(&sections).isOk()) return false;
    for (const auto &s : sections) for (const auto &t : s.tags) {
        uint32_t id = static_cast<uint32_t>(t.tagId);
        if (!tags.emplace(id, Tag{s.sectionName, t.tagName, static_cast<int>(t.tagType)}).second ||
            !ids.emplace(s.sectionName + "." + t.tagName, id).second) return false;
    }
    return set_camera_metadata_vendor_ops(&ops) == 0;
}

// Drops TAG from SETTINGS (absent already is fine).
static bool erase(CameraMetadata &settings, uint32_t tag)
{
    camera_metadata_t *copy = clone_camera_metadata(metadata(settings));
    if (!copy) return false;
    camera_metadata_entry_t entry;
    bool ok = find_camera_metadata_entry(copy, tag, &entry) || delete_camera_metadata_entry(copy, entry.index) == 0;
    if (ok) {
        const uint8_t *data = reinterpret_cast<const uint8_t *>(copy);
        settings.metadata.assign(data, data + get_camera_metadata_size(copy));
    }
    free_camera_metadata(copy);
    return ok;
}

template <typename T>
static bool setTyped(CameraMetadata &settings, uint32_t tag, const std::vector<T> &values, int expectedType)
{
    if (get_camera_metadata_tag_type(tag) != expectedType || values.empty() || values.size() > 64) return false;
    const camera_metadata_t *in = metadata(settings);
    camera_metadata_t *copy = allocate_camera_metadata(get_camera_metadata_entry_count(in) + 1,
        get_camera_metadata_data_count(in) + values.size() * sizeof(T) + 8);
    if (!copy) return false;
    camera_metadata_entry_t old;
    bool ok = append_camera_metadata(copy, in) == 0;
    if (ok) ok = !find_camera_metadata_entry(copy, tag, &old) ?
        update_camera_metadata_entry(copy, old.index, values.data(), values.size(), nullptr) == 0 :
        add_camera_metadata_entry(copy, tag, values.data(), values.size()) == 0;
    if (ok) ok = sort_camera_metadata(copy) == 0;
    camera_metadata_ro_entry_t stored;
    if (ok) ok = !find_camera_metadata_ro_entry(copy, tag, &stored) && stored.type == expectedType &&
        stored.count == values.size() && !memcmp(stored.data.u8, values.data(), values.size() * sizeof(T));
    if (ok) {
        const uint8_t *data = reinterpret_cast<const uint8_t *>(copy);
        settings.metadata.assign(data, data + get_camera_metadata_size(copy));
    }
    free_camera_metadata(copy);
    return ok;
}

static bool set(CameraMetadata &settings, uint32_t tag, const std::vector<int32_t> &values)
{
    return setTyped(settings, tag, values, TYPE_INT32);
}

static bool vendorBytes(CameraMetadata &settings, const char *key, const std::vector<uint8_t> &values)
{
    auto it = ids.find(key);
    if (it == ids.end() || !setTyped(settings, it->second, values, TYPE_BYTE)) {
        std::fprintf(stderr, "cannot set required stock byte tag %s\n", key); return false;
    }
    return true;
}

static bool vendor(CameraMetadata &settings, const char *key, const std::vector<int32_t> &values)
{
    auto it = ids.find(key);
    if (it == ids.end() || !set(settings, it->second, values)) {
        std::fprintf(stderr, "cannot set required stock request tag %s\n", key); return false;
    }
    return true;
}

struct Plan {
    std::map<std::string, std::string> fields;
    std::vector<int32_t> ev;
    std::vector<int32_t> sensorModes;
    // Feature 73: the sensor mode of each capture request; 6 (FULL_QBC) goes
    // to the full-size stream only (Camera2Impl.filterQBCCaptureSurface).
    std::vector<int32_t> requestModes;
    int fullQbcSizeType = -1;	// previewdecision_full_qbc_out_size_type
    std::string source;
    std::string zoomSource;
    float zoom = 1.0f;
    bool mainSat = false;
    bool telephoto = false;	// the telephoto (APS camera 3, master pipeline 2)
    bool ultrawide = false;	// the 0.6-1x lens (APS camera 2, master pipeline 0)
    bool front = false;	// the front camera (APS camera 1, no SAT: master pipeline -1)
    bool hires = false;	// stock's Hi-Res: the main lens as HAL camera 2 (APS camera 0, no SAT)
    bool night = false;
    bool nightBurst = false;
    int frames = 0, precollect = 0, feature = 0, bracket = 0;
    int masterPipeline = -1;
    int aisState = 0;
    int zoomFeature = -1;	// previewdecision_zoom_feature (4: the sensor zooms in itself)

    static bool integer(const std::string &text, int32_t *result) {
        if (text.empty()) return false;
        char *end;
        errno = 0;
        long value = strtol(text.c_str(), &end, 10);
        if (errno || *end || value < INT32_MIN || value > INT32_MAX) return false;
        *result = static_cast<int32_t>(value); return true;
    }
    // The decision request saved beside decision-N.tsv (decision-request-N.tsv),
    // kept verbatim in zoomSource.
    bool readRequest(const char *path, std::map<std::string, std::string> *request) {
        std::string decisionPath(path), line;
        size_t slash = decisionPath.find_last_of('/');
        std::string base = decisionPath.substr(slash == std::string::npos ? 0 : slash + 1);
        if (base.size() <= 13 || base.compare(0, 9, "decision-") ||
            base.compare(base.size() - 4, 4, ".tsv") ||
            base.substr(9, base.size() - 13).find_first_not_of("0123456789") != std::string::npos) return false;
        const std::string requestPath = (slash == std::string::npos ? "" : decisionPath.substr(0, slash + 1)) +
            "decision-request-" + base.substr(9);
        struct stat st;
        if (stat(requestPath.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_size < 1 || st.st_size > 65536) return false;
        std::ifstream requestFile(requestPath);
        zoomSource.assign(std::istreambuf_iterator<char>(requestFile), {});
        if (zoomSource.size() != static_cast<size_t>(st.st_size)) return false;
        std::istringstream requestLines(zoomSource);
        while (std::getline(requestLines, line)) {
            size_t tab = line.find('\t');
            if (!tab || tab == std::string::npos || line.find('\t', tab + 1) != std::string::npos ||
                !request->emplace(line.substr(0, tab), line.substr(tab + 1)).second) return false;
        }
        return true;
    }
    // anyRearLens: a rear session that follows zoom across its lenses (stock's
    // sat_photo_case, RAW on the logical camera); the decision names the lens.
    bool read(const char *path, bool telephotoSession = false, bool nightCapture = false, bool frontCamera = false,
              bool anyRearLens = false, bool hiresCamera = false) {
        night = nightCapture;
        front = frontCamera;
        hires = hiresCamera;
        if (night && (telephotoSession || front || anyRearLens || hires)) return false;
        if (anyRearLens && (telephotoSession || front || hires)) return false;
        if (hires && (telephotoSession || front)) return false;
        struct stat st;
        if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size < 1 || st.st_size > 65536) return false;
        std::ifstream file(path);
        source.assign(std::istreambuf_iterator<char>(file), {});
        if (source.size() != static_cast<size_t>(st.st_size)) return false;
        std::istringstream lines(source);
        std::string line;
        while (std::getline(lines, line)) {
            size_t tab = line.find('\t');
            if (!tab || tab == std::string::npos || line.find('\t', tab + 1) != std::string::npos ||
                !fields.emplace(line.substr(0, tab), line.substr(tab + 1)).second) return false;
        }
        if (!integer(fields["previewdecision_multiframecnt"], &frames) ||
            !integer(fields["previewdecision_precollect_frame_count"], &precollect) ||
            !integer(fields["previewdecision_feature_type"], &feature) ||
            !integer(fields["previewdecision_bracket_mode"], &bracket) ||
            !integer(fields["previewdecision_ais_state"], &aisState)) return false;
        telephoto = telephotoSession ||
            (anyRearLens && fields["previewdecision_physical_camera_id"] == "3" &&
             fields["previewdecision_master_pipeline"] == "2");
        bool inspectedHybridRaw = false;
        if (hires) {
            // Stock's Hi-Res in bright light (59, ALGO_QUADCFA_MFNR): three
            // RAW16 frames read out at full resolution (sensor mode 0), none
            // precollected, merged by APS's MFNR, CFR and upscale nodes. In
            // dim light (48, ALGO_TURBO_HDR_DAYTIME_NOLINT) Photo's five (to
            // seven) binned frames, four precollected, on RAW16, Turbo HDR then the
            // upscale to 50 MP; darker (ALGO_TURBO_HDR_NIGHT) eight after the
            // request with the night shutter (bracket 28, two of them darker),
            // as Night's burst. A single camera (no master pipeline).
            std::fprintf(stderr, "Hi-Res decision: feature %d, %d frames, %d precollected, bracket %d, format %s, "
                "camera %s/%s, sensor modes %s, algorithms %s\n", feature, frames, precollect, bracket,
                fields["previewdecision_request_format"].c_str(), fields["previewdecision_cameraid"].c_str(),
                fields["previewdecision_physical_camera_id"].c_str(), fields["previewdecision_sensor_mode_list"].c_str(),
                fields["previewdecision_algolist"].c_str());
            const std::string hdrCfr = "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale";
            const bool merge = feature == 59 && frames == 3 && precollect == 0 && bracket == 0 &&
                fields["previewdecision_scene_mode"] == "32" && fields["previewdecision_mfsr_frame_count"] == "3" &&
                fields["previewdecision_algolist"] == "aps_algo_mfnr,aps_algo_cfr,aps_algo_upscale";
            int32_t nightDuration = 0;
            const bool burst = feature == 48 && frames == 8 && precollect == 0 && bracket == 28 &&
                fields["previewdecision_meta_index"] == "7" && fields["previewdecision_turboraw_scene"] == "3" &&
                integer(fields["previewdecision_turbo_fusion_night_total_exptime"], &nightDuration) &&
                nightDuration > 0 && nightDuration <= 5000;
            // Binned: five frames, or (October 18, a lamp in view indoors)
            // six, its fifth darker (EV -29), as Turbo HDR keeps highlights;
            // in a dimmer room at night seven (EV 0 x4, -32, -16, 0).
            const bool binned = feature == 48 && (((frames >= 5 && frames <= 7) && precollect == 4 && bracket == 25 &&
                fields["previewdecision_meta_index"] == "1") || burst) &&
                fields["previewdecision_scene_mode"] == "34" &&
                (fields["previewdecision_algolist"] == hdrCfr ||
                 fields["previewdecision_algolist"] == "aps_algo_turbo_hdr,aps_algo_mask_refine,aps_algo_upscale");
            if ((!merge && !binned) ||
                fields["previewdecision_cameraid"] != "0" || fields["previewdecision_physical_camera_id"] != "0" ||
                fields["previewdecision_master_pipeline"] != "-1" ||
                fields["previewdecision_capture_mode"] != "aiHighPixel" || fields["previewdecision_request_format"] != "32" ||
                fields["previewdecision_request_mixed_format"] != "false" ||
                (merge && fields["previewdecision_meta_index"] != "1"))
                return false;
            nightBurst = burst;
            // The request this decision answered: HighPixelMode on rear_main
            // (HAL camera 2), single, at 1x.
            std::map<std::string, std::string> request;
            if (!readRequest(path, &request) || request["camera_id"] != "0" || request["logic_camera_id"] != "2" ||
                request["camera_type"] != "rear_main" || request["sat_open"] != "0" ||
                request["multicamera_camera_mode"] != "0" || request["capture_mode"] != "aiHighPixel" ||
                request["mode_name"] != "high_pixel_mode" || request["zoom_ratio"] != "1.0") return false;
        } else if (front) {
            // The front camera (front_main; stock's front_night_case): Turbo
            // HDR on RAW10 at 3280x2464. In dim light eight frames after the
            // request with the night shutter (bracket 28,
            // ALGO_TURBO_HDR_NIGHT: the rear Night burst's request contract),
            // otherwise five with four precollected (bracket 25).
            int32_t nightDuration = 0;
            const bool frontBurst = frames == 8 && feature == 48 && bracket == 28 && precollect == 0 &&
                fields["previewdecision_meta_index"] == "7" && fields["previewdecision_turboraw_scene"] == "3" &&
                fields["previewdecision_trigger_night_se"] == "1" &&
                integer(fields["previewdecision_turbo_fusion_night_total_exptime"], &nightDuration) &&
                nightDuration > 0 && nightDuration <= 5000;
            const bool frontHdr = frames == 5 && feature == 48 && bracket == 25 && precollect == 4;
            if ((!frontBurst && !frontHdr) || fields["previewdecision_cameraid"] != "1" ||
                fields["previewdecision_capture_mode"] != "common" || fields["previewdecision_request_format"] != "37" ||
                fields["previewdecision_request_mixed_format"] != "false" ||
                fields["previewdecision_physical_camera_id"] != "1" || fields["previewdecision_master_pipeline"] != "-1")
                return false;
            // The genuine list: Turbo HDR, then the front's face, mirror and
            // upscale nodes (APS's list for camera 1).
            static const std::set<std::string> frontAlgorithms = {
                "aps_algo_turbo_hdr", "aps_algo_face_beauty", "aps_algo_face_restore", "aps_algo_facebase_retouch",
                "aps_algo_face_rectify", "aps_algo_face_info", "aps_algo_mask_refine", "aps_algo_rotate_mirror",
                "aps_algo_upscale", "aps_algo_filter", "aps_algo_watermark"};
            std::istringstream algorithms(fields["previewdecision_algolist"]);
            bool first = true;
            while (std::getline(algorithms, line, ',')) {
                if ((first && line != "aps_algo_turbo_hdr") || !frontAlgorithms.count(line)) return false;
                first = false;
            }
            if (first) return false;
            nightBurst = frontBurst;
            // The request this decision answered (the collector saves it with
            // the capture): the front camera, single, at 1x.
            std::map<std::string, std::string> request;
            if (!readRequest(path, &request) || request["camera_id"] != "1" || request["logic_camera_id"] != "1" ||
                request["camera_type"] != "front_main" || request["sat_open"] != "0" ||
                request["multicamera_camera_mode"] != "0" || request["capture_mode"] != "common" ||
                request["zoom_ratio"] != "1.0") return false;
        } else {
            // Fail closed for uninspected modes. Hybrid RAW uses the observed
            // feature-63 plan and SDK's existing EV/precollection request contract.
            int32_t nightDuration = 0;
            nightBurst = night && frames == 8 && feature == 48 && bracket == 28 && precollect == 0 &&
                fields["previewdecision_meta_index"] == "7" && fields["previewdecision_turboraw_scene"] == "3" &&
                fields["previewdecision_trigger_night_se"] == "1" &&
                integer(fields["previewdecision_turbo_fusion_night_total_exptime"], &nightDuration) &&
                nightDuration > 0 && nightDuration <= 5000;
            // Night in brighter light picks Photo's unbracketed 4-frame DOL plan.
            // Main-sensor zoom with a full-size viewfinder: feature 74
            // (TURBO_RAW_IZOOM_2DOL_QBC, 2x) is the 4-frame DOL plan with the
            // sensor zooming in itself; its crop fits the 4096x3072 RAW streams.
            // 73 (TURBO_RAW_2DOL_QBC, ~1.5x) reads one frame out at full
            // resolution (8192x6144, its own stream); the collector takes it only
            // in a session that configured that stream (APS_FULLSIZE_RAW).
            const bool fullQbc = feature == 73 && !telephoto && std::getenv("APS_FULLSIZE_RAW");
            const bool inspectedTurboHdr = night ? ((frames == 5 && feature == 50 && bracket == 25) ||
                                                    (frames == 4 && feature == 50 && bracket == 0) || nightBurst) :
                ((frames == 5 && feature == 48 && bracket == 25) ||
                 (frames == 5 && fullQbc && bracket == 25) ||
                 (frames == 4 && (feature == 50 || (feature == 74 && !telephoto)) && bracket == 0));
            // Feature 64 (HYBRIDRAW_HDR_SR_IZOOM_QUADBAYER): Hybrid RAW with the
            // telephoto zooming in itself and HDR fusion, its 7th frame darker.
            // Its black bands were stock GL's tiling of CPU uploads without
            // the A830's UBWC mode (fixed in the GSL adapter, October 19).
            // APS_HDR_FUSION_TELE=0 refuses it (the worker then plans 63).
            const char *fusionSwitch = std::getenv("APS_HDR_FUSION_TELE");
            const bool hdrFusionTele = feature == 64 && !(fusionSwitch && !std::strcmp(fusionSwitch, "0"));
            inspectedHybridRaw = telephoto && frames == 7 && (feature == 63 || hdrFusionTele) && bracket == 25 &&
                precollect == 6 && fields["previewdecision_meta_index"] == "1" &&
                fields["previewdecision_sensormask"] == "0,0,1,0";
            if ((!inspectedTurboHdr && !inspectedHybridRaw) || (inspectedTurboHdr && !nightBurst && precollect != 4) ||
                fields["previewdecision_cameraid"] != "0" || fields["previewdecision_capture_mode"] != (night ? "night" : "common") ||
                fields["previewdecision_request_format"] != (night ? "32" : "37") ||
                fields["previewdecision_request_mixed_format"] != "false") return false;
            const std::string satHdrCfr = "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale";
            // Fresh main-sensor DOL decisions may enable or omit CFR, as may
            // the five-frame 48 without DOL (ALGO_TURBO_HDR_DAYTIME_NOLINT:
            // exposure compensation, or APS set up for 50 MP). Preserve the
            // genuine list; the capture geometry is identical in both cases.
            const std::string satHdrAlgorithms = !telephoto && (feature == 48 || feature == 50 || feature == 73 || feature == 74) &&
                fields["previewdecision_algolist"] == satHdrCfr ?
                satHdrCfr : "aps_algo_turbo_hdr,aps_algo_mask_refine,aps_algo_upscale";
            // The ultrawide (0.6-1x): Photo's 4-frame DOL plan on APS camera 2,
            // master pipeline 0, with distortion correction.
            ultrawide = !telephoto && !night && feature == 50 && fields["previewdecision_physical_camera_id"] == "2";
            // With or without CFR, as on the main camera.
            const std::string wideCfr = "aps_algo_turbo_hdr,aps_algo_rectify,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale";
            // Hybrid RAW with or without CFR too (a backlit window scene, October
            // 18: APS added it at 10x and 30x).
            const std::string hybridCfr = "aps_algo_hybridraw,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale";
            const std::string hybridAlgorithms = fields["previewdecision_algolist"] == hybridCfr ? hybridCfr :
                "aps_algo_hybridraw,aps_algo_mask_refine,aps_algo_upscale";
            const std::string mainAlgorithms = !ultrawide ? satHdrAlgorithms :
                fields["previewdecision_algolist"] == wideCfr ? wideCfr :
                "aps_algo_turbo_hdr,aps_algo_rectify,aps_algo_mask_refine,aps_algo_upscale";
            mainSat = !telephoto && inspectedTurboHdr &&
                fields["previewdecision_physical_camera_id"] == (ultrawide ? "2" : "0") &&
                fields["previewdecision_master_pipeline"] == (ultrawide ? "0" : "1") &&
                fields["previewdecision_sensormask"] == (ultrawide ? "1,0,0,0" : "0,1,0,0") &&
                fields["previewdecision_algolist"] == mainAlgorithms;
            if (night && (!mainSat || fields["previewdecision_night_total_exptime"] != "0" ||
                fields["previewdecision_meta_index"] != (nightBurst ? "7" : "1"))) return false;
            if (telephoto || mainSat) {
                if (fields["previewdecision_physical_camera_id"] != (telephoto ? "3" : ultrawide ? "2" : "0") ||
                    fields["previewdecision_master_pipeline"] != (telephoto ? "2" : ultrawide ? "0" : "1") ||
                    fields["previewdecision_scene_mode"] != (inspectedHybridRaw ? "39" : "34") ||
                    fields["previewdecision_algolist"] != (inspectedHybridRaw ? hybridAlgorithms : mainAlgorithms)) return false;
                // Bind zoom to the saved request for this exact decision frame.
                std::map<std::string, std::string> request;
                if (!readRequest(path, &request)) return false;
                if (request["camera_id"] != "0" || request["capture_mode"] != (night ? "night" : "common") ||
                    request["camera_type"] != "rear_sat" || request["sat_open"] != "1" ||
                    request["upscale_open"] != "1") return false;
                char *end;
                const char *value = request["zoom_ratio"].c_str();
                errno = 0;
                zoom = strtof(value, &end);
                if (errno || end == value || *end || !std::isfinite(zoom) ||
                    zoom < (telephoto ? 3.0f : ultrawide ? 0.6f : 1.0f) || zoom > (ultrawide ? 0.99999f : 120.0f)) return false;
                if (inspectedHybridRaw || mainSat || (telephoto && feature == 48)) {
                    value = request["zoom_ratio_target"].c_str();
                    errno = 0;
                    const float target = strtof(value, &end);
                    if (errno || end == value || *end || !std::isfinite(target) || target != zoom ||
                        (inspectedHybridRaw && zoom < 10.0f) || request["multicamera_camera_mode"] != "2") return false;
                }
                if (night && (zoom != 1.0f || request["mode_name"] != "night_mode")) return false;
            } else if (fields["previewdecision_algolist"] != "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine") return false;
        }
        std::istringstream values(fields["previewdecision_evlist"]);
        while (std::getline(values, line, ',')) {
            int32_t value;
            if (!integer(line, &value) || value < -48 || value > 48 || ev.size() == 32 ||
                (inspectedHybridRaw && value != 0 &&
                 !(feature == 64 && ev.size() == static_cast<size_t>(frames - 1) && value >= -24 && value <= 24)))
                return false;
            ev.push_back(value);
        }
        if (!integer(fields["previewdecision_master_pipeline"], &masterPipeline) ||
            masterPipeline < (front || hires ? -1 : 0) || masterPipeline > (front || hires ? -1 : 7))
            return false;
        if (fields.count("previewdecision_zoom_feature") &&
            (!integer(fields["previewdecision_zoom_feature"], &zoomFeature) || zoomFeature < -1 || zoomFeature > 255))
            return false;
        std::istringstream modes(fields["previewdecision_sensor_mode_list"]);
        while (std::getline(modes, line, ',')) {
            int32_t value;
            if (!integer(line, &value) || value < -1 || value > 255 || sensorModes.size() == 8) return false;
            sensorModes.push_back(value);
        }
        std::istringstream requested(fields["previewdecision_request_sensor_mode_list"].empty() ?
            fields["request_sensor_mode_list"] : fields["previewdecision_request_sensor_mode_list"]);
        while (std::getline(requested, line, ',')) {
            int32_t value;
            if (!integer(line, &value) || value < -1 || value > 255 || requestModes.size() == 32) return false;
            requestModes.push_back(value);
        }
        if (fields.count("previewdecision_full_qbc_out_size_type") &&
            !integer(fields["previewdecision_full_qbc_out_size_type"], &fullQbcSizeType)) return false;
        if (feature == 73) {
            // Exactly one full-resolution frame, the last (the DOL frames
            // before it stay consecutive).
            int full = 0;
            for (int i = 0; i < frames && i < int(requestModes.size()); ++i) full += requestModes[i] == 6;
            if (int(requestModes.size()) < frames || full != 1 || requestModes[frames - 1] != 6) return false;
        }
        // Inactive sensors retain modes from prior SAT zoom sessions. Preserve
        // the genuine list; the selected main sensor uses mode 3 for night DOL
        // or mode 0 for the night burst. RAW results independently verify its lens.
        return ev.size() >= static_cast<size_t>(frames) && sensorModes.size() == 8 &&
            (!night || sensorModes[0] == (nightBurst ? 0 : 3)) && (!hires || sensorModes[0] == 0);
    }
    // A hi-res shot (the app's 50 MP): stock's feature 73 plan, five
    // frames, four precollected 2-DOL ones and the last read out at full
    // resolution (8192x6144, its own stream), on the main camera's 2-DOL day
    // decisions (50, 74; a 73 stays as it is). The decision's text changes the
    // same way, keys it has only, as the worker's ApsRawCapture.hires() does:
    // APS processes the shot as 73 and the full readout is the app's.
    // False: not such a decision (the shot stays an ordinary one).
    static const std::vector<std::pair<std::string, std::string>> &hiresFields() {
        static const std::vector<std::pair<std::string, std::string>> fields = {
            {"previewdecision_feature_type", "73"}, {"previewdecision_multiframecnt", "5"},
            {"previewdecision_precollect_frame_count", "4"}, {"previewdecision_bracket_mode", "25"},
            {"request_sensor_mode_list", "3,3,3,3,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
            {"previewdecision_request_sensor_mode_list", "3,3,3,3,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
            {"algo_remapping_original_type", "73"}, {"algo_remapping_remap_type", "73"}};
        return fields;
    }
    // Bright enough for stock's Hi-Res to read the sensor out at full
    // resolution (its remosaic MFNR, ALGO_QUADCFA_MFNR, from odm's dodgemain
    // tuning: RMSC_MFNR_LUX_THRESH 240, _DRC_THRESH 4.0, _DRAK_BOOST_THRESH
    // 1.5), by the decision's own readings (algo_visualization_key/value).
    // Darker, stock's Hi-Res upscales its ordinary photo.
    bool brightForHires() {
        std::map<std::string, std::string> reading;
        std::istringstream keys(fields["algo_visualization_key"]), values(fields["algo_visualization_value"]);
        std::string key, value;
        while (std::getline(keys, key, ';') && std::getline(values, value, ';')) reading[key] = value;
        auto number = [&](const char *name, double *out) {
            const auto it = reading.find(name);
            if (it == reading.end() || it->second.empty()) return false;
            char *end = nullptr;
            errno = 0;
            *out = std::strtod(it->second.c_str(), &end);
            return !errno && end && !*end && std::isfinite(*out);
        };
        double lux, drc, darkBoost;
        return number("LuxIndex", &lux) && number("DrcGain", &drc) && number("DarkBoostGain", &darkBoost) &&
            lux < 240 && drc < 4.0 && darkBoost < 1.5;
    }
    // A photo on the main camera (the logical rear camera at 1-3x).
    bool mainCameraPhoto() {
        return mainSat && !ultrawide && !telephoto && !night && !front &&
            fields["previewdecision_physical_camera_id"] == "0";
    }
    bool toHires() {
        if (!mainCameraPhoto() || sensorModes.empty() || sensorModes[0] != 3)
            return false;
        if (feature == 73) return true;
        if (feature != 50 && feature != 74) return false;
        std::istringstream lines(source);
        std::string line, text;
        while (std::getline(lines, line)) {
            const auto tab = line.find('\t');
            for (const auto &[key, value] : hiresFields())
                if (tab != std::string::npos && line.compare(0, tab, key) == 0 && tab == key.size()) {
                    line = key + "\t" + value;
                    fields[key] = value;
                }
            text += line + "\n";
        }
        source = text;
        feature = 73; frames = 5; precollect = 4; bracket = 25;
        requestModes = {3, 3, 3, 3, 6};
        return ev.size() >= static_cast<size_t>(frames);
    }
    // Whether applyDecision() would write the same preview state.
    bool sameState(const Plan &other) const {
        return sensorModes == other.sensorModes && aisState == other.aisState && zoomFeature == other.zoomFeature &&
            masterPipeline == other.masterPipeline && feature == other.feature && bracket == other.bracket;
    }
    bool applyDecision(CameraMetadata &settings) const {
        // BaseMode.updateDolParameters and BaseParameterConverter forward the
        // genuine decision values to preview requests, before EV preparation.
        return vendor(settings, "com.oplus.sensor.mode.list", sensorModes) &&
            vendor(settings, "com.oplus.ais.state", {aisState}) &&
            // SAT only: the front camera has no master pipeline; Hi-Res's
            // camera 2 carries 0 (stock's requests, October 18).
            (front || vendor(settings, "com.oplus.aps.sat.snapshot.master.camIndex", {hires ? 0 : masterPipeline})) &&
            vendor(settings, "com.oplus.aps.feature.type", {feature}) &&
            vendor(settings, "com.oplus.BracketMode", {bracket}) &&
            // PhotoMode: the preview carries the decision's zoom feature.
            (zoomFeature == -1 || vendor(settings, "com.oplus.aps.zoom.feature", {zoomFeature}));
    }
    // userEv: the app's exposure compensation (steps), on top of each frame's
    // EV as stock's CameraRequestTag carries it (its capture EV list less the
    // compensation is the bracket's own).
    bool apply(CameraMetadata &settings, int frame, int userEv = 0) const {
        std::vector<int32_t> evs = ev;
        for (int32_t &value : evs) value += userEv;
        if (!vendor(settings, "com.oplus.MFSRCaptureEVList", evs) ||
            !vendor(settings, "com.oplus.aps.feature.type", {feature}) ||
            !vendor(settings, "com.oplus.capture.request.num", {frames}) ||
            !vendor(settings, "com.oplus.BracketMode", {bracket})) return false;
        // Camera2Impl.updateEVListValue writes totalRequestNum/burst.capture
        // in preparation only for these features (not 63, 64, 73, 74).
        static const std::set<int> preparationCount = {48, 49, 50, 61, 65, 66, 70, 75, 76, 79, 84, 87};
        if ((frame >= 0 || preparationCount.count(feature)) &&
            (!vendor(settings, "com.oplus.capture.totalRequestNum", {frames}) ||
             !vendor(settings, "com.oplus.burst.capture", {0}))) return false;
        if (frame >= 0) {
            if (frame >= frames || !vendor(settings, "com.oplus.capture.request.num.list", {frames, precollect}) ||
                !vendor(settings, "com.oplus.capture.request.idx", {frame + 1}) ||
                !set(settings, ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, {evs[frame]})) return false;
            // Stock's Hi-Res shot requests (traced October 18): the MFSR frame
            // count and the HAL's custom noise reduction
            if (hires && feature == 59 && (!vendor(settings, "com.oplus.MFSRFrameNum", {frames}) ||
                !vendorBytes(settings, "org.quic.camera.CustomNoiseReduction.CustomNoiseReduction", {102}))) return false;
        }
        return true;
    }
};
}

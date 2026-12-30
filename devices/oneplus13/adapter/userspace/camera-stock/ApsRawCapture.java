// SPDX-License-Identifier: MIT
package org.omarchy.camera;

import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import android.hardware.camera2.CameraCharacteristics;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Inspected rear common/night RAW subsets, not stock quality validation. */
final class ApsRawCapture {
    // Every decision this worker produced (shots and idle preview), by its
    // exact TSV text: a preview may only carry one of these.
    static final java.util.Set<String> issued = java.util.concurrent.ConcurrentHashMap.newKeySet();
    // A hi-res shot (the app's 50 MP): the collector turns its decision into
    // stock's feature 73 plan, its keys only (cam-aps-plan.h, toHires), and
    // marks the shot's directory (hires-shot); this is the same change.
    private static final String[][] HIRES_FIELDS = {
        {"previewdecision_feature_type", "73"}, {"previewdecision_multiframecnt", "5"},
        {"previewdecision_precollect_frame_count", "4"}, {"previewdecision_bracket_mode", "25"},
        {"request_sensor_mode_list", "3,3,3,3,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
        {"previewdecision_request_sensor_mode_list", "3,3,3,3,6,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"},
        {"algo_remapping_original_type", "73"}, {"algo_remapping_remap_type", "73"}};
    static Map<String, String> hires(Map<String, String> decision) {
        Map<String, String> changed = new LinkedHashMap<>(decision);
        for (String[] field : HIRES_FIELDS)
            if (changed.containsKey(field[0])) changed.put(field[0], field[1]);
        return changed;
    }
    static String hiresText(String text) {
        StringBuilder out = new StringBuilder();
        for (String line : text.split("\n", -1)) {
            if (out.length() > 0) out.append('\n');
            int tab = line.indexOf('\t');
            String changed = line;
            for (String[] field : HIRES_FIELDS)
                if (tab == field[0].length() && line.startsWith(field[0])) changed = field[0] + "\t" + field[1];
            out.append(changed);
        }
        return out.toString();
    }
    // The telephoto's Hybrid RAW in bright light (lux index under the
    // tuning's IZOOM_BINNING_TRIGGER_REGION, 360-390): stock plans 64, the
    // sensor zooming in itself (mode 5, zoom feature 4) with HDR fusion of a
    // darker 7th frame. Its photos had black bands until GSL was given the
    // A830's UBWC mode (aps-gsl-drm-probe.c get_info, October 19), so 64 is
    // kept. APS_HDR_FUSION_TELE=0 takes it as stock's binned plan, 63 (its
    // plan in dimmer light) as before: the sensor binning (mode 0, zoom
    // feature 0), no darker frame or fusion; the worker writes the decision
    // so and the collector keeps the preview binned and captures 63.
    static boolean binnedHybridRaw(Map<String, String> decision) {
        if (!"64".equals(decision.get("previewdecision_feature_type")) ||
                !"3".equals(decision.get("previewdecision_physical_camera_id")) ||
                !"0".equals(System.getenv("APS_HDR_FUSION_TELE")))
            return false;
        String[] modes = decision.getOrDefault("previewdecision_sensor_mode_list", "").split(",", -1);
        String[] evs = decision.getOrDefault("previewdecision_evlist", "").split(",", -1);
        if (modes.length != 8 || !"5".equals(modes[3]) || evs.length < 7)
            return false;
        modes[3] = "0";
        for (int i = 0; i < evs.length; ++i) evs[i] = "0";
        decision.put("previewdecision_feature_type", "63");
        for (String key : new String[] {"algo_remapping_original_type", "algo_remapping_remap_type"})
            if (decision.containsKey(key)) decision.put(key, "63");
        if (decision.containsKey("algo_remapping_is_hdr_fusion")) decision.put("algo_remapping_is_hdr_fusion", "0");
        decision.put("previewdecision_evlist", String.join(",", evs));
        for (String key : new String[] {"previewdecision_sensorMode", "previewdecision_sensor_mode"})
            if (decision.containsKey(key)) decision.put(key, "0");
        decision.put("previewdecision_sensor_mode_list", String.join(",", modes));
        if (decision.containsKey("previewdecision_zoom_feature")) decision.put("previewdecision_zoom_feature", "0");
        return true;
    }

    // The main lens's in-sensor zoom (feature 74, TURBO_RAW_IZOOM_2DOL_QBC:
    // sensor mode 7, the HAL's res 38, zoom feature 4), which stock plans at
    // 2-10x: the HAL's realtime pipeline turns that mode's frames grey (no
    // chroma, lifted blacks) in the viewfinder, though its photos come out
    // right (October 19, a bright lamp at 2.5-9x). Taken as 50, the same
    // two-exposure capture on the binned mode 3: a 74 decision differs from
    // a 50 one only in these fields. APS_IZOOM_MAIN=1 keeps 74.
    static boolean dolForMainIzoom(Map<String, String> decision) {
        if (!"74".equals(decision.get("previewdecision_feature_type")) || "1".equals(System.getenv("APS_IZOOM_MAIN")))
            return false;
        String[] modes = decision.getOrDefault("previewdecision_sensor_mode_list", "").split(",", -1);
        if (modes.length != 8 || !"7".equals(modes[0]))
            return false;
        modes[0] = "3";
        decision.put("previewdecision_feature_type", "50");
        for (String key : new String[] {"algo_remapping_original_type", "algo_remapping_remap_type"})
            if (decision.containsKey(key)) decision.put(key, "50");
        for (String key : new String[] {"previewdecision_sensorMode", "previewdecision_sensor_mode"})
            if (decision.containsKey(key)) decision.put(key, "3");
        decision.put("previewdecision_sensor_mode_list", String.join(",", modes));
        if (decision.containsKey("previewdecision_zoom_feature")) decision.put("previewdecision_zoom_feature", "0");
        return true;
    }

    // The decision a shot's RAW must carry: the worker's own, or its hi-res
    // variant for a shot the collector marked so.
    static Map<String, String> expectedDecision(Map<String, String> decision, Path rawDirectory) {
        return Files.exists(rawDirectory.resolve("hires-shot")) ? hires(decision) : decision;
    }
    final Map<String, String> decision = new LinkedHashMap<>();
    final String algorithms;
    final Map<String, Integer> requestTags = new LinkedHashMap<>();
    final ArrayList<ApsFrameInput> inputs = new ArrayList<>();
    final boolean dol;
    final boolean fullQbc;
    // Stock's Hi-Res (HAL camera 2, APS's aiHighPixel mode). In bright light
    // (59, ALGO_QUADCFA_MFNR) three RAW16 frames read out at full resolution
    // (8192x6144), none precollected, merged by APS's MFNR, CFR and upscale
    // nodes; in dim light Photo's five binned frames (48) on RAW16, made
    // 8192x6144 by APS's upscale.
    final boolean hiresMode, hiresPlan;
    // Full-QBC plans (feature 73): each frame's request sensor mode, by frame
    // number. Stock's ApsProcessor.addPictureMeta gives every frame its mode
    // (request_sensor_mode_list[request idx - 1]); APS finds the frame it
    // enhances by mode 6 (APSUtils::getResolutionEnhanceIdx) and without one
    // Turbo HDR reads a null full-resolution plane (October 17 crash).
    final Map<Integer, Integer> requestSensorModes = new LinkedHashMap<>();
    final boolean telephoto;
    // The ultrawide (stock at 0.6-1x): APS camera 2, public camera 3,
    // master pipeline 0, with distortion correction (aps_algo_rectify).
    final boolean ultrawide;
    // The front camera (front_main: APS and public camera 1, no SAT).
    final boolean front;
    // Per lens: APS camera, public camera, master pipeline, sensor mask.
    final String apsCamera, publicCamera, masterPipeline, sensorMask;
    final boolean sat;
    final boolean hybridRaw;
    final boolean aiHd;
    final boolean night;
    // A 50 MP shot outside bright light (the app's Hi-Res; the collector
    // marks it hires-upscale) is made at twice the size by APS itself: its
    // upscale node, as stock's Hi-Res there. Main camera photos only.
    final int outputScale;
    private Integer captureModeTag;
    final float zoom;
    final long captureTimeMs;
    final int rotation;
    // The app's exposure compensation (steps) on top of the decision's EV
    // for every frame, as stock's CameraRequestTag carries it.
    final int userEv;

    ApsRawCapture(Path directory, Path vendorTable, ArrayList<ApsFrameInput> frames,
            ArrayList<ApsFrameInput> shortFrames) throws Exception {
        Path date = directory.resolve("capture-time-ms");
        if (Files.exists(date)) {
            if (Files.size(date) > 32) throw new IllegalArgumentException("oversized capture time");
            String text = new String(Files.readAllBytes(date), java.nio.charset.StandardCharsets.US_ASCII);
            if (!text.matches("[1-9][0-9]{12}\\n")) throw new IllegalArgumentException("invalid capture time");
            captureTimeMs = Long.parseLong(text.trim());
        } else {
            captureTimeMs = 0; // Older diagnostic captures did not retain wall time.
        }
        if (Files.size(vendorTable) > 4 * 1024 * 1024) throw new IllegalArgumentException("oversized vendor table");
        for (String line : Files.readAllLines(vendorTable)) {
            String[] fields = line.split("\t", -1);
            if (fields.length != 3) throw new IllegalArgumentException("invalid provider vendor tag");
            if ("1".equals(fields[1]) && requestTags.put(fields[2], Integer.parseInt(fields[0])) != null)
                throw new IllegalArgumentException("duplicate provider vendor tag");
            if ("com.oplus.camera.mode".equals(fields[2])) {
                if (captureModeTag != null || !"0".equals(fields[1]))
                    throw new IllegalArgumentException("invalid camera mode vendor tag");
                captureModeTag = Integer.parseInt(fields[0]);
            }
        }
        Path file = directory.resolve("capture-plan.tsv");
        if (Files.size(file) > 65536) throw new IllegalArgumentException("oversized capture plan");
        for (String line : Files.readAllLines(file)) {
            String[] pair = line.split("\t", -1);
            if (pair.length != 2 || pair[0].isEmpty() || decision.put(pair[0], pair[1]) != null)
                throw new IllegalArgumentException("invalid capture plan");
        }
        // Feature 74 (TURBO_RAW_IZOOM_2DOL_QBC): the 4-frame DOL plan with the
        // main sensor zooming in itself (2x with a full-size viewfinder).
        final boolean sensorZoom = "74".equals(get("feature_type"));
        // Feature 73 (TURBO_RAW_2DOL_QBC): four DOL pairs, then one frame read
        // out at full resolution (8192x6144) with no short exposure.
        fullQbc = "73".equals(get("feature_type"));
        hiresMode = "aiHighPixel".equals(get("capture_mode"));
        hiresPlan = hiresMode && "59".equals(get("feature_type"));
        dol = "50".equals(get("feature_type")) || sensorZoom || fullQbc;
        night = "night".equals(get("capture_mode"));
        telephoto = "3".equals(get("physical_camera_id"));
        ultrawide = "2".equals(get("physical_camera_id"));
        front = "1".equals(get("physical_camera_id")) && "1".equals(get("cameraid"));
        // With or without CFR, as on the main camera.
        final String wideAlgorithms = "aps_algo_turbo_hdr,aps_algo_rectify,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale"
            .equals(get("algolist")) ? get("algolist") : "aps_algo_turbo_hdr,aps_algo_rectify,aps_algo_mask_refine,aps_algo_upscale";
        apsCamera = front ? "1" : telephoto ? "3" : ultrawide ? "2" : "0";
        publicCamera = front ? "1" : telephoto ? "4" : ultrawide ? "3" : "2";
        masterPipeline = front || hiresMode ? "-1" : telephoto ? "2" : ultrawide ? "0" : "1";
        sensorMask = front || hiresMode ? "0,0,0,0" : telephoto ? "0,0,1,0" : ultrawide ? "1,0,0,0" : "0,1,0,0";
        // 64 (HYBRIDRAW_HDR_SR_IZOOM_QUADBAYER): Hybrid RAW, the telephoto
        // zooming in itself, HDR fusion with a darker 7th frame.
        final boolean hdrFusion = "64".equals(get("feature_type"));
        hybridRaw = "63".equals(get("feature_type")) || hdrFusion;
        final boolean nightBurst = night && "48".equals(get("feature_type"));
        // The front's dim-light plan: eight frames after the request with
        // the night shutter (bracket 28), as Night's burst; else five, four
        // precollected (bracket 25).
        final boolean frontBurst = front && "48".equals(get("feature_type")) && "8".equals(get("multiframecnt"));
        // Hi-Res's in the dark alike (ALGO_TURBO_HDR_NIGHT on camera 2).
        final boolean hiresBurst = hiresMode && "48".equals(get("feature_type")) && "8".equals(get("multiframecnt"));
        // The main camera's five-frame 48 without DOL may carry CFR too
        // (ALGO_TURBO_HDR_DAYTIME_NOLINT), as its DOL plans may.
        final boolean cfrPlan = dol || (!telephoto && !ultrawide && "48".equals(get("feature_type")));
        sat = !front && !hiresMode && (night || telephoto || (ultrawide && wideAlgorithms.equals(get("algolist"))) ||
            "aps_algo_turbo_hdr,aps_algo_mask_refine,aps_algo_upscale".equals(get("algolist")) ||
            (cfrPlan && "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale".equals(get("algolist"))));
        // Night DOL: five bracketed frames, or (brighter) Photo's four at EV 0.
        final boolean nightDol4 = night && dol && "4".equals(get("multiframecnt"));
        // Hi-Res's binned plan comes in five frames, or six or seven with
        // darker ones after the precollected four (cam-aps-plan.h).
        final int hiresBinned = hiresMode && !hiresPlan && !hiresBurst ?
            ("6".equals(get("multiframecnt")) ? 6 : "7".equals(get("multiframecnt")) ? 7 : 0) : 0;
        final boolean hiresSix = hiresBinned != 0;
        int count = hiresPlan ? 3 : hiresBurst ? 8 : hiresSix ? hiresBinned : front ? (frontBurst ? 8 : 5) : hybridRaw ? 7 : nightBurst ? 8 : nightDol4 ? 4 :
                night || fullQbc ? 5 : dol ? 4 : 5,
            feature = hiresPlan ? 59 : hdrFusion ? 64 : hybridRaw ? 63 : fullQbc ? 73 : sensorZoom ? 74 : dol ? 50 : 48;
        int bracket = hiresPlan ? 0 : nightBurst || frontBurst || hiresBurst ? 28 : dol && !fullQbc && (!night || nightDol4) ? 0 : 25,
            precollect = nightBurst || frontBurst || hiresBurst || hiresPlan ? 0 : hybridRaw ? 6 : 4;
        // These decision fields are forwarded by stock for both Photo and
        // Night. Reject missing/malformed values before initializing APS.
        for (String key : new String[] {"ais_state", "supernight_scene", "mfsr_frame_count", "sensor_mode"})
            Integer.parseInt(get(key));
        String[] modes = get("sensor_mode_list").split(",", -1);
        if (modes.length != 8) throw new IllegalArgumentException("invalid sensor modes");
        int[] sensorModes = new int[8];
        for (int i = 0; i < modes.length; ++i) {
            sensorModes[i] = Integer.parseInt(modes[i]);
            if (sensorModes[i] < -1 || sensorModes[i] > 255)
                throw new IllegalArgumentException("invalid sensor mode");
        }
        final Path requestFields = directory.resolve("request-decision-fields.tsv");
        final boolean strictRequestFields = Files.exists(requestFields);
        final int[] aisState = {Integer.parseInt(get("ais_state"))};
        if (strictRequestFields) {
            String expected = "version\t1\nais_state\t" + aisState[0] + "\n";
            if (Files.size(requestFields) > 1024 || !expected.equals(new String(Files.readAllBytes(requestFields),
                    java.nio.charset.StandardCharsets.US_ASCII)))
                throw new IllegalArgumentException("capture AIS marker differs from decision");
            for (String name : new String[] {"session.metadata", "preview-request.metadata", "prepare-request.metadata"}) {
                Path path = directory.resolve(name);
                if (Files.size(path) > 4 * 1024 * 1024) throw new IllegalArgumentException("oversized request metadata");
                byte[] metadata = Files.readAllBytes(path);
                if ("session.metadata".equals(name) && Files.exists(directory.resolve("session-first"))) {
                    Path marker = directory.resolve("session-first");
                    Path initial = directory.resolve("decision-preview/request.metadata");
                    Path carried = directory.resolve("decision-preview/carried-decision.tsv");
                    // Fast shutter: the decision preview ran with the previous
                    // shot's decision applied (stock's repeating request). It
                    // must be exactly that shot's capture plan, and the preview
                    // request must carry its AIS state and sensor modes.
                    boolean carriedPreview = Files.exists(carried);
                    if (carriedPreview) checkCarriedPreview(directory, carried, initial);
                    if (Files.size(marker) != 10 || !"version=1\n".equals(new String(Files.readAllBytes(marker),
                            java.nio.charset.StandardCharsets.US_ASCII)) || Files.size(initial) > 4 * 1024 * 1024 ||
                        (!carriedPreview && !Arrays.equals(metadata, Files.readAllBytes(initial))) ||
                        Files.exists(directory.resolve("seed-capture-plan.tsv")) ||
                        !Files.isRegularFile(directory.resolve("refreshed-decision")))
                        throw new IllegalArgumentException("invalid unseeded session configuration evidence");
                    // Configuration predates the first decision. Preserve it;
                    // the subsequent preview/prepare/RAW requests must still
                    // carry the exact AIS and sensor modes chosen by APS.
                    if (captureModeTag == null) throw new IllegalArgumentException("missing capture mode tag");
                    String modeName = night ? "night_mode" : hiresMode ? "high_pixel_mode" : "photo_mode";
                    int[] expectedMode = new int[modeName.length() + 1];
                    for (int i = 0; i < modeName.length(); ++i) expectedMode[i] = modeName.charAt(i);
                    if (!Arrays.equals(expectedMode, ApsFrameInput.metadataBytes(metadata, captureModeTag)))
                        throw new IllegalArgumentException("unseeded configuration mode mismatch");
                } else if ("session.metadata".equals(name) && Files.exists(directory.resolve("seed-capture-plan.tsv"))) {
                    // A live decision updates preview/capture requests without
                    // reconfiguring the HAL. Validate the original session
                    // against its preserved bootstrap decision, not the later
                    // AIS/sensor state. Never rewrite configuration evidence.
                    Path seedPath = directory.resolve("seed-capture-plan.tsv");
                    if (Files.size(seedPath) > 65536 || !Files.isRegularFile(directory.resolve("refreshed-decision")))
                        throw new IllegalArgumentException("incomplete refreshed capture evidence");
                    Map<String, String> seed = new LinkedHashMap<>();
                    for (String line : Files.readAllLines(seedPath)) {
                        String[] pair = line.split("\t", -1);
                        if (pair.length != 2 || seed.put(pair[0], pair[1]) != null)
                            throw new IllegalArgumentException("invalid bootstrap decision");
                    }
                    for (String key : new String[] {"capture_mode", "request_format", "physical_camera_id", "master_pipeline"})
                        if (!get(key).equals(seed.get("previewdecision_" + key)))
                            throw new IllegalArgumentException("live decision changed capture graph: " + key);
                    int seedCount = Integer.parseInt(seed.get("previewdecision_multiframecnt"));
                    if (seedCount < 1 || seedCount > 8 ||
                        !Arrays.asList("48", "50", "63", "64", "74").contains(seed.get("previewdecision_feature_type")))
                        throw new IllegalArgumentException("unsupported bootstrap capture plan");
                    String[] seedModes = seed.get("previewdecision_sensor_mode_list").split(",", -1);
                    if (seedModes.length != 8) throw new IllegalArgumentException("invalid bootstrap sensor modes");
                    int[] modesAtConfigure = new int[8];
                    for (int i = 0; i < 8; ++i) {
                        modesAtConfigure[i] = Integer.parseInt(seedModes[i]);
                        if (modesAtConfigure[i] < -1 || modesAtConfigure[i] > 255)
                            throw new IllegalArgumentException("invalid bootstrap sensor mode");
                    }
                    check(metadata, "com.oplus.ais.state", new int[] {Integer.parseInt(seed.get("previewdecision_ais_state"))});
                    check(metadata, "com.oplus.sensor.mode.list", modesAtConfigure);
                } else {
                    check(metadata, "com.oplus.ais.state", aisState);
                    check(metadata, "com.oplus.sensor.mode.list", sensorModes);
                }
            }
        }
        if (sensorZoom && (night || telephoto)) throw new IllegalArgumentException("uninspected sensor-zoom plan");
        if (ultrawide && (night || hybridRaw || sensorZoom || !dol || !sat))
            throw new IllegalArgumentException("uninspected ultrawide plan");
        if (night) {
            if ((!dol && !nightBurst) || telephoto || hybridRaw || captureModeTag == null)
                throw new IllegalArgumentException("uninspected night plan");
            require("night_total_exptime", "0");
            if (nightBurst) {
                require("turboraw_scene", "3");
                require("trigger_night_se", "1");
                int duration = Integer.parseInt(get("turbo_fusion_night_total_exptime"));
                if (duration <= 0 || duration > 5000)
                    throw new IllegalArgumentException("uninspected night burst duration");
            }
            if (sensorModes[0] != (nightBurst ? 0 : 3)) throw new IllegalArgumentException("uninspected main night sensor mode");
            if (!Files.readAllLines(directory.resolve("complete")).contains("operation_mode=32793"))
                throw new IllegalArgumentException("night processing requires a genuine night capture session");
            for (String name : new String[] {"session.metadata", "prepare-request.metadata"}) {
                Path path = directory.resolve(name);
                if (Files.size(path) > 4 * 1024 * 1024) throw new IllegalArgumentException("oversized night metadata");
                checkNightMode(Files.readAllBytes(path));
            }
        }
        if (hybridRaw && !telephoto) throw new IllegalArgumentException("only inspected telephoto Hybrid RAW is supported");
        require("multiframecnt", Integer.toString(count)); require("precollect_frame_count", Integer.toString(precollect));
        require("feature_type", Integer.toString(feature)); require("bracket_mode", Integer.toString(bracket));
        if ((fullQbc && (night || telephoto || ultrawide)) || shortFrames.size() != (dol ? count - (fullQbc ? 1 : 0) : 0))
            throw new IllegalArgumentException("Turbo HDR feature 50 requires matched DOL exposure capture and replay");
        require("scene_mode", hiresPlan ? "32" : hybridRaw ? "39" : "34");
        require("cameraid", front ? "1" : "0"); require("physical_camera_id", apsCamera);
        require("capture_mode", night ? "night" : hiresMode ? "aiHighPixel" : "common");
        require("request_format", night || hiresMode ? "32" : "37");
        if (hiresMode) require("master_pipeline", masterPipeline);
        if (hiresPlan) require("mfsr_frame_count", "3");
        require("request_mixed_format", "false"); require("meta_index", nightBurst || frontBurst || hiresBurst ? "7" : "1");
        if (hiresBurst) {
            require("turboraw_scene", "3");
            int duration = Integer.parseInt(get("turbo_fusion_night_total_exptime"));
            if (duration <= 0 || duration > 5000) throw new IllegalArgumentException("uninspected Hi-Res burst duration");
        }
        if (frontBurst) {
            require("turboraw_scene", "3");
            require("trigger_night_se", "1");
            int duration = Integer.parseInt(get("turbo_fusion_night_total_exptime"));
            if (duration <= 0 || duration > 5000) throw new IllegalArgumentException("uninspected front burst duration");
        }
        // The front's genuine list (the collector checked its nodes).
        require("algolist", hiresPlan ? "aps_algo_mfnr,aps_algo_cfr,aps_algo_upscale" :
            hiresMode && "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale".equals(get("algolist")) ?
            "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale" :
            hiresMode ? "aps_algo_turbo_hdr,aps_algo_mask_refine,aps_algo_upscale" : front ? get("algolist") : ultrawide ? wideAlgorithms :
            sat && cfrPlan && !telephoto && "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale".equals(get("algolist")) ?
            "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale" :
            // Hybrid RAW with or without CFR, as the collector checked
            hybridRaw && "aps_algo_hybridraw,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale".equals(get("algolist")) ?
            "aps_algo_hybridraw,aps_algo_cfr,aps_algo_mask_refine,aps_algo_upscale" :
            hybridRaw ? "aps_algo_hybridraw,aps_algo_mask_refine,aps_algo_upscale" :
            sat ? "aps_algo_turbo_hdr,aps_algo_mask_refine,aps_algo_upscale" :
            "aps_algo_turbo_hdr,aps_algo_cfr,aps_algo_mask_refine");
        algorithms = get("algolist");
        // Night's four-frame plan is Photo's: all four precollected. The
        // front's five-frame plan can end the same way: its fifth frame the
        // preparation's exposure, that request's preview an ERROR buffer
        // (October 18: every front shot so).
        // Hi-Res's dim-light plan alike (Photo's five frames, on camera 2).
        final boolean frontPrepared = (front && !frontBurst) || (hiresMode && !hiresPlan && !hiresBurst);
        final boolean preparedRaw = !nightBurst && !nightDol4 && (night || hybridRaw || (sat && !dol) ||
            (frontPrepared && Files.readAllLines(directory.resolve("complete")).contains("precollect_observed=" + count)));
        float decisionZoom = 1.0f;
        float[] satFocalLengths = null;
        if (sat) {
            // All frames may also be captured after the request (no
            // zero-shutter-lag frames from the HAL): the ultrawide, feature
            // 73 (the sensor switches to its full readout) and 74 right after
            // a live zoom change (the in-sensor zoom switch) did so. The same
            // plan, just later frames.
            final List<String> manifest = Files.readAllLines(directory.resolve("complete"));
            // Feature 73 also came back fully from before the request
            // (October 17: all five, the full-resolution frame stamped like
            // an earlier preview frame). The telephoto's Hybrid RAW in a
            // session across all zooms right after a zoom onto it: the older
            // frames ran at the old zoom, so all seven come after.
            if (!manifest.contains("precollect_observed=" + (preparedRaw ? count : precollect)) &&
                !((!preparedRaw || (hybridRaw && telephoto)) && manifest.contains("precollect_observed=0")) &&
                !(fullQbc && manifest.contains("precollect_observed=" + count)))
                throw new IllegalArgumentException("SAT processing requires the inspected precollected capture");
            require("master_pipeline", masterPipeline);
            if (!telephoto) require("sensormask", sensorMask);
            Path request = directory.resolve("capture-decision-request.tsv");
            if (Files.size(request) > 65536) throw new IllegalArgumentException("oversized decision request");
            Map<String, String> context = new LinkedHashMap<>();
            for (String line : Files.readAllLines(request)) {
                String[] pair = line.split("\t", -1);
                if (pair.length != 2 || pair[0].isEmpty() || context.put(pair[0], pair[1]) != null)
                    throw new IllegalArgumentException("invalid decision request");
            }
            if (!"0".equals(context.get("camera_id")) || !(night ? "night" : "common").equals(context.get("capture_mode")) ||
                !"rear_sat".equals(context.get("camera_type")) || !"1".equals(context.get("sat_open")) ||
                !"1".equals(context.get("upscale_open"))) throw new IllegalArgumentException("unsupported SAT context");
            decisionZoom = Float.parseFloat(context.get("zoom_ratio"));
            if (night && (decisionZoom != 1.0f || !"night_mode".equals(context.get("mode_name"))))
                throw new IllegalArgumentException("uninspected night zoom context");
            if (Float.isNaN(decisionZoom) || Float.isInfinite(decisionZoom) ||
                decisionZoom < (telephoto ? 3 : ultrawide ? 0.6f : 1) || decisionZoom > (ultrawide ? 0.99999f : 120))
                throw new IllegalArgumentException("unsupported SAT zoom");
            if ((preparedRaw || !telephoto) && ((hybridRaw && decisionZoom < 10) || !"2".equals(context.get("multicamera_camera_mode")) ||
                    !Float.valueOf(decisionZoom).equals(Float.valueOf(context.get("zoom_ratio_target")))))
                throw new IllegalArgumentException("RAW capture requires the saved SAT zoom target");
            CameraCharacteristics selectedLens = ApsSdkProbe.readMetadata(directory.resolve("static-physical-" + publicCamera + ".metadata"));
            satFocalLengths = selectedLens.get(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS);
            if (satFocalLengths == null || satFocalLengths.length == 0)
                throw new IllegalArgumentException("missing selected lens characteristics");
        }
        zoom = decisionZoom;
        int[] focusRegion = null;
        float lockedFocus = 0;
        Path focusFile = directory.resolve("focus-request.tsv");
        if (Files.exists(focusFile)) {
            if (!sat || telephoto || zoom != 1 || Files.size(focusFile) > 1024)
                throw new IllegalArgumentException("unsupported focus request");
            Map<String, String> focus = new LinkedHashMap<>();
            for (String line : Files.readAllLines(focusFile)) {
                String[] pair = line.split("\t", -1);
                if (pair.length != 2 || focus.put(pair[0], pair[1]) != null)
                    throw new IllegalArgumentException("invalid focus request");
            }
            if (!focus.keySet().equals(new java.util.HashSet<>(Arrays.asList("x", "y", "region"))))
                throw new IllegalArgumentException("invalid focus fields");
            float x = Float.parseFloat(focus.get("x")), y = Float.parseFloat(focus.get("y"));
            if (!Float.isFinite(x) || !Float.isFinite(y) || x < 0 || x > 1 || y < 0 || y > 1)
                throw new IllegalArgumentException("invalid focus coordinates");
            android.graphics.Rect active = ApsSdkProbe.readMetadata(directory.resolve("static.metadata"))
                .get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE);
            if (active == null || active.left < 0 || active.top < 0 || active.width() <= 0 || active.height() <= 0)
                throw new IllegalArgumentException("invalid focus active array");
            int half = Math.max(active.width(), active.height()) / 16;
            int cx = active.left + (int)(x * active.width()), cy = active.top + (int)(y * active.height());
            focusRegion = new int[] {Math.max(active.left, cx - half), Math.max(active.top, cy - half),
                Math.min(active.right - 1, cx + half), Math.min(active.bottom - 1, cy + half), 1000};
            String[] regionText = focus.get("region").split(",", -1);
            if (regionText.length != 5) throw new IllegalArgumentException("invalid focus region");
            for (int i = 0; i < 5; ++i)
                if (Integer.parseInt(regionText[i]) != focusRegion[i])
                    throw new IllegalArgumentException("focus region differs from requested point");
            CaptureRequest focusRequest = ApsFrameInput.readRequest(directory.resolve("preview-request.metadata"), "0");
            CaptureResult focusResult = ApsFrameInput.readResult(directory.resolve("focus-result.metadata"), "0",
                focusRequest, frames.get(0).number - 2);
            Float distance = focusResult.get(CaptureResult.LENS_FOCUS_DISTANCE);
            if (distance == null || !Float.isFinite(distance) || distance < 0)
                throw new IllegalArgumentException("invalid locked focus distance");
            lockedFocus = distance;
            checkFocus(focusRequest, focusResult, focusRegion, lockedFocus);
        }
        boolean automaticFocusLock = Files.exists(directory.resolve("automatic-focus-lock"));
        if (automaticFocusLock) {
            Path marker = directory.resolve("automatic-focus-lock");
            String expected = "version=1\naf_mode=4\n";
            // The main sensor's band, 1-3x (live zoom stays in it), or any lens
            // in a session across all zooms.
            if (focusRegion != null || (!sat && !hiresMode) || (!anyLens() && (telephoto || zoom < 1 || zoom >= 3)) ||
                Files.size(marker) != expected.length() ||
                !expected.equals(new String(Files.readAllBytes(marker), java.nio.charset.StandardCharsets.US_ASCII)))
                throw new IllegalArgumentException("invalid automatic capture focus lock");
            CaptureRequest focusRequest = ApsFrameInput.readRequest(directory.resolve("preview-request.metadata"), "0");
            CaptureResult focusResult = ApsFrameInput.readResult(directory.resolve("focus-result.metadata"), "0",
                focusRequest, frames.get(0).number - 2);
            Float distance = focusResult.get(CaptureResult.LENS_FOCUS_DISTANCE);
            if (distance == null || !Float.isFinite(distance) || distance < 0)
                throw new IllegalArgumentException("invalid automatic focus distance");
            lockedFocus = distance;
            checkAutomaticFocus(focusRequest, focusResult, lockedFocus);
        }
        // A session across all zooms (APS_ANY_LENS) allows AI-HD and takes it
        // for the shots stock gives it: the telephoto's Hybrid RAW from 60x.
        aiHd = "1".equals(System.getenv("APS_AIHD_SDSR")) && (!anyLens() ||
            (telephoto && hybridRaw && "63".equals(get("feature_type")) && zoom >= 60));
        if (aiHd && (!telephoto || zoom < 60))
            throw new IllegalArgumentException("AI-HD diagnostic requires the validated telephoto plan at zoom 60..120");
        Path upscale = directory.resolve("hires-upscale");
        if (Files.exists(upscale)) {
            if (Files.size(upscale) != 10 || !"version=1\n".equals(new String(Files.readAllBytes(upscale),
                    java.nio.charset.StandardCharsets.US_ASCII)) ||
                    night || front || telephoto || ultrawide || aiHd || fullQbc || hybridRaw)
                throw new IllegalArgumentException("hi-res upscale outside a main camera photo");
            outputScale = 2;
        } else {
            // Hi-Res's dim-light plan: stock's Hi-Res picture size
            // (com.oplus.high.picturesize, 8192x6144) in every light
            outputScale = hiresMode && !hiresPlan ? 2 : 1;
        }
        String[] evText = get("evlist").split(",", -1);
        if (frames.size() != count || evText.length < frames.size() || evText.length > 32)
            throw new IllegalArgumentException("unsupported RAW frame count or EV list");
        int[] ev = new int[evText.length];
        Integer requestedRotation = frames.get(0).request.get(CaptureRequest.JPEG_ORIENTATION);
        if (requestedRotation == null || requestedRotation < 0 || requestedRotation > 270 || requestedRotation % 90 != 0 ||
            (requestedRotation != 0 && !"1".equals(System.getenv("APS_JPEG_OUTPUT"))))
            throw new IllegalArgumentException("RAW rotation requires inspected JPEG output and a standard requested angle");
        rotation = requestedRotation;
        for (int i = 0; i < ev.length; ++i) {
            ev[i] = Integer.parseInt(evText[i]);
            if (ev[i] < -48 || ev[i] > 48 ||
                (hybridRaw && ev[i] != 0 && !(hdrFusion && i == count - 1 && ev[i] >= -24 && ev[i] <= 24)))
                throw new IllegalArgumentException("invalid RAW EV");
        }
        Integer firstEv = frames.get(0).request.get(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION);
        if (firstEv == null || firstEv - ev[0] < -24 || firstEv - ev[0] > 24)
            throw new IllegalArgumentException("invalid exposure compensation");
        userEv = firstEv - ev[0];
        int[] requestedEv = new int[ev.length];
        for (int i = 0; i < ev.length; ++i) requestedEv[i] = ev[i] + userEv;
        if (preparedRaw) {
            require("sensormask", sensorMask);
            CaptureRequest prepareRequest = ApsFrameInput.readRequest(directory.resolve("prepare-request.metadata"), "0");
            CaptureResult prepared = ApsFrameInput.readResult(directory.resolve("prepare-result.metadata"), "0",
                prepareRequest, frames.get(0).number - 1);
            Long preparedTime = prepared.get(CaptureResult.SENSOR_TIMESTAMP);
            // Hi-Res's seven-frame plan: the preparation's exposure is the
            // fifth (EV -30), the two fused frames after it (ApsFrameInput).
            final int preparedIndex = hiresBinned == 7 ? 4 : frames.size() - 1;
            ApsFrameInput last = frames.get(preparedIndex);
            if (preparedTime == null || preparedTime != last.timestamp ||
                !java.util.Objects.equals(prepared.get(CaptureResult.SENSOR_EXPOSURE_TIME), last.result.get(CaptureResult.SENSOR_EXPOSURE_TIME)) ||
                !java.util.Objects.equals(prepared.get(CaptureResult.SENSOR_SENSITIVITY), last.result.get(CaptureResult.SENSOR_SENSITIVITY)))
                throw new IllegalArgumentException("prepared RAW final exposure does not match preparation result");
            for (int i = 0; i < count; ++i)
                if (i != preparedIndex && frames.get(i).timestamp >= preparedTime)
                    throw new IllegalArgumentException("RAW precollected exposures must precede preparation");
            System.out.println("Stock RAW sequence: " + (count - 1) + " exposures before preparation plus the matching preparation exposure; " +
                "all " + count + " preceded client submission; preparation preview pixels excluded");
        }
        if (nightBurst) {
            CaptureRequest prepareRequest = ApsFrameInput.readRequest(directory.resolve("prepare-request.metadata"), "0");
            CaptureResult prepared = ApsFrameInput.readResult(directory.resolve("prepare-result.metadata"), "0",
                prepareRequest, frames.get(0).number - 1);
            Long preparedTime = prepared.get(CaptureResult.SENSOR_TIMESTAMP);
            if (preparedTime == null || frames.get(0).timestamp <= preparedTime)
                throw new IllegalArgumentException("night burst must follow preparation");
            System.out.println("Stock night RAW sequence: eight new exposures after preparation and client submission");
        }
        for (int i = 0; i < frames.size(); ++i) {
            ApsFrameInput frame = frames.get(i);
            if (focusRegion != null) checkFocus(frame.request, frame.result, focusRegion, lockedFocus);
            if (automaticFocusLock) checkAutomaticFocus(frame.request, frame.result, lockedFocus);
            // Feature 73: a settled shot's preparation is the full-resolution
            // readout (its exposure the last frame), with no preview buffer.
            // Hi-Res's plans after the request (59, the burst) take no frame
            // from the preparation: its preview's rejection does not matter.
            // Nor in its six- or seven-frame binned plan: the HAL's Hi-Res requests
            // leave the preview out (stock's own shot requests name only the
            // RAW streams), the preparation's RAW is whole.
            if (frame.preparationBufferRejected && !preparedRaw && !fullQbc && !(hiresMode && (precollect == 0 || hiresSix)))
                throw new IllegalArgumentException("uninspected preparation buffer rejection");
            if (frame.exposureType != 0 || frame.captureStreams != (dol ? 2 : 1))
                throw new IllegalArgumentException("invalid primary RAW exposure role");
            final boolean fullFrame = (fullQbc && i == frames.size() - 1) || hiresPlan;
            if (fullQbc) {
                String[] requestModes = decision.getOrDefault("request_sensor_mode_list", "").split(",", -1);
                if (requestModes.length <= i || !requestModes[i].equals(fullFrame ? "6" : "3"))
                    throw new IllegalArgumentException("full-QBC request sensor modes do not match the capture plan");
                requestSensorModes.put(frame.number, Integer.parseInt(requestModes[i]));
            }
            if ((frame.format != 32 && frame.format != 37) || frame.format != frames.get(0).format ||
                    frame.width != (fullFrame ? 8192 : front ? 3280 : 4096) || frame.height != (fullFrame ? 6144 : front ? 2464 : 3072) ||
                    !Integer.valueOf(rotation).equals(frame.request.get(CaptureRequest.JPEG_ORIENTATION)) ||
                    !Integer.valueOf(rotation).equals(frame.result.get(CaptureResult.JPEG_ORIENTATION)))
                throw new IllegalArgumentException("unsupported RAW diagnostic geometry/orientation");
            // ART's vendor-name/type lookup requires cameraserver. Validate
            // the same saved request through libcamera_metadata's typed entries.
            Path requestFile = directory.resolve("frame-" + frame.number + ".request.metadata");
            if (Files.size(requestFile) > 4 * 1024 * 1024) throw new IllegalArgumentException("oversized request");
            byte[] metadata = Files.readAllBytes(requestFile);
            if (strictRequestFields) {
                check(metadata, "com.oplus.ais.state", aisState);
                check(metadata, "com.oplus.sensor.mode.list", sensorModes);
            }
            if (night) {
                checkNightMode(metadata);
                check(metadata, "com.oplus.sensor.mode.list", sensorModes);
            }
            check(metadata, "com.oplus.MFSRCaptureEVList", requestedEv);
            check(metadata, "com.oplus.aps.feature.type", new int[] {feature});
            check(metadata, "com.oplus.BracketMode", new int[] {bracket});
            check(metadata, "com.oplus.capture.request.num.list", new int[] {count, precollect});
            check(metadata, "com.oplus.capture.totalRequestNum", new int[] {count});
            check(metadata, "com.oplus.capture.request.num", new int[] {count});
            check(metadata, "com.oplus.burst.capture", new int[] {0});
            check(metadata, "com.oplus.capture.request.idx", new int[] {i + 1});
            if (!Integer.valueOf(requestedEv[i]).equals(frame.request.get(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION)))
                throw new IllegalArgumentException("RAW request index or EV mismatch");
            Float zoom = frame.result.get(CaptureResult.CONTROL_ZOOM_RATIO);
            if (zoom == null || zoom.isNaN() || zoom.isInfinite() || zoom <= 0)
                throw new IllegalArgumentException("invalid measured zoom ratio");
            if (sat) {
                Float requestedZoom = frame.request.get(CaptureRequest.CONTROL_ZOOM_RATIO);
                Float focal = frame.result.get(CaptureResult.LENS_FOCAL_LENGTH);
                boolean lensMatches = false;
                if (focal != null && !focal.isNaN() && !focal.isInfinite())
                    for (float value : satFocalLengths)
                        if (value > 0 && !Float.isInfinite(value) && Math.abs(focal - value) <= 0.001f * value)
                            lensMatches = true;
                if (!publicCamera.equals(frame.result.get(CaptureResult.LOGICAL_MULTI_CAMERA_ACTIVE_PHYSICAL_ID)) || !lensMatches ||
                    requestedZoom == null || !requestedZoom.equals(decisionZoom) || Math.abs(zoom - decisionZoom) > 0.001f * decisionZoom)
                    throw new IllegalArgumentException("SAT result/request/lens does not match decision context");
                check(metadata, "com.oplus.aps.sat.snapshot.master.camIndex", new int[] {Integer.parseInt(masterPipeline)});
            }
            inputs.add(frame);
            if (dol && !fullFrame) {
                ApsFrameInput shortFrame = shortFrames.get(i);
                if (frame.format != (night ? 32 : 37) || shortFrame.format != frame.format || shortFrame.width != frame.width ||
                        shortFrame.height != frame.height || shortFrame.number != frame.number ||
                        shortFrame.timestamp != frame.timestamp || shortFrame.captureStreams != 2 || shortFrame.exposureType != 2)
                    throw new IllegalArgumentException("DOL exposure pair mismatch");
                // Both buffers came from one HAL request/result. Preserve that
                // result instead of fabricating a separate exposure timestamp.
                for (String suffix : new String[] {".request.metadata", ".metadata"}) {
                    Path paired = directory.resolve("dol/frame-" + frame.number + suffix);
                    if (Files.size(paired) > 4 * 1024 * 1024 || !Arrays.equals(Files.readAllBytes(paired),
                            Files.readAllBytes(directory.resolve("frame-" + frame.number + suffix))))
                        throw new IllegalArgumentException("DOL exposure metadata differs from paired request");
                }
                inputs.add(shortFrame);
            }
        }
        System.out.println(strictRequestFields ? "Stock AIS and sensor-mode requests match the capture decision" :
            "Legacy RAW replay: capture predates AIS request verification");
    }

    private static void checkAutomaticFocus(CaptureRequest request, CaptureResult result, float distance) {
        Float measured = result.get(CaptureResult.LENS_FOCUS_DISTANCE);
        Integer state = result.get(CaptureResult.CONTROL_AF_STATE);
        // Fast shutter locks CAF on the shutter's first request, so precollected
        // RAW from just before it reports CAF focused (not yet locked) at the
        // same lens position, as stock's zero-shutter-lag frames do.
        boolean focused = Integer.valueOf(CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED).equals(state) ||
            Integer.valueOf(CaptureResult.CONTROL_AF_STATE_PASSIVE_FOCUSED).equals(state) ||
            // Just after a lens switch CAF may report a scan with the lens
            // still where it locks: the frame is as sharp as the locked ones.
            (Integer.valueOf(CaptureResult.CONTROL_AF_STATE_PASSIVE_SCAN).equals(state) &&
             measured != null && Math.abs(measured - distance) <= 0.0001f);
        // A locked lens may still report a hair of drift: the telephoto at
        // 30x moved 0.0100 dioptres (1.70 m to 1.72 m) while FOCUSED_LOCKED.
        // Far less than its depth of field; hunting moves much more.
        if (!Integer.valueOf(CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_PICTURE).equals(request.get(CaptureRequest.CONTROL_AF_MODE)) ||
            !Integer.valueOf(CaptureResult.CONTROL_AF_MODE_CONTINUOUS_PICTURE).equals(result.get(CaptureResult.CONTROL_AF_MODE)) ||
            !Integer.valueOf(CaptureRequest.CONTROL_AF_TRIGGER_IDLE).equals(request.get(CaptureRequest.CONTROL_AF_TRIGGER)))
            throw new IllegalArgumentException("automatic capture focus was not requested locked: state=" + state +
                " distance=" + measured + " locked=" + distance);
        // The lens itself moving is the scene's, not the request's: a Night
        // burst at a lamp had CAF report a scan with the lens 0.008 dioptres
        // off (October 19), and failing threw the photo away (the app's
        // basic fallback then took another subject seconds later). A frame a
        // little out of focus is kept, with a note.
        if (!focused || measured == null || !Float.isFinite(measured) || Math.abs(measured - distance) > 0.02f)
            System.out.println("automatic capture focus moved (frame kept): state=" + state +
                " distance=" + measured + " locked=" + distance);
    }

    private static void checkFocus(CaptureRequest request, CaptureResult result, int[] expected, float distance) {
        if (!Integer.valueOf(CaptureRequest.CONTROL_AF_MODE_AUTO).equals(request.get(CaptureRequest.CONTROL_AF_MODE)) ||
            !Integer.valueOf(CaptureRequest.CONTROL_AF_TRIGGER_IDLE).equals(request.get(CaptureRequest.CONTROL_AF_TRIGGER)) ||
            !Integer.valueOf(CaptureResult.CONTROL_AF_STATE_FOCUSED_LOCKED).equals(result.get(CaptureResult.CONTROL_AF_STATE)))
            throw new IllegalArgumentException("requested autofocus was not locked throughout capture");
        Float actual = result.get(CaptureResult.LENS_FOCUS_DISTANCE);
        if (actual == null || !Float.isFinite(actual) || Math.abs(actual - distance) > 0.01f)
            System.out.println("tapped focus moved during capture (frame kept): distance=" + actual + " locked=" + distance);
        for (android.hardware.camera2.params.MeteringRectangle[] regions : Arrays.asList(
                request.get(CaptureRequest.CONTROL_AF_REGIONS), request.get(CaptureRequest.CONTROL_AE_REGIONS))) {
            if (regions == null || regions.length != 1)
                throw new IllegalArgumentException("missing requested metering region");
            android.graphics.Rect rect = regions[0].getRect();
            if (!Arrays.equals(expected, new int[] {rect.left, rect.top, rect.right, rect.bottom, regions[0].getMeteringWeight()}))
                throw new IllegalArgumentException("capture lost requested metering region");
        }
    }

    private void checkNightMode(byte[] metadata) throws Exception {
        int[] expected = {110, 105, 103, 104, 116, 95, 109, 111, 100, 101, 0};
        if (captureModeTag == null || !Arrays.equals(expected, ApsFrameInput.metadataBytes(metadata, captureModeTag)))
            throw new IllegalArgumentException("RAW metadata does not identify night mode");
    }

    // The decision the preview carried must be one this worker issued (the
    // previous shot's, or an idle preview decision since).
    private void checkCarriedPreview(Path directory, Path carried, Path request) throws Exception {
        if (Files.size(carried) > 65536 || Files.size(request) > 4 * 1024 * 1024 ||
            !issued.contains(new String(Files.readAllBytes(carried), java.nio.charset.StandardCharsets.UTF_8)))
            throw new IllegalArgumentException("carried decision was never issued by this worker");
        Map<String, String> fields = new LinkedHashMap<>();
        for (String line : Files.readAllLines(carried)) {
            String[] pair = line.split("\t", -1);
            if (pair.length != 2 || fields.put(pair[0], pair[1]) != null)
                throw new IllegalArgumentException("invalid carried decision");
        }
        String[] modes = fields.getOrDefault("previewdecision_sensor_mode_list", "").split(",", -1);
        if (modes.length != 8) throw new IllegalArgumentException("invalid carried sensor modes");
        int[] sensorModes = new int[8];
        for (int i = 0; i < 8; ++i) sensorModes[i] = Integer.parseInt(modes[i]);
        byte[] metadata = Files.readAllBytes(request);
        check(metadata, "com.oplus.ais.state", new int[] {Integer.parseInt(fields.get("previewdecision_ais_state"))});
        check(metadata, "com.oplus.sensor.mode.list", sensorModes);
    }

    private void check(byte[] metadata, String key, int[] expected) throws Exception {
        Integer tag = requestTags.get(key);
        if (tag == null) throw new IllegalArgumentException("missing INT32 vendor tag " + key);
        if (!Arrays.equals(expected, ApsFrameInput.metadataInts(metadata, tag)))
            throw new IllegalArgumentException("RAW request does not match saved decision: " + key);
    }

    String get(String key) {
        String value = decision.get("previewdecision_" + key);
        if (value == null || value.isEmpty()) throw new IllegalArgumentException("missing decision " + key);
        return value;
    }

    private void require(String key, String expected) {
        if (!expected.equals(get(key))) throw new IllegalArgumentException("unsupported decision " + key);
    }

    Map<String, String> parameters(ApsFrameInput first, long available, long total) {
        Map<String, String> p = new LinkedHashMap<>();
        if (captureTimeMs != 0) p.put("picture_date_time", Long.toString(captureTimeMs));
        String[] fields = {
            "aps_module", "2", "capture_mode", night ? "night" : hiresMode ? "aiHighPixel" : "common", "camera_id", front ? "1" : "0",
            "logic_camera_id", front ? "1" : hiresMode ? "2" : "0",
            "capture_algo_list", processingAlgorithms(), "identity", Long.toString(first.timestamp),
            "time_stamp", Long.toString(first.timestamp), "frameNumber", Integer.toString(first.number),
            "captureStreamNumber", dol ? "2" : "1", "capture_frame_count", get("multiframecnt"),
            "capture_request_num", get("multiframecnt"), "meta_index", get("meta_index"),
            "capture_scene", get("scene_mode"), "capture_feature_type", get("feature_type"),
            "decision_feature_type", get("feature_type"), "decision_bracket_mode", get("bracket_mode"),
            "turbo_raw_sence", get("turboraw_scene"), "input_ev_list:", "[" + get("evlist") + "]",
            "burst_shot", "false", "need_aps_process", "true", "is_reprocess_frame", "false",
            "raw_sync_process_flag", "false", "image_role", apsCamera, "physical_id", apsCamera, "hdr_type", "0",
            // Exact device config is online-BPC version 3. FlowUtil selects
            // offline BPC for RAW10 2DOL with Turbo HDR as the first algorithm.
            "process_aidl_bpc", dol && !night ? "1" : "0",
            "prefer_add_frame_type", "0", "image_format", Integer.toString(first.format), "output_format", "35",
            "orientation", Integer.toString(rotation),
            // The front's rotate/mirror node rotates; Omarchy Camera keeps
            // selfies unmirrored, as its basic photos.
            "mirror_open", front && algorithms.contains("aps_algo_rotate_mirror") ? "1" : "0", "mirror_enable", "0",
            "output_width", Integer.toString(first.width * outputScale), "output_height", Integer.toString(first.height * outputScale),
            "zoom_ratio", String.valueOf(first.result.get(CaptureResult.CONTROL_ZOOM_RATIO)),
            "avai_memory", Long.toString(available), "total_memory", Long.toString(total)
        };
        for (int i = 0; i < fields.length; i += 2) p.put(fields[i], fields[i + 1]);
        // ApsProcessor's exposure_composition_from_app: the app's compensation
        p.put("exposure_composition_from_app", Integer.toString(userEv));

        // ApsProcessor.createMetaItemInfo forwards these for every still mode.
        p.put("previewdecision_sensor_mode", get("sensor_mode"));
        p.put("previewdecision_sensor_mode_list", "[" + get("sensor_mode_list") + "]");
        // Omitting AIS=7 on the five-frame night-DOL plan selects the wrong
        // processing mode/reference and amplifies shadow noise. Preserve the
        // genuine decision for Photo/AI zoom too, without a fixed substitute.
        p.put("ais_state", get("ais_state"));
        p.put("super_night_scene", get("supernight_scene"));
        p.put("capture_mfnr_num", get("mfsr_frame_count"));
        if (sat) {
            // QComPlatformDiff maps SAT pipelines 1/2 to APS roles 0/3.
            // Framework physical IDs are independently 2/4.
            p.put("capture_master_pipeline", masterPipeline);
            p.put("camera_type", "rear_sat");
            p.put("sat_open", "1");
            p.put("upscale_open", "1");
        }
        if (front) {
            // ApsProcessor.fillMeta for front_main (AlgoSwitchConfig: this
            // camera's list); beauty stays off, as in our decisions.
            p.put("camera_type", "front_main");
            p.put("sat_open", "0");
            p.put("mode_name", "photo_mode");
            p.put("upscale_open", algorithms.contains("aps_algo_upscale") ? "1" : "0");
            p.put("face_restore_enable", algorithms.contains("aps_algo_face_restore") ? "1" : "0");
            p.put("facebase_retouch_enable", algorithms.contains("aps_algo_facebase_retouch") ? "1" : "0");
            p.put("support_faceinfo", algorithms.contains("aps_algo_face_info") ? "1" : "0");
            p.put("face_beauty_enable", "0");
            p.put("is_from_main_menu_app", "true");
        }
        if (hiresMode) {
            // ApsProcessor.fillMeta for HighPixelMode on rear_main (HAL camera 2)
            p.put("camera_type", "rear_main");
            p.put("sat_open", "0");
            p.put("mode_name", "high_pixel_mode");
            p.put("upscale_open", "1");
            p.put("is_from_main_menu_app", "true");
        }
        if (aiHd) p.put("aiHd_sdsr_enable", "1");
        // ApsProcessor sends the decision's full-resolution size type, 0 when
        // the decision has none (CameraRequestTag's default).
        String fullSize = decision.get("previewdecision_full_qbc_out_size_type");
        if (fullQbc) p.put("full_qbc_out_size_type", fullSize != null && !fullSize.isEmpty() ? fullSize : "0");
        // No stride/scanline override: APS reads the real vendor HardwareBuffer.
        // Telephoto upscale/crop object parity remains diagnostic work; selecting
        // the stock upscale node does not prove that it performed any scaling.
        return p;
    }

    // The algorithms APS runs: the decision's, without the mask refinement
    // for a 50 MP shot. It sizes its mask from the output (a quarter of it)
    // into a buffer sized from the input, and overran it on such shots (a
    // crash in its face pass's scaler, every other shot or so).
    String processingAlgorithms() {
        return outputScale > 1 ? algorithms.replace(",aps_algo_mask_refine", "") : algorithms;
    }

    // The front's rotate/mirror node turns the pixels themselves (the rear
    // leaves orientation to the JPEG): APS returns them upright.
    boolean rotatesPixels() {
        return front && algorithms.contains("aps_algo_rotate_mirror") && (rotation == 90 || rotation == 270);
    }

    // Per-frame parameters beyond the common ones, as stock's addPictureMeta
    // sets them for the full-QBC plans: the request's sensor mode, one capture
    // stream for the full-resolution frame (no DOL pair) and the merge count
    // (every DOL pair's two images and the full frame).
    Map<String, String> frameParameters(ApsFrameInput frame) {
        Map<String, String> p = new LinkedHashMap<>();
        Integer mode = requestSensorModes.get(frame.number);
        if (mode != null) {
            p.put("request_sensor_mode", Integer.toString(mode));
            p.put("captureStreamNumber", mode == 6 ? "1" : "2");
            p.put("mergeNumber", Integer.toString(requestSensorModes.size() * 2 - 1));
        }
        return p;
    }

    // One rear session across all zooms (stock's sat_photo_case): each
    // shot's decision picks its lens.
    static boolean anyLens() {
        return "1".equals(System.getenv("APS_ANY_LENS"));
    }

    static byte[] aiHdScalar(float value) {
        // Verified by executing stock y6.a$a/y6.a$b and lu.a$c.d(float):
        // 63 bytes, LE float 1 at offset 0, scalar at offset 4, zero padding.
        return java.nio.ByteBuffer.allocate(63).order(java.nio.ByteOrder.LITTLE_ENDIAN)
            .putFloat(1.0f).putFloat(value).array();
    }

    static String[] pairs(Map<String, String> values) {
        ArrayList<String> result = new ArrayList<>();
        for (Map.Entry<String, String> entry : values.entrySet()) {
            result.add(entry.getKey()); result.add(entry.getValue());
        }
        return result.toArray(new String[0]);
    }
}

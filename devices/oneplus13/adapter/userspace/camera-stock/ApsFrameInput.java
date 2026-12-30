// SPDX-License-Identifier: MIT
package org.omarchy.camera;

import android.hardware.HardwareBuffer;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.CaptureResult;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/** Lossless diagnostic replay of cam-aps-burst samples into vendor buffers. */
public final class ApsFrameInput implements AutoCloseable {
    private static native HardwareBuffer importPixels(int width, int height, int format, byte[] pixels);
    private static native HardwareBuffer importShared(String socket, int frame, int exposure, long timestamp,
                                                       int width, int height, int format);
    static native byte[] exportPixels(HardwareBuffer buffer);
    static native int[] yuvLayout(HardwareBuffer buffer);
    static native int[] metadataInts(byte[] bytes, int tag);
    static native int[] metadataBytes(byte[] bytes, int tag);
    static native void registerVendorTypes(int[] ids, int[] types, String[] names);

    static void registerVendorTable(Path table) throws Exception {
        if (Files.size(table) > 4 * 1024 * 1024) throw new IllegalArgumentException("oversized vendor table");
        ArrayList<String> lines = new ArrayList<>(Files.readAllLines(table));
        int[] ids = new int[lines.size()], types = new int[lines.size()];
        String[] names = new String[lines.size()];
        HashSet<String> unique = new HashSet<>();
        for (int i = 0; i < lines.size(); ++i) {
            String[] fields = lines.get(i).split("\t", -1);
            if (fields.length != 3 || !unique.add(fields[2])) throw new IllegalArgumentException("invalid vendor table");
            ids[i] = Integer.parseInt(fields[0]); types[i] = Integer.parseInt(fields[1]); names[i] = fields[2];
        }
        registerVendorTypes(ids, types, names);
    }
    public HardwareBuffer buffer;
    public CaptureResult result;
    public CaptureRequest request;
    public final Map<String, CaptureResult> physical = new HashMap<>();
    public int number, width, height, format;
    public int captureStreams = 1, exposureType = 0;
    public boolean preparationBufferRejected;
    public long timestamp;

    public void close() {
        if (buffer != null) { buffer.close(); buffer = null; }
    }

    private static int integer(Map<String, String> values, String key, int min, int max) {
        int n = Integer.parseInt(values.get(key));
        if (n < min || n > max) throw new IllegalArgumentException("invalid " + key);
        return n;
    }

    static CaptureResult readResult(Path path, String camera, CaptureRequest request, int frame)
            throws Exception {
        Object nativeMetadata = ApsSdkProbe.readNativeMetadata(path);
        try {
            return (CaptureResult) CaptureResult.class.getConstructor(String.class, nativeMetadata.getClass(),
                CaptureRequest.class, int.class, long.class).newInstance(camera, nativeMetadata, request, 0, (long) frame);
        } finally {
            ApsSdkProbe.closeNativeMetadata(nativeMetadata);
        }
    }

    static CaptureRequest readRequest(Path path, String camera) throws Exception {
        Object nativeRequest = ApsSdkProbe.readNativeMetadata(path);
        try {
            CaptureRequest.Builder builder = (CaptureRequest.Builder) CaptureRequest.Builder.class.getConstructor(
                nativeRequest.getClass(), boolean.class, int.class, String.class, Set.class)
                .newInstance(nativeRequest, false, -1, camera, null);
            return builder.build();
        } finally {
            ApsSdkProbe.closeNativeMetadata(nativeRequest);
        }
    }

    public static ArrayList<ApsFrameInput> load(String directory) throws Exception {
        System.load("/data/local/omarchy-aps/aps-worker-loader.so");
        Path dir = Paths.get(directory);
        Map<String, String> header = new HashMap<>();
        ArrayList<Map<String, String>> descriptions = new ArrayList<>();
        Map<String, String> current = header;
        if (Files.size(dir.resolve("complete")) > 65536) throw new IllegalArgumentException("oversized manifest");
        for (String line : Files.readAllLines(dir.resolve("complete"))) {
            int eq = line.indexOf('=');
            if (eq < 1 || eq == line.length() - 1) throw new IllegalArgumentException("invalid manifest entry");
            String key = line.substring(0, eq), value = line.substring(eq + 1);
            if (key.startsWith("physical.")) throw new IllegalArgumentException("invalid physical field spelling");
            if ("frame".equals(key)) {
                current = new HashMap<>();
                descriptions.add(current);
            }
            if (current != header && "physical".equals(key)) {
                if (!value.matches("[0-9]+")) throw new IllegalArgumentException("invalid physical ID");
                key += "." + value;
            }
            if (current.put(key, value) != null) throw new IllegalArgumentException("duplicate manifest field " + key);
        }
        boolean raw16 = "RAW16".equals(header.get("format")) && "SENSOR".equals(header.get("dataspace"));
        boolean raw = raw16 || ("RAW10".equals(header.get("format")) && "SENSOR".equals(header.get("dataspace")));
        boolean basedRaw = "6".equals(header.get("version"));
        boolean basedPreview = "7".equals(header.get("version"));
        boolean based = basedRaw || basedPreview;
        boolean shared = raw && "1".equals(System.getenv("APS_SHARED_RAW"));
        boolean verifyShared = shared && "1".equals(System.getenv("APS_VERIFY_SHARED_RAW"));
        if (shared && (!basedRaw || !(verifyShared ? "shared-verified" : "shared").equals(header.get("pixel_transport"))))
            throw new IllegalArgumentException("shared RAW transport does not match its capture manifest");
        boolean surfaceDecision = "5".equals(header.get("version")) || basedRaw;
        if ((basedRaw && !raw) || (basedPreview && raw)) throw new IllegalArgumentException("invalid based manifest format");
        boolean nightSurface = surfaceDecision && raw16 && "32793".equals(header.get("operation_mode"));
        // Stock's Hi-Res (HAL camera 2, operation mode 0x8001): binned RAW16,
        // or (its bright-light plan) every frame read out at full resolution,
        // 8192x6144, from the full-size stream.
        boolean hiresSurface = surfaceDecision && raw16 && "32769".equals(header.get("operation_mode")) &&
            header.get("camera") != null && header.get("camera").endsWith("/2");
        boolean sdkSession = surfaceDecision || "4".equals(header.get("version"));
        boolean stockSession = sdkSession || "3".equals(header.get("version"));
        boolean planned = stockSession || "2".equals(header.get("version"));
        HashSet<String> headerKeys = new HashSet<>(Arrays.asList("version", "camera", "width", "height",
            "format", "dataspace", "count", "warmup"));
        if (based) headerKeys.add("frame_base");
        // Preview frames for stock's decisions, which read only their
        // metadata, come without pixels: no buffer.
        boolean metadataOnly = !raw && "none".equals(header.get("pixels"));
        if (metadataOnly) headerKeys.add("pixels");
        if (shared) headerKeys.add("pixel_transport");
        if (planned) headerKeys.addAll(Arrays.asList("submit_ns", "timestamp_source", "precollect_requested", "precollect_observed"));
        if (stockSession) {
            headerKeys.add("operation_mode");
            if (!nightSurface && !hiresSurface && (!(surfaceDecision ? raw && !raw16 : raw16) ||
                    !"32769".equals(header.get("operation_mode"))))
                throw new IllegalArgumentException("unsupported stock session manifest");
            // Five bracketed DOL frames, or (brighter scenes) four at EV 0.
            boolean nightDol = (("5".equals(header.get("count")) && "5".equals(header.get("precollect_observed"))) ||
                    ("4".equals(header.get("count")) && "4".equals(header.get("precollect_observed")))) &&
                "4".equals(header.get("precollect_requested")) && "2".equals(header.get("capture_stream_count"));
            boolean nightBurst = "8".equals(header.get("count")) && "0".equals(header.get("precollect_requested")) &&
                "0".equals(header.get("precollect_observed")) && "1".equals(header.get("capture_stream_count"));
            if (nightSurface && !nightDol && !nightBurst)
                throw new IllegalArgumentException("unsupported night RAW sequence");
        }
        if (sdkSession) {
            headerKeys.add("prepare_preview_buffer_rejected");
            int rejected = integer(header, "prepare_preview_buffer_rejected", 0, surfaceDecision ? 1 : 0);
            // Observed SAT sequences: six/seven for Hybrid RAW and four/five
            // for main/telephoto Turbo HDR. The final RAW matches the preparation
            // exposure; APS replay separately verifies that plan/timestamp.
            boolean preparedRaw = ("7".equals(header.get("count")) &&
                "6".equals(header.get("precollect_requested")) && "7".equals(header.get("precollect_observed"))) ||
                ("5".equals(header.get("count")) && "4".equals(header.get("precollect_requested")) &&
                "5".equals(header.get("precollect_observed")));
            // Feature 73 (DOL pairs, then a full-resolution frame; the
            // collector marks both manifests): the preparation is that full
            // readout and the last frame its exposure. Its DOL manifest lists
            // (and counts as precollected) one frame fewer.
            boolean fullQbc = "1".equals(header.get("full_frames")) && !hiresSurface;
            if (hiresSurface && header.containsKey("full_frames")) {
                if (!"3".equals(header.get("full_frames")) || !"3".equals(header.get("count")))
                    throw new IllegalArgumentException("unsupported Hi-Res full readout");
                headerKeys.add("full_frames");
            }
            if (fullQbc) {
                headerKeys.add("full_frames");
                preparedRaw = "4".equals(header.get("precollect_requested")) &&
                    header.get("count") != null && header.get("count").equals(header.get("precollect_observed")) &&
                    ("5".equals(header.get("count")) || "4".equals(header.get("count")));
            }
            if (rejected != 0 && !hiresSurface && (!preparedRaw || (!nightSurface &&
                (!(fullQbc ? "2" : "1").equals(header.get("capture_stream_count")) ||
                !(fullQbc ? "0".equals(header.get("exposure_type")) || "2".equals(header.get("exposure_type")) :
                    "0".equals(header.get("exposure_type")))))))
                throw new IllegalArgumentException("unsupported rejected preparation preview");
        }
        if (surfaceDecision) {
            headerKeys.addAll(Arrays.asList("capture_stream_count", "exposure_type", "stream_use_case"));
            int streams = integer(header, "capture_stream_count", 1, 2);
            int exposure = integer(header, "exposure_type", 0, 2);
            if (exposure == 1 || (exposure == 2 && streams != 2) ||
                    !(exposure == 2 ? "576460752303489024" : "0").equals(header.get("stream_use_case")))
                throw new IllegalArgumentException("invalid DOL stream description");
        }
        if (!header.keySet().equals(headerKeys) || (!planned && !basedPreview && !"1".equals(header.get("version"))) ||
                (planned && !raw) ||
                (!raw && (!"I420".equals(header.get("format")) || !"JFIF".equals(header.get("dataspace"))))) {
            throw new IllegalArgumentException("unsupported capture manifest");
        }
        int width = integer(header, "width", 2, 4096), height = integer(header, "height", 2, 4096);
        int count = integer(header, "count", 1, !raw && width <= 1280 && height <= 960 ? 16 : 8);
        // Warmup remains bounded per capture. A retained HAL session keeps
        // increasing frame numbers; never relabel them as a fresh session.
        int frameBase = based ? integer(header, "frame_base", 0, 1000000) : 0;
        int warmup = integer(header, "warmup", 0, 121);
        if (width % (raw ? 4 : 2) != 0 || height % 2 != 0 || width * height > 4096 * 3072 || descriptions.size() != count)
            throw new IllegalArgumentException("invalid capture dimensions or count");
        String providerCamera = header.get("camera");
        String camera = providerCamera.substring(providerCamera.lastIndexOf('/') + 1);
        if (!camera.matches("[0-9]+")) throw new IllegalArgumentException("invalid camera ID");
        CaptureRequest commonRequest = planned ? null : readRequest(dir.resolve("request.metadata"), camera);
        if (stockSession) readRequest(dir.resolve("session.metadata"), camera);
        long submitTime = planned ? Long.parseLong(header.get("submit_ns")) : 0;
        int timestampSource = planned ? integer(header, "timestamp_source", -1, 1) : -1;
        int observed = 0;
        int requestedPrecollect = planned ? integer(header, "precollect_requested", 0, count) : 0;
        boolean hybridSequence = surfaceDecision && count == 7 && requestedPrecollect == 6 &&
            "1".equals(header.get("capture_stream_count")) && "0".equals(header.get("exposure_type"));
        boolean nightBurstSequence = nightSurface && count == 8 && requestedPrecollect == 0 &&
            "1".equals(header.get("capture_stream_count")) && "0".equals(header.get("exposure_type"));
        // The front camera's dim-light Turbo HDR: Night's eight-frame burst
        // on RAW10, in Photo's session.
        boolean frontBurstSequence = surfaceDecision && "1".equals(camera) && !raw16 && count == 8 &&
            requestedPrecollect == 0 && "1".equals(header.get("capture_stream_count")) && "0".equals(header.get("exposure_type"));
        // Hi-Res's bright-light plan (59): three frames after the request;
        // in the dark its night burst, eight.
        boolean hiresSequence = hiresSurface && (count == 3 || count == 8) && requestedPrecollect == 0 &&
            "1".equals(header.get("capture_stream_count")) && "0".equals(header.get("exposure_type"));
        if (planned && (submitTime <= 0 || (!hybridSequence && !nightBurstSequence && !frontBurstSequence && !hiresSequence &&
                (requestedPrecollect != 4 || (count != 4 && count != 5 && !(hiresSurface && (count == 6 || count == 7)))))))
            throw new IllegalArgumentException("invalid stock request manifest");
        ArrayList<ApsFrameInput> frames = new ArrayList<>();
        try {
            long lastTimestamp = 0;
            HashSet<Long> timestamps = new HashSet<>();
            for (Map<String, String> values : descriptions) {
                HashSet<String> keys = new HashSet<>(Arrays.asList("frame", "timestamp", "exposure_ns", "sensitivity"));
                for (String key : values.keySet()) if (key.startsWith("physical.")) keys.add(key);
                // Feature 73's full-resolution frame (RAW10, 8192x6144 among
                // 4096x3072 RAW), or Hi-Res's (RAW16, every frame of its 59).
                final boolean fullSize = raw && (!raw16 || hiresSurface) && "8192x6144".equals(values.get("size"));
                if (fullSize) keys.add("size");
                if (!values.keySet().equals(keys)) throw new IllegalArgumentException("invalid frame fields");
                ApsFrameInput frame = new ApsFrameInput();
                frames.add(frame);
                frame.number = integer(values, "frame", frameBase, frameBase + 128);
                if (frame.number != frameBase + warmup + frames.size() - 1) throw new IllegalArgumentException("frame sequence gap");
                frame.width = fullSize ? 8192 : width; frame.height = fullSize ? 6144 : height;
                frame.format = raw16 ? 32 : raw ? 37 : 35;
                frame.preparationBufferRejected = "1".equals(header.get("prepare_preview_buffer_rejected"));
                if (surfaceDecision) {
                    frame.captureStreams = integer(header, "capture_stream_count", 1, 2);
                    frame.exposureType = integer(header, "exposure_type", 0, 2);
                }
                frame.timestamp = Long.parseLong(values.get("timestamp"));
                // Hi-Res's seven-frame binned plan (a dim room at night): its
                // last two frames come back with the sensor time of early
                // precollected ones (a few ns off; ISO 411 and 2324 against
                // 1164: fused by the HAL from its ring, October 19), so
                // only these may be out of order, never repeated.
                final boolean fusedLate = hiresSurface && count == 7 && frames.size() > 5;
                if (frame.timestamp <= 0 || !timestamps.add(frame.timestamp) ||
                    (frame.timestamp <= lastTimestamp && !fusedLate)) throw new IllegalArgumentException("timestamp order");
                lastTimestamp = Math.max(lastTimestamp, frame.timestamp);
                String prefix = "frame-" + frame.number;
                frame.request = planned ? readRequest(dir.resolve(prefix + ".request.metadata"), camera) : commonRequest;
                frame.result = readResult(dir.resolve(prefix + ".metadata"), camera, frame.request, frame.number);
                if (planned && frame.timestamp < submitTime) ++observed;
                if (!Long.valueOf(frame.timestamp).equals(frame.result.get(CaptureResult.SENSOR_TIMESTAMP)) ||
                    !Long.valueOf(values.get("exposure_ns")).equals(frame.result.get(CaptureResult.SENSOR_EXPOSURE_TIME)) ||
                    !Integer.valueOf(values.get("sensitivity")).equals(frame.result.get(CaptureResult.SENSOR_SENSITIVITY)) ||
                    frame.result.getFrameNumber() != frame.number) throw new IllegalStateException("capture metadata mismatch");
                for (String key : values.keySet()) if (key.startsWith("physical.")) {
                    String id = values.get(key);
                    frame.physical.put(id, readResult(dir.resolve(prefix + ".physical-" + id + ".metadata"),
                        id, frame.request, frame.number));
                }
                Path file = dir.resolve(prefix + (raw16 ? ".raw16" : raw ? ".raw10" : ".i420"));
                if (metadataOnly) {
                    if (Files.exists(file) || Files.isSymbolicLink(file))
                        throw new IllegalArgumentException("metadata-only preview unexpectedly has file pixels");
                    continue;
                }
                byte[] pixels = null;
                if (!shared || verifyShared) {
                    if (Files.size(file) != (long) frame.width * frame.height * (raw16 ? 8 : raw ? 5 : 6) / 4)
                        throw new IllegalArgumentException("pixel data size mismatch");
                    pixels = Files.readAllBytes(file);
                } else if (Files.exists(file) || Files.isSymbolicLink(file)) {
                    throw new IllegalArgumentException("shared-only RAW unexpectedly has file pixels");
                }
                if (shared) {
                    System.load("/data/local/omarchy-aps/aps-shared-buffer.so");
                    Path owner = frame.exposureType == 2 ? dir.getParent() : dir;
                    frame.buffer = importShared(owner.resolve("capture.sock").toString(), frame.number,
                        frame.exposureType, frame.timestamp, frame.width, frame.height, frame.format);
                } else frame.buffer = importPixels(frame.width, frame.height, frame.format, pixels);
                if (frame.buffer == null || (pixels != null && !Arrays.equals(pixels, exportPixels(frame.buffer))))
                    throw new IllegalStateException("capture pixels changed during vendor buffer import");
            }
            if (shared) System.out.println("APS_RAW_TRANSPORT\t" + (verifyShared ? "shared-verified" : "shared") +
                "\t" + frames.size() + "\t" + directory);
            if (planned) {
                if (timestampSource != 1) observed = -1;
                if (observed != integer(header, "precollect_observed", -1, count))
                    throw new IllegalStateException("precollection timestamp evidence mismatch");
                System.out.println("Stock request subset replay: requested precollection=" + requestedPrecollect + " observed=" + observed +
                    "; capture-plan parity unverified");
            }
            return frames;
        } catch (Throwable failure) {
            for (ApsFrameInput frame : frames) frame.close();
            throw failure;
        }
    }

    public static void validate(String directory) throws Exception {
        ArrayList<ApsFrameInput> frames = load(directory);
        try {
            Class<?> client = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.APSClient");
            for (ApsFrameInput frame : frames) {
                long pointer = (Long) client.getMethod("getMetadataPtr", Object.class).invoke(null, frame.result);
                if (pointer == 0) throw new IllegalStateException("SDK cannot read capture metadata");
                System.out.println("Frame " + frame.number + ": " + frame.width + "x" + frame.height +
                    " format=" + frame.format + " timestamp=" + frame.timestamp + " pixels and SDK metadata access PASS");
            }
        } finally {
            for (ApsFrameInput frame : frames) frame.close();
        }
        System.out.println("Real frame import verified; no APS algorithm has processed these frames.");
    }
}

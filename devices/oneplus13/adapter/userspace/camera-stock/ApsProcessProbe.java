// SPDX-License-Identifier: MIT
package org.omarchy.camera;

import android.hardware.HardwareBuffer;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CaptureResult;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import java.lang.reflect.Method;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Proxy;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Callable;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;

/** Experimental APS replay worker. Command acceptance is not image correctness. */
public final class ApsProcessProbe {
    private static native void enableDecisionTrace();
    // SDK ParameterKeys uses this name; the registry's "algo_rotate_mirror"
    // label is not the capture-list identifier and silently selects no node.
    private static final String ALGORITHM = "aps_algo_rotate_mirror";
    private volatile CountDownLatch completed = new CountDownLatch(1);
    private final AtomicReference<Throwable> failure = new AtomicReference<>();
    private final AtomicInteger outputs = new AtomicInteger();
    private final AtomicInteger candidates = new AtomicInteger();
    private final AtomicInteger callbacks = new AtomicInteger();
    private Object client;
    private Class<?> clientType;
    private Method transact;
    private volatile Path output;
    // Where the processing shot's callbacks write; set when it is submitted,
    // so a pipelined decision for the next shot can use `output`.
    private volatile Path resultOutput;
    // APS_PIPELINE=1 (controlled sessions): the next shot's decision and RAW
    // handoff overlap the current shot's processing; APS still processes one
    // capture at a time and each shot's inputs are released at its result.
    private boolean pipeline;
    private String snapshotPath;
    private final ArrayList<ApsFrameInput> pipelineInputs = new ArrayList<>();
    private String[] vendorTags;
    private byte[] expectedI420, expectedNv21;
    private volatile long identity;
    private volatile int width, height;
    // The session's input size; the output size an upscale shot may fall back to
    private volatile int inputWidth, inputHeight, smallerWidth, smallerHeight;
    private volatile boolean rawProcessing;
    private boolean jpegOutput;
    private String nextRawDirectory;
    private String photoRawDirectory;
    private boolean livePair, earlyResult, controlledSession;
    private final ArrayList<ApsFrameInput> followupInputs = new ArrayList<>();
    private final ArrayList<Object> rawWrappers = new ArrayList<>();
    private final ArrayList<ApsFrameInput> rawWrapperInputs = new ArrayList<>();
    private final ArrayList<Integer> rawAddResults = new ArrayList<>();
    private String captureMode = "common";
    private boolean rearSatDecision;
    // The front camera (HAL id 1, stock's front_main): APS camera 1, single
    // camera, from the snapshot's lens facing.
    private boolean frontCamera;
    // Stock's Hi-Res (HighPixelMode): the main lens as HAL camera 2, a single
    // camera; APS camera 0 in its aiHighPixel capture mode, logical camera 2.
    private boolean hiresCamera;
    private String apsCameraId = "0", logicCameraId = "0";
    private int decisionCameraMode;
    private Integer decisionOperationMode;
    private final Map<String, String> decisionContext = new TreeMap<>();

    private static byte[] mirrorI420(byte[] source, int width, int height) {
        byte[] result = new byte[source.length];
        int offset = 0;
        for (int plane = 0; plane < 3; ++plane) {
            int w = plane == 0 ? width : width / 2, h = plane == 0 ? height : height / 2;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) result[offset + y * w + x] = source[offset + y * w + w - 1 - x];
            offset += w * h;
        }
        return result;
    }

    private static byte[] nv21(byte[] source, int width, int height) {
        int y = width * height;
        byte[] result = new byte[source.length];
        System.arraycopy(source, 0, result, 0, y);
        for (int i = 0; i < y / 4; ++i) {
            result[y + 2 * i] = source[y + y / 4 + i];
            result[y + 2 * i + 1] = source[y + i];
        }
        return result;
    }

    // A follow-up capture has the session's input size.
    private boolean sameOutput(ApsRawCapture capture, ApsFrameInput input) {
        return input.width == inputWidth && input.height == inputHeight;
    }

    // A shot's output: its input's size (twice for a hi-res upscale shot),
    // turned when the front's rotate/mirror node turns the pixels.
    private void expectOutput(ApsRawCapture capture, ApsFrameInput input) {
        width = input.width * capture.outputScale; height = input.height * capture.outputScale;
        if (capture.rotatesPixels()) { int turned = width; width = height; height = turned; }
        smallerWidth = capture.outputScale > 1 ? width / capture.outputScale : 0;
        smallerHeight = capture.outputScale > 1 ? height / capture.outputScale : 0;
    }

    // A hi-res upscale shot's output at the input's size is taken (APS
    // without its upscale node in that plan): the 12 MP photo.
    private void acceptSmaller(Object result) throws Exception {
        Class<?> type = result.getClass();
        if (smallerWidth > 0 && type.getField("mWidth").getInt(result) == smallerWidth &&
                type.getField("mHeight").getInt(result) == smallerHeight) {
            System.out.println("Hi-res upscale shot came at the input's size");
            width = smallerWidth; height = smallerHeight;
        }
    }

    private void verify(Object result, byte[] pixels, byte[] expected) throws Exception {
        Class<?> type = result.getClass();
        if (type.getField("mIdentity").getLong(result) != identity ||
            type.getField("mWidth").getInt(result) != width || type.getField("mHeight").getInt(result) != height ||
            type.getField("mMessageType").getInt(result) != 1)
            throw new IllegalStateException("APS output identity, dimensions or message type mismatch: " +
                type.getField("mWidth").getInt(result) + "x" + type.getField("mHeight").getInt(result) + " type " +
                type.getField("mMessageType").getInt(result) + ", expected " + width + "x" + height);
        for (String field : new String[] {"mCaptureErrorCode", "mFrameworkErrorCode"}) {
            Object error = type.getField(field).get(result);
            if (error != null && !error.toString().isEmpty() && !"0".equals(error.toString()))
                throw new IllegalStateException("APS output error " + field + "=" + error);
        }
        if (jpegOutput) {
            verifyJpeg(pixels);
            System.out.println("Stock JPEG structure checked; image correctness and stock quality remain UNVERIFIED");
        } else if (rawProcessing) {
            if (pixels.length != width * height * 3 / 2)
                throw new IllegalStateException("RAW processing output size mismatch");
            int low = 255, high = 0;
            for (int i = 0; i < width * height; ++i) {
                int value = pixels[i] & 255;
                low = Math.min(low, value); high = Math.max(high, value);
            }
            System.out.println("RAW output structure checked: luma range=" + low + ".." + high +
                "; image correctness and stock quality remain UNVERIFIED");
            if (low == high) throw new IllegalStateException("RAW processing returned constant luma=" + low);
        } else {
            if (!Arrays.equals(pixels, expected)) throw new IllegalStateException("APS output is not the exact expected mirror transform");
            System.out.println("Verified all " + pixels.length + " output samples against the expected mirror transform");
        }
    }

    // Check the stock compressed callback before treating it as a saved photo.
    // A full decoder is also required by the integration test; this bounded
    // marker walk does not claim to validate compressed image quality.
    private void verifyJpeg(byte[] data) {
        // The stock Ultra HDR container includes up to 16 zero padding bytes
        // after the gain-map JPEG. Preserve the entire returned container.
        int end = data.length;
        while (end > 0 && data[end - 1] == 0 && data.length - end < 16) --end;
        if (data.length < 4 || data.length > 64 * 1024 * 1024 ||
            (data[0] & 255) != 255 || (data[1] & 255) != 216 ||
            end < 4 || (data[end - 2] & 255) != 255 || (data[end - 1] & 255) != 217)
            throw new IllegalStateException("invalid JPEG boundaries or size");
        boolean frame = false;
        int pos = 2;
        while (pos < data.length - 2) {
            if ((data[pos++] & 255) != 255) break;
            while (pos < data.length && (data[pos] & 255) == 255) ++pos;
            if (pos + 3 > data.length) break;
            int marker = data[pos++] & 255;
            int length = ((data[pos] & 255) << 8) | (data[pos + 1] & 255);
            if (length < 2 || length > data.length - pos) break;
            if (marker == 192 || marker == 194) {
                if (frame || length != 17 || (data[pos + 2] & 255) != 8 || (data[pos + 7] & 255) != 3)
                    throw new IllegalStateException("unsupported JPEG frame layout");
                int h = ((data[pos + 3] & 255) << 8) | (data[pos + 4] & 255);
                int w = ((data[pos + 5] & 255) << 8) | (data[pos + 6] & 255);
                if (w != width || h != height) throw new IllegalStateException("JPEG dimensions mismatch");
                frame = true;
            }
            if (marker == 218 && frame) return;
            pos += length;
        }
        throw new IllegalStateException("missing JPEG frame or scan");
    }

    private Object callback(Object proxy, Method method, Object[] args) {
        String name = method.getName();
        if (method.getDeclaringClass() == Object.class) {
            if ("toString".equals(name)) return "Omarchy APS diagnostic callback";
            if ("hashCode".equals(name)) return System.identityHashCode(proxy);
            if ("equals".equals(name)) return proxy == args[0];
        }
        try {
            System.out.println("APS callback: " + name);
            if ("onServiceDied".equals(name)) throw new IllegalStateException("APS service died");
            if ("getVendorTagIds".equals(name)) {
                @SuppressWarnings("unchecked") Map<String, Object> values = (Map<String, Object>) args[0];
                values.put("vendorTagIds", vendorTags);
            } else if ("processDcsMsgData".equals(name)) {
                System.out.println("callback args=" + Arrays.deepToString(args));
                if (args == null || args.length != 1 || !(args[0] instanceof Map))
                    throw new IllegalStateException("malformed APS diagnostic callback");
                Map<?, ?> values = (Map<?, ?>) args[0];
                Object reason = values.get("capture_fail_detail_reason");
                if (reason != null && !reason.toString().isEmpty()) {
                    // APS may still return fallback pixels with null error fields
                    // after reporting an algorithm failure through this channel.
                    // Let the transaction finish before teardown; check() rejects
                    // it once the final pixel callback has arrived.
                    failure.compareAndSet(null, new IllegalStateException("APS algorithm failure: " + reason));
                    Files.write(resultOutput.resolve("capture-failure.txt"),
                        (values.toString() + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8),
                        StandardOpenOption.CREATE, StandardOpenOption.APPEND);
                }
            } else if ("onCaptureCallback".equals(name)) {
                ApsSdkProbe.timing("capture-callback-enter");
                Object result = args[0];
                Class<?> type = result.getClass();
                for (String field : new String[] { "mMessageType", "mIdentity", "mWidth", "mHeight", "mBufferType",
                        "mDataSize", "mApsInitFinish", "mCaptureErrorCode", "mFrameworkErrorCode", "mPipelineName" }) {
                    System.out.println(field + "=" + type.getField(field).get(result));
                }
                Object strings = type.getField("mResultString").get(result);
                if (strings instanceof String[]) {
                    System.out.println("result=" + Arrays.toString((String[]) strings));
                    Files.write(resultOutput.resolve("callback-" + callbacks.incrementAndGet() + ".txt"),
                        (Arrays.toString((String[]) strings) + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8),
                        StandardOpenOption.CREATE_NEW);
                }
                byte[] copy = (byte[]) type.getField("mCopyBuffer").get(result);
                HardwareBuffer buffer = (HardwareBuffer) type.getMethod("getHwBuffer").invoke(result);
                acceptSmaller(result);
                if (buffer != null) {
                    ApsSdkProbe.timing("pixel-callback-enter");
                    if (buffer.getFormat() != 35) throw new IllegalStateException("unexpected APS output buffer format " + buffer.getFormat());
                    byte[] pixels = ApsFrameInput.exportPixels(buffer);
                    if (rawProcessing) saveCandidate(pixels, ".i420");
                    verify(result, pixels, expectedI420);
                    Files.write(resultOutput.resolve("output-" + outputs.incrementAndGet() + ".i420"), pixels,
                        StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
                    ApsSdkProbe.timing("output-saved");
                    completed.countDown();
                } else if (copy != null && copy.length > 0) {
                    ApsSdkProbe.timing("pixel-callback-enter");
                    if (jpegOutput) {
                        saveCandidate(copy, ".jpg");
                        // APSClientCallback fills mDataSize only in its
                        // HardwareBuffer branch. byte[] owns its exact length.
                        if (type.getField("mBufferType").getInt(result) != 256 ||
                            type.getField("mDataSize").getLong(result) != 0)
                            throw new IllegalStateException("unexpected JPEG callback type or size");
                        verify(result, copy, null);
                        Files.write(resultOutput.resolve("output-" + outputs.incrementAndGet() + ".jpg"), copy,
                            StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
                        ApsSdkProbe.timing("output-saved");
                        completed.countDown();
                        return null;
                    }
                    if (type.getField("mBufferType").getInt(result) != 17 ||
                        type.getField("mStride").getInt(result) != width || type.getField("mScanline").getInt(result) != height)
                        throw new IllegalStateException("unexpected packed NV21 output layout");
                    if (rawProcessing) saveCandidate(copy, ".nv21");
                    verify(result, copy, expectedNv21);
                    Files.write(resultOutput.resolve("output-" + outputs.incrementAndGet() + ".nv21"), copy,
                        StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
                    ApsSdkProbe.timing("output-saved");
                    completed.countDown();
                }
            } else if (args != null) {
                System.out.println("callback args=" + Arrays.deepToString(args));
            }
            // Optional watermark/cover generation is disabled in this experiment.
            if (method.getReturnType() != void.class) {
                throw new IllegalStateException("unsupported processing callback " + name);
            }
        } catch (Throwable error) {
            error.printStackTrace(System.err);
            failure.compareAndSet(null, error);
            completed.countDown();
        }
        return null;
    }

    private void check() throws Exception {
        if (failure.get() != null) throw new IllegalStateException("APS callback failed", failure.get());
    }

    private void saveCandidate(byte[] pixels, String suffix) throws Exception {
        Files.write(resultOutput.resolve("unvalidated-candidate-" + candidates.incrementAndGet() + suffix),
            pixels, StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
    }

    private Map<String, Object> command(int code, Map<String, Object> in, String resultKey) throws Exception {
        check();
        Map<String, Object> out = new HashMap<>();
        ApsSdkProbe.timing("command-" + code + "-start");
        int rc = (Integer) transact.invoke(client, code, in, out);
        ApsSdkProbe.timing("command-" + code + "-end");
        System.out.println("APS command " + code + " transport=" + rc + " result=" + out);
        if (rc != 0 || (resultKey != null && !Integer.valueOf(0).equals(out.get(resultKey))))
            throw new IllegalStateException("APS command rejected: " + code);
        return out;
    }

    public static void run(String snapshot, String directory, String destination) throws Exception {
        new ApsProcessProbe().process(snapshot, directory, destination, false, true, false);
    }

    public static void runLegacy(String snapshot, String directory, String destination) throws Exception {
        new ApsProcessProbe().process(snapshot, directory, destination, false, false, false);
    }

    public static void runDecision(String snapshot, String directory, String destination) throws Exception {
        new ApsProcessProbe().process(snapshot, directory, destination, true, true, false);
    }

    public static void runDecisionMode(String snapshot, String directory, String destination, String mode, boolean rearSat) throws Exception {
        if (!"common".equals(mode) && !"night".equals(mode) && !"aiHighPixel".equals(mode))
            throw new IllegalArgumentException("only inspected common/night/aiHighPixel decision mode names are supported");
        ApsProcessProbe probe = new ApsProcessProbe();
        probe.captureMode = mode;
        // stock's Hi-Res (HighPixelMode): an ordinary photo session
        if ("aiHighPixel".equals(mode)) probe.decisionOperationMode = 0x8001;
        probe.rearSatDecision = rearSat;
        System.out.println("Decision-mode diagnostic: mode=" + mode +
            "; saved preview metadata is reused, not a live mode-specific capture session");
        probe.process(snapshot, directory, destination, true, true, false);
    }

    public static void runCaptureContext(String snapshot, String directory, String destination) throws Exception {
        new ApsProcessProbe().process(snapshot, directory, destination, true, true, true);
    }

    public static void runPhotoWorker(String snapshot, String preview, String destination, String raw, String mode) throws Exception {
        if (!"common".equals(mode) && !"night".equals(mode) && !"aiHighPixel".equals(mode))
            throw new IllegalArgumentException("unsupported photo worker mode");
        boolean sessionFirst = "1".equals(System.getenv("APS_SESSION_FIRST"));
        boolean overlapInit = "1".equals(System.getenv("APS_OVERLAP_INIT"));
        if (overlapInit && !sessionFirst) throw new IllegalArgumentException("overlapped initialization requires session-first capture");
        if ((Files.exists(Paths.get(raw)) && !sessionFirst) || Files.exists(Paths.get(raw + ".ready")) || Files.exists(Paths.get(raw + ".abort")))
            throw new IllegalArgumentException("photo worker requires an unfinished capture destination");
        if (sessionFirst) {
            Path directory = Paths.get(raw), input = Paths.get(preview);
            String previewName = overlapInit ? "initialization" : "decision-preview";
            // Started beside the collector (its ART boot overlapping the HAL's
            // open): wait for the configuration it publishes.
            if (overlapInit) {
                long deadline = System.nanoTime() + 20_000_000_000L;
                while (!Files.exists(directory.resolve(previewName + "-ready"))) {
                    if (Files.exists(Paths.get(raw + ".abort")) || System.nanoTime() > deadline)
                        throw new IllegalArgumentException("the capture session did not publish its configuration");
                    Thread.sleep(10);
                }
            }
            if (!"1".equals(System.getenv("APS_REFRESH_DECISION")) || !input.equals(directory.resolve(previewName)))
                throw new IllegalArgumentException("session-first worker requires its own live preview");
            for (String name : new String[] {"session-first", previewName + "-ready"}) {
                Path marker = directory.resolve(name);
                if (Files.size(marker) != 10 || !"version=1\n".equals(new String(Files.readAllBytes(marker),
                        java.nio.charset.StandardCharsets.US_ASCII)))
                    throw new IllegalArgumentException("invalid session-first marker");
            }
            Path original = directory.resolve("session.metadata"), live = input.resolve("session.metadata");
            if (Files.size(original) > 4 * 1024 * 1024 || Files.size(live) > 4 * 1024 * 1024 ||
                !Arrays.equals(Files.readAllBytes(original), Files.readAllBytes(live)))
                throw new IllegalArgumentException("initial decision is not from the open capture session");
        }
        ApsProcessProbe probe = new ApsProcessProbe();
        probe.captureMode = mode;
        probe.rearSatDecision = true;
        // stock's Hi-Res session: operation mode 0x8001, as Photo's
        if ("aiHighPixel".equals(mode)) probe.decisionOperationMode = 0x8001;
        probe.jpegOutput = "1".equals(System.getenv("APS_JPEG_OUTPUT"));
        probe.photoRawDirectory = raw;
        probe.livePair = "1".equals(System.getenv("APS_LIVE_PAIR"));
        probe.earlyResult = "1".equals(System.getenv("APS_EARLY_RESULT"));
        probe.controlledSession = "1".equals(System.getenv("APS_SESSION_CONTROL"));
        probe.pipeline = "1".equals(System.getenv("APS_PIPELINE"));
        if (probe.pipeline && (!probe.controlledSession || !"1".equals(System.getenv("APS_PREWARM"))))
            throw new IllegalArgumentException("pipelined processing requires a prewarmed controlled session");
        if ("1".equals(System.getenv("APS_PREWARM")) && (!overlapInit || !probe.controlledSession))
            throw new IllegalArgumentException("prewarm requires an overlapped controlled session");
        if (probe.controlledSession && (!sessionFirst || probe.livePair || probe.earlyResult))
            throw new IllegalArgumentException("controlled session requires exclusive session-first mode");
        if (probe.earlyResult && (!sessionFirst || probe.livePair))
            throw new IllegalArgumentException("early result requires a single session-first capture");
        if (probe.livePair && (!sessionFirst || !raw.matches("/data/local/omarchy-aps/[A-Za-z0-9_-]+\\.raw") ||
                Files.exists(Paths.get(raw.substring(0, raw.length() - 4) + ".next.raw")) ||
                Files.exists(Paths.get(raw.substring(0, raw.length() - 4) + ".next.processed"))))
            throw new IllegalArgumentException("live pair requires a new follow-up in the same private job");
        if ("1".equals(System.getenv("APS_REFRESH_DECISION")))
            probe.decisionOperationMode = "night".equals(mode) ? 0x8019 : 0x8001;
        probe.process(snapshot, preview, destination, true, true, false);
    }

    public static void runRaw(String snapshot, String directory, String destination) throws Exception {
        runRawPair(snapshot, directory, destination, null);
    }

    // Bounded two-capture experiment before introducing a persistent service.
    // Keep both captures' buffers alive until the shared APS client is destroyed.
    public static void runRawPair(String snapshot, String directory, String destination, String nextDirectory) throws Exception {
        ApsProcessProbe probe = new ApsProcessProbe();
        probe.rawProcessing = true;
        probe.jpegOutput = "1".equals(System.getenv("APS_JPEG_OUTPUT"));
        probe.nextRawDirectory = nextDirectory;
        probe.process(snapshot, directory, destination, false, true, false);
    }

    private static long memoryBytes(String field) throws Exception {
        for (String line : Files.readAllLines(Paths.get("/proc/meminfo"))) {
            if (line.startsWith(field + ":")) {
                String[] parts = line.trim().split("\\s+");
                if (parts.length != 3 || !"kB".equals(parts[2])) break;
                long value = Math.multiplyExact(Long.parseLong(parts[1]), 1024L);
                if (value > 0) return value;
                break;
            }
        }
        throw new IllegalStateException("cannot read " + field + " for APS");
    }

    private Map<String, String> decisions(ArrayList<ApsFrameInput> frames, String stage) throws Exception {
        long available = memoryBytes("MemAvailable");
        Map<String, String> last = null;
        for (ApsFrameInput frame : frames) {
            Float zoom = frame.result.get(CaptureResult.CONTROL_ZOOM_RATIO);
            if (zoom == null || !Float.isFinite(zoom) || zoom <= 0)
                throw new IllegalStateException("missing measured zoom ratio");
            String[] params = {
                "multicamera_camera_mode", Integer.toString(decisionCameraMode), "camera_id", apsCameraId, "logic_camera_id", logicCameraId,
                "pi_enable", "0", "algo_visualization_enable", "0", "tripod_enable", "0",
                "zoom_ratio", Float.toString(zoom), "ultra_highres_enable", "0", "scp_enable", "0",
                "filter_enable", "0", "face_beauty_enable", "0", "superraw_enable", "0",
                "neon_enable", "0", "streamer_enable", "0", "capture_mode", captureMode,
                "recording_capture", "0", "avai_memory", Long.toString(available),
                "total_memory", Long.toString(memoryBytes("MemTotal"))
            };
            ArrayList<String> parameterList = new ArrayList<>(Arrays.asList(params));
            if (rearSatDecision) {
                // Stock's ahead-zoom decision mode replaces mZoomRatio with
                // zoom_ratio_target (default zero). This replay holds the
                // saved measured zoom; live integration must use the actual
                // requested target, including while zoom is transitioning.
                parameterList.add("zoom_ratio_target");
                parameterList.add(Float.toString(zoom));
            }
            for (Map.Entry<String, String> entry : decisionContext.entrySet()) {
                parameterList.add(entry.getKey()); parameterList.add(entry.getValue());
            }
            params = parameterList.toArray(new String[0]);
            Map<String, Object> in = new HashMap<>();
            StringBuilder requestText = new StringBuilder();
            for (int i = 0; i < params.length; i += 2)
                requestText.append(params[i]).append('\t').append(params[i + 1]).append('\n');
            Files.write(output.resolve(stage + "decision-request-" + frame.number + ".tsv"), requestText.toString()
                .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW);
            in.put("previewdecision_params_STRING_BASIC_ARRAYVALUE_", params);
            in.put("previewdecision_cameraMetadata_CAMERAMETADATA_OBJECT_", frame.result);
            Object raw = command(8, in, null).get("previewdecision_result_STRING_BASIC_ARRAYVALUE_");
            if (!(raw instanceof String[]) || ((String[])raw).length == 0 || ((String[])raw).length % 2 != 0)
                throw new IllegalStateException("no well-formed preview decision");
            TreeMap<String, String> values = new TreeMap<>();
            String[] pairs = (String[])raw;
            System.out.println("Raw decision pairs=" + Arrays.toString(pairs));
            for (int i = 0; i < pairs.length; i += 2) {
                if (pairs[i] == null || pairs[i + 1] == null || pairs[i].isEmpty())
                    throw new IllegalStateException("invalid decision pair at index " + i);
                // Match APSClient.previewDecision's last-value-wins conversion.
                // Preserve duplicate diagnostics instead of hiding them.
                String previous = values.put(pairs[i], pairs[i + 1]);
                if (previous != null) System.out.println("Repeated decision key " + pairs[i] +
                    " previous=" + previous + " next=" + pairs[i + 1]);
            }
            if (ApsRawCapture.binnedHybridRaw(values))
                System.out.println("Telephoto Hybrid RAW: feature 64 taken as 63 (binned, no HDR fusion)");
            if (ApsRawCapture.dolForMainIzoom(values))
                System.out.println("Main in-sensor zoom: feature 74 taken as 50 (mode 3)");
            StringBuilder text = new StringBuilder();
            for (Map.Entry<String, String> entry : values.entrySet()) {
                System.out.println(entry.getKey() + "=" + entry.getValue());
                text.append(entry.getKey()).append('\t').append(entry.getValue()).append('\n');
            }
            ApsRawCapture.issued.add(text.toString());
            // and its hi-res variant, which a preview carries after such a shot
            ApsRawCapture.issued.add(ApsRawCapture.hiresText(text.toString()));
            Files.write(output.resolve(stage + "decision-" + frame.number + ".tsv"), text.toString()
                .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
            // Saving a response is not yet validation of a stock capture plan.
            if (!values.containsKey("previewdecision_multiframecnt"))
                throw new IllegalStateException("decision has no frame-count field");
            last = values;
        }
        return last;
    }

    // Diagnostic only: compare stock decisions before/after the real shutter
    // hooks. No buffers are submitted and this is not a validated capture plan.
    private void captureContext(Map<String, String> decision, ApsFrameInput frame) throws Exception {
        String algorithms = decision.get("previewdecision_algolist");
        String count = decision.get("previewdecision_multiframecnt");
        if (algorithms == null || algorithms.isEmpty() || count == null || Integer.parseInt(count) < 1)
            throw new IllegalStateException("incomplete decision for capture context");
        String[] params = {
            "aps_module", "2", "capture_mode", "common", "camera_id", "0", "logic_camera_id", "0",
            "identity", Long.toString(frame.timestamp), "time_stamp", Long.toString(frame.timestamp),
            "frameNumber", Integer.toString(frame.number), "capture_algo_list", algorithms,
            "capture_frame_count", count, "capture_request_num", count,
            "capture_scene", decision.get("previewdecision_scene_mode"),
            "capture_feature_type", decision.get("previewdecision_feature_type"),
            "decision_bracket_mode", decision.get("previewdecision_bracket_mode"),
            "input_ev_list:", "[" + decision.get("previewdecision_evlist") + "]",
            "meta_index", decision.get("previewdecision_meta_index"), "burst_shot", "false",
            "zoom_ratio", Float.toString(frame.result.get(CaptureResult.CONTROL_ZOOM_RATIO)),
            "total_memory", Long.toString(memoryBytes("MemTotal")),
            "avai_memory", Long.toString(memoryBytes("MemAvailable"))
        };
        for (String value : params) if (value == null) throw new IllegalStateException("missing capture-context field");
        Map<String, Object> in = new HashMap<>();
        in.put("startcapture_params_STRING_BASIC_ARRAYVALUE_", params);
        command(22, in, "startcapture_result_INT_BASIC_");
        in.clear();
        in.put("beforecapture_params_STRING_BASIC_ARRAYVALUE_", new String[] {
            "capture_algo_list", "[" + algorithms + "]",
            "capture_scene", decision.get("previewdecision_scene_mode"),
            "capture_feature_type", decision.get("previewdecision_feature_type"),
            "burst_shot", "false", "need_aps_process", "true"
        });
        Object before = command(20, in, null).get("beforecapture_result_INT_BASIC_");
        if (!(before instanceof Integer)) throw new IllegalStateException("missing beforeCapture result");
        System.out.println("Capture-context beforeCapture=" + before + "; no capture buffers submitted");
    }

    private void process(String snapshot, String directory, String destination, boolean decisionOnly, boolean stockPipeline, boolean captureContext) throws Exception {
        ApsSdkProbe.timing("process-enter");
        output = Files.createDirectory(Paths.get(destination));
        resultOutput = output;
        snapshotPath = snapshot;
        vendorTags = ApsSdkProbe.importSnapshot(snapshot);
        ApsSdkProbe.timing("snapshot-imported");
        if (rawProcessing) {
            Path manifest = Paths.get(directory).resolve("complete");
            if (Files.size(manifest) > 65536) throw new IllegalArgumentException("oversized RAW manifest");
            if (Files.readAllLines(manifest).contains("operation_mode=32793")) {
                // ApsRawCapture validates the exact inspected night plan and
                // every saved request before any frame reaches APS.
                captureMode = "night";
                decisionOperationMode = 0x8019;
            }
        }
        int sdkVersion = 2;
        String initAlgorithms = ALGORITHM;
        if (stockPipeline) {
            org.json.JSONObject config = ApsSdkProbe.loadStockConfig(output);
            sdkVersion = config.getInt("aps_version");
            if (sdkVersion != 6 || config.getInt("aps_mode") != 1)
                throw new IllegalStateException("unexpected stock APS configuration");
            org.json.JSONArray modes = config.getJSONArray("aps_capture_configs");
            ArrayList<String> enabled = new ArrayList<>();
            CameraCharacteristics snapshotCharacteristics = ApsSdkProbe.readMetadata(Paths.get(snapshot + ".metadata"));
            frontCamera = Integer.valueOf(CameraCharacteristics.LENS_FACING_FRONT)
                .equals(snapshotCharacteristics.get(CameraCharacteristics.LENS_FACING));
            // The photo worker asks for rear SAT decisions; the front camera
            // is a single camera (multicamera mode 0, no zoom target).
            if (frontCamera) rearSatDecision = false;
            // ApsProcessor.onSessionConfigured: camera_id 0 for a rear camera,
            // logic_camera_id its HAL id (Hi-Res: 2, a single back camera).
            hiresCamera = "aiHighPixel".equals(captureMode) && !frontCamera && snapshotCharacteristics.getPhysicalCameraIds().isEmpty();
            if ("aiHighPixel".equals(captureMode) && !hiresCamera && photoRawDirectory != null)
                throw new IllegalArgumentException("Hi-Res photos need the single main camera (HAL camera 2)");
            if (hiresCamera) rearSatDecision = false;
            apsCameraId = frontCamera ? "1" : "0";
            logicCameraId = frontCamera ? "1" : hiresCamera ? "2" : "0";
            for (int i = 0; i < modes.length(); i++) {
                org.json.JSONObject mode = modes.getJSONObject(i);
                if (!captureMode.equals(mode.getString("mode"))) continue;
                org.json.JSONArray cameras = mode.getJSONArray("entity");
                for (int j = 0; j < cameras.length(); j++) {
                    org.json.JSONObject camera = cameras.getJSONObject(j);
                    if (camera.getInt("id") != Integer.parseInt(apsCameraId) || camera.optInt("enable", 1) != 1) continue;
                    java.util.Iterator<String> keys = camera.keys();
                    while (keys.hasNext()) {
                        String key = keys.next();
                        if (key.startsWith("aps_algo_") && camera.getInt(key) != 0) enabled.add(key);
                    }
                }
            }
            if (enabled.isEmpty())
                throw new IllegalStateException("stock " + (frontCamera ? "front " : "rear ") + captureMode + " configuration is empty");
            if (frontCamera) {
                // ApsProcessor.previewDecision/fillMeta for front_main (the
                // switches follow AlgoSwitchConfig, i.e. this camera's list).
                if (!"common".equals(captureMode)) throw new IllegalArgumentException("front camera: Photo only");
                decisionContext.put("sat_open", "0");
                decisionContext.put("camera_type", "front_main");
                decisionContext.put("mode_name", "photo_mode");
                decisionContext.put("upscale_open", enabled.contains("aps_algo_upscale") ? "1" : "0");
                decisionContext.put("mirror_open", enabled.contains("aps_algo_rotate_mirror") ? "1" : "0");
                decisionContext.put("face_restore_enable", enabled.contains("aps_algo_face_restore") ? "1" : "0");
                decisionContext.put("facebase_retouch_enable", enabled.contains("aps_algo_facebase_retouch") ? "1" : "0");
                decisionContext.put("support_faceinfo", enabled.contains("aps_algo_face_info") ? "1" : "0");
                decisionContext.put("is_from_main_menu_app", "true");
                decisionContext.put("is_from_system_camera", "true");
                decisionContext.put("is_from_camera_extension", "false");
                System.out.println("Front decision fields: " + decisionContext);
            }
            if (hiresCamera) {
                // ApsProcessor.previewDecision/fillMeta for HighPixelMode on
                // rear_main (camera_unit_config: high_pixel_mode's camera)
                decisionContext.put("sat_open", "0");
                decisionContext.put("camera_type", "rear_main");
                decisionContext.put("mode_name", "high_pixel_mode");
                decisionContext.put("upscale_open", enabled.contains("aps_algo_upscale") ? "1" : "0");
                decisionContext.put("is_from_main_menu_app", "true");
                decisionContext.put("is_from_system_camera", "true");
                decisionContext.put("is_from_camera_extension", "false");
                System.out.println("Hi-Res decision fields: " + decisionContext + "; algorithms " + enabled);
            }
            if (rearSatDecision) {
                CameraCharacteristics characteristics = ApsSdkProbe.readMetadata(Paths.get(snapshot + ".metadata"));
                if (!Integer.valueOf(CameraCharacteristics.LENS_FACING_BACK).equals(characteristics.get(CameraCharacteristics.LENS_FACING)) ||
                        characteristics.getPhysicalCameraIds().size() < 2)
                    throw new IllegalArgumentException("rear_sat decisions require a rear logical multi-camera snapshot");
                // ApsProcessor.fillMeta supplies these in addition to the
                // previewDecision scalar fields. Keep this inspected subset
                // explicit; it is not the complete stock request-tag map.
                decisionContext.put("sat_open", "1");
                decisionContext.put("camera_type", "rear_sat");
                decisionContext.put("mode_name", "night".equals(captureMode) ? "night_mode"
                    : "aiHighPixel".equals(captureMode) ? "high_pixel_mode" : "photo_mode");
                decisionContext.put("upscale_open", enabled.contains("aps_algo_upscale") ? "1" : "0");
                // Stock ApsProcessor.initAPS supplies these separately from
                // the JNI-library selection. The device decision config gates
                // telephoto Hybrid RAW on isFromMainMenu. Pass the inspected
                // stock context; runtime consumption still needs verification.
                decisionContext.put("is_from_main_menu_app", "true");
                decisionContext.put("is_from_system_camera", "true");
                decisionContext.put("is_from_camera_extension", "false");
                System.out.println("Inspected rear SAT decision fields: " + decisionContext);
            }
            // Match APSClient.algoInit's serialized mInitAlgo array.
            java.util.Collections.sort(enabled);
            if (decisionOnly || rawProcessing) initAlgorithms = enabled.toString().replace('[', ' ').replace(']', ' ');
            Files.write(output.resolve("stock-config.json"), config.toString(2).getBytes(
                java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW);
            System.out.println("APS version=" + sdkVersion + " diagnostic init algorithms=" + initAlgorithms);
        }
        if (rearSatDecision && "preview".equals(Paths.get(directory).getFileName().toString())) {
            // Existing SDK captures save the authoritative operation mode in
            // their parent RAW manifest. Preserve that session context for its
            // previews instead of implicitly initializing APS in mode zero.
            Path manifest = Paths.get(directory).getParent().resolve("complete");
            if (!Files.isRegularFile(manifest) || Files.size(manifest) > 65536)
                throw new IllegalArgumentException("SDK previews require their completed parent capture manifest");
            Map<String, String> session = new HashMap<>();
            for (String line : Files.readAllLines(manifest)) {
                if (line.startsWith("frame=")) break;
                String[] pair = line.split("=", 2);
                if (pair.length != 2 || session.put(pair[0], pair[1]) != null)
                    throw new IllegalArgumentException("invalid SDK parent manifest");
            }
            if (!"5".equals(session.get("version")) || !"32769".equals(session.get("operation_mode")) ||
                !"device@1.1/vendor_qti/0".equals(session.get("camera")) || !"RAW10".equals(session.get("format")))
                throw new IllegalArgumentException("unsupported SDK parent session");
            decisionOperationMode = Integer.parseInt(session.get("operation_mode"));
            Files.copy(manifest, output.resolve("source-session-manifest"));
        }
        ApsSdkProbe.timing("config-ready");
        boolean deferredFrames = decisionOnly && photoRawDirectory != null &&
            "1".equals(System.getenv("APS_SESSION_FIRST")) && "1".equals(System.getenv("APS_OVERLAP_INIT"));
        // Frame import normally loads these metadata JNI entry points too.
        // Metadata-only initialization must establish that dependency itself.
        if (deferredFrames) System.load("/data/local/omarchy-aps/aps-worker-loader.so");
        ArrayList<ApsFrameInput> frames = deferredFrames ? new ArrayList<ApsFrameInput>() : ApsFrameInput.load(directory);
        ApsSdkProbe.timing(deferredFrames ? "initialization-without-images" : "primary-inputs-loaded");
        ApsFrameInput frame = deferredFrames ? null : frames.get(0);
        HandlerThread events = new HandlerThread("omarchy-aps-events");
        events.start();
        Handler handler = new Handler(events.getLooper());
        boolean connected = false, initAttempted = false;
        ArrayList<ApsFrameInput> shortFrames = new ArrayList<>();
        ArrayList<ApsFrameInput> nextFrames = new ArrayList<>(), nextShortFrames = new ArrayList<>();
        ArrayList<ApsFrameInput> liveDecisionFrames = new ArrayList<>();
        boolean idleClosed = false;
        processing: try {
            if (rawProcessing && frame.captureStreams == 2)
                shortFrames = ApsFrameInput.load(Paths.get(directory).resolve("dol").toString());
            ApsRawCapture raw = rawProcessing ? new ApsRawCapture(Paths.get(directory), Paths.get(snapshot + ".vendor.tsv"), frames, shortFrames) : null;
            ApsSdkProbe.timing("inputs-validated");
            if (!decisionOnly && !rawProcessing && (frame.format != 35 || !Integer.valueOf(0).equals(frame.result.get(CaptureResult.JPEG_ORIENTATION))))
                throw new IllegalArgumentException("mirror test requires real still-capture result orientation 0");
            if (!deferredFrames) { width = frame.width; height = frame.height; identity = frame.timestamp; }
            if (!decisionOnly && !rawProcessing) {
                byte[] original = ApsFrameInput.exportPixels(frame.buffer);
                expectedI420 = mirrorI420(original, width, height);
                if (Arrays.equals(original, expectedI420)) throw new IllegalArgumentException("input image cannot distinguish a mirror from passthrough");
                expectedNv21 = nv21(expectedI420, width, height);
            }
            Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.adapter.ApsUtils")
                .getMethod("setFromExtension", boolean.class).invoke(null, true);
            clientType = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.APSClient");
            Class<?> callbackType = Class.forName(clientType.getName() + "$BufferCallback");
            Object callback = Proxy.newProxyInstance(callbackType.getClassLoader(), new Class<?>[] {callbackType}, new InvocationHandler() {
                public Object invoke(Object proxy, Method method, Object[] args) {
                    return callback(proxy, method, args);
                }
            });
            FutureTask<Object> create = new FutureTask<>(new Callable<Object>() {
                public Object call() throws Exception {
                    return clientType.getConstructor(String.class).newInstance("V002.000.000");
                }
            });
            if (!handler.post(create)) throw new IllegalStateException("APS event loop stopped");
            client = create.get(5, TimeUnit.SECONDS);
            ApsSdkProbe.timing("client-created");
            clientType.getMethod("setDataCallback", callbackType).invoke(client, callback);
            transact = clientType.getMethod("transact", int.class, Map.class, Map.class);
            ApsSdkProbe.timing("connect-start");
            int rc = (Integer) clientType.getMethod("connect", int.class).invoke(client, sdkVersion);
            ApsSdkProbe.timing("connect-end");
            if (rc != 0) throw new IllegalStateException("APS connect rejected");
            connected = true;
            ApsFrameInput.registerVendorTable(Paths.get(snapshot + ".vendor.tsv"));
            if (rearSatDecision) {
                // QComPlatformDiff -> CameraCharacteristicsHelper.getLogicalCameraType
                // -> ApsPreviewDecisionParam.mMultiCameraMode. SAT is not the
                // single-camera value 0 used by the original main-lens probe.
                // The standalone ART host has no cameraserver vendor-tag
                // descriptor. Read the genuine typed blob through our bounded
                // metadata reader using the provider's saved numeric tag ID.
                Integer modeTag = null, captureModeTag = null;
                for (String line : Files.readAllLines(Paths.get(snapshot + ".vendor.tsv"))) {
                    String[] fields = line.split("\t", -1);
                    if (fields.length == 3 && "org.codeaurora.qcamera3.logicalCameraType.logical_camera_type".equals(fields[2])) {
                        if (modeTag != null || !"0".equals(fields[1]))
                            throw new IllegalArgumentException("invalid logical camera type vendor tag");
                        modeTag = Integer.parseInt(fields[0]);
                    }
                    if (fields.length == 3 && "com.oplus.camera.mode".equals(fields[2])) {
                        if (captureModeTag != null || !"0".equals(fields[1]))
                            throw new IllegalArgumentException("invalid capture mode vendor tag");
                        captureModeTag = Integer.parseInt(fields[0]);
                    }
                }
                if (modeTag == null) throw new IllegalArgumentException("missing logical camera type vendor tag");
                int[] modes = ApsFrameInput.metadataBytes(Files.readAllBytes(Paths.get(snapshot + ".metadata")), modeTag);
                System.out.println("Actual logical camera type values=" + Arrays.toString(modes));
                if (modes == null || modes.length != 1 || modes[0] != 2)
                    throw new IllegalArgumentException("rear_sat requires actual logical camera type 2");
                decisionCameraMode = modes[0];
                System.out.println("Stock logical camera type from characteristics=" + decisionCameraMode);
                Path modeEvidence = Paths.get(directory).resolve("session-mode");
                if (Files.exists(modeEvidence)) {
                    // This collector configures the inspected SAT night graph,
                    // but submits only preview requests. Keep its operation
                    // mode when asking APS to choose a plan; do not relabel a
                    // common-mode preview or authorize RAW replay from this.
                    String expected = "mode=night_mode\noperation_mode=0x8019\nstreams=sat_night_capture_surfaces\nrequests=preview_only\n";
                    if (!decisionOnly || !"night".equals(captureMode) || captureModeTag == null ||
                        Files.size(modeEvidence) > 256 ||
                        !expected.equals(new String(Files.readAllBytes(modeEvidence), java.nio.charset.StandardCharsets.UTF_8)))
                        throw new IllegalArgumentException("unsupported preview session context");
                    int[] expectedMode = {110, 105, 103, 104, 116, 95, 109, 111, 100, 101, 0};
                    for (String name : new String[] {"session.metadata", "request.metadata"}) {
                        Path path = Paths.get(directory).resolve(name);
                        if (Files.size(path) > 4 * 1024 * 1024 ||
                            !Arrays.equals(expectedMode, ApsFrameInput.metadataBytes(Files.readAllBytes(path), captureModeTag)))
                            throw new IllegalArgumentException("night preview mode does not match saved metadata");
                        Files.copy(path, output.resolve("source-" + name));
                    }
                    decisionOperationMode = 0x8019;
                    Files.copy(modeEvidence, output.resolve("source-session-mode"));
                }
            }
            Map<String, Object> in = new HashMap<>();
            ArrayList<String> initParams = new ArrayList<>(Arrays.asList(new String[] {
                "aps_module", "2", "capture_algo_list", initAlgorithms, "camera_id", apsCameraId,
                // APS keeps the static metadata per logical camera (0 unless set).
                "logic_camera_id", logicCameraId, "capture_mode", captureMode,
                // ApsPreviewAdapterImpl.init supplies these in mParameters,
                // including when it initializes only the capture module.
                "total_memory", Long.toString(memoryBytes("MemTotal")),
                "avai_memory", Long.toString(memoryBytes("MemAvailable"))
            }));
            if (rearSatDecision || frontCamera || hiresCamera) {
                for (String key : new String[] {"is_from_main_menu_app", "is_from_system_camera", "is_from_camera_extension"}) {
                    initParams.add(key); initParams.add(decisionContext.get(key));
                }
            }
            if (decisionOperationMode != null) {
                initParams.add("operation_mode"); initParams.add(decisionOperationMode.toString());
            }
            // ApsProcessor.initAPS for HighPixelMode (stock's Hi-Res): its
            // feature (Hi-Res merge supported here) and the high picture size
            if ("aiHighPixel".equals(captureMode)) {
                initParams.add("camera_feature"); initParams.add("aiHighPixel");
                initParams.add("high_pic_size_enable"); initParams.add("1");
            }
            StringBuilder initEvidence = new StringBuilder();
            for (int i = 0; i < initParams.size(); i += 2)
                initEvidence.append(initParams.get(i)).append('\t').append(initParams.get(i + 1)).append('\n');
            Files.write(output.resolve("init-parameters.tsv"), initEvidence.toString()
                .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW);
            in.put("algoinit_params_STRING_BASIC_ARRAYVALUE_", initParams.toArray(new String[0]));
            in.put("algoinit_vendorTagIds_STRING_BASIC_ARRAYVALUE_", vendorTags);
            in.put("algoinit_staticmetaobj_CAMERAMETADATA_OBJECT_", ApsSdkProbe.readMetadata(Paths.get(snapshot + ".metadata")));
            initAttempted = true;
            command(4, in, "algoinit_result_INT_BASIC_");
            if (decisionOnly) {
                if ("1".equals(System.getenv("APS_DECISION_TRACE"))) enableDecisionTrace();
                boolean sessionFirst = photoRawDirectory != null && "1".equals(System.getenv("APS_SESSION_FIRST"));
                if (deferredFrames) {
                    // Initialize without image buffers. The first decision
                    // still waits for this open HAL session's focused preview.
                    ApsSdkProbe.timing("photo-init-ready");
                    Path rawDirectory = Paths.get(photoRawDirectory);
                    if ("1".equals(System.getenv("APS_PREWARM"))) {
                        Path pending = output.resolve("processor-ready.tmp");
                        Files.write(pending, "version=1\n".getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
                        Files.move(pending, output.resolve("processor-ready"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
                        if (!waitSessionCommand(true)) {
                            if (outputs.get() != 0 || !frames.isEmpty())
                                throw new IllegalStateException("prewarm produced unexpected image input or output");
                            idleClosed = true;
                            break processing; // Run stock teardown and the final callback check.
                        }
                    }
                    waitCaptureMarker(rawDirectory.resolve("decision-preview-ready"), Paths.get(photoRawDirectory + ".abort"));
                    Path previewDirectory = rawDirectory.resolve("decision-preview");
                    Path configured = rawDirectory.resolve("session.metadata"), live = previewDirectory.resolve("session.metadata");
                    if (Files.size(configured) > 4 * 1024 * 1024 || Files.size(live) > 4 * 1024 * 1024 ||
                        !Arrays.equals(Files.readAllBytes(configured), Files.readAllBytes(live)))
                        throw new IllegalArgumentException("focused preview is not from the initialized capture session");
                    liveDecisionFrames = ApsFrameInput.load(previewDirectory.toString());
                    if (!frames.isEmpty() || liveDecisionFrames.size() != 8)
                        throw new IllegalArgumentException("initialization requires no images and decision requires eight focused frames");
                    frames.addAll(liveDecisionFrames); liveDecisionFrames.clear();
                    ApsFrameInput focusedFrame = frames.get(0);
                    if (focusedFrame.format != 35)
                        throw new IllegalArgumentException("unexpected focused preview layout");
                    width = focusedFrame.width; height = focusedFrame.height; identity = focusedFrame.timestamp;
                    ApsSdkProbe.timing("photo-focused-inputs-ready");
                }
                Path decisionOutput = output;
                if (sessionFirst) decisionOutput = Files.createDirectory(output.resolve("live-decision"));
                Path initialOutput = output;
                Map<String, String> decision;
                try {
                    output = decisionOutput;
                    decision = decisions(frames, "");
                } finally { output = initialOutput; }
                if (captureContext) {
                    captureContext(decision, frames.get(frames.size() - 1));
                    decisions(frames, "after-start-");
                }
                if (photoRawDirectory != null) {
                    // Publish only after every decision/request file is closed.
                    Path pending = output.resolve("decision-ready.tmp");
                    Files.write(pending, "version=1\n".getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
                    Files.move(pending, output.resolve("decision-ready"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
                    ApsSdkProbe.timing("photo-decision-ready");
                    Path ready = Paths.get(photoRawDirectory + ".ready"), abort = Paths.get(photoRawDirectory + ".abort");
                    Path expectedRequest = decisionOutput.resolve("decision-request-" + frames.get(frames.size() - 1).number + ".tsv");
                    boolean refresh = "1".equals(System.getenv("APS_REFRESH_DECISION")), refreshed = sessionFirst;
                    if (sessionFirst) {
                        Path response = Paths.get(photoRawDirectory).resolve("refreshed-decision.tmp");
                        Files.write(response, (decisionOutput.resolve("decision-" + frames.get(frames.size() - 1).number + ".tsv") + "\n")
                            .getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
                        Files.move(response, Paths.get(photoRawDirectory).resolve("refreshed-decision"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
                        ApsSdkProbe.timing("photo-live-decision-ready");
                    }
                    long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(30);
                    while (!Files.exists(ready)) {
                        if (Files.exists(abort)) throw new IllegalStateException("photo capture aborted");
                        if (System.nanoTime() >= deadline) throw new IllegalStateException("photo RAW handoff timed out");
                        check();
                        Path previewReady = Paths.get(photoRawDirectory).resolve("decision-preview-ready");
                        if (refresh && !refreshed && Files.exists(previewReady)) {
                            if (Files.size(previewReady) != 10 || !"version=1\n".equals(new String(
                                    Files.readAllBytes(previewReady), java.nio.charset.StandardCharsets.US_ASCII)))
                                throw new IllegalArgumentException("invalid live preview handoff");
                            Path previewDir = Paths.get(photoRawDirectory).resolve("decision-preview");
                            Path session = previewDir.resolve("session.metadata"), configured = Paths.get(photoRawDirectory).resolve("session.metadata");
                            if (Files.size(session) > 4 * 1024 * 1024 || !Arrays.equals(Files.readAllBytes(session), Files.readAllBytes(configured)))
                                throw new IllegalArgumentException("live preview does not belong to configured capture session");
                            liveDecisionFrames = ApsFrameInput.load(previewDir.toString());
                            if (liveDecisionFrames.size() != 8 || liveDecisionFrames.get(0).timestamp <= frames.get(frames.size() - 1).timestamp)
                                throw new IllegalArgumentException("live decision preview is not newer than bootstrap input");
                            Path originalOutput = output;
                            Path liveOutput = Files.createDirectory(output.resolve("live-decision"));
                            try {
                                output = liveOutput;
                                decision = decisions(liveDecisionFrames, "");
                            } finally { output = originalOutput; }
                            int number = liveDecisionFrames.get(liveDecisionFrames.size() - 1).number;
                            expectedRequest = liveOutput.resolve("decision-request-" + number + ".tsv");
                            Path response = Paths.get(photoRawDirectory).resolve("refreshed-decision.tmp");
                            Files.write(response, (liveOutput.resolve("decision-" + number + ".tsv").toString() + "\n")
                                .getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
                            Files.move(response, Paths.get(photoRawDirectory).resolve("refreshed-decision"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
                            refreshed = true;
                            ApsSdkProbe.timing("photo-live-decision-ready");
                        }
                        Thread.sleep(20);
                    }
                    if (refresh && !refreshed) throw new IllegalStateException("RAW arrived without the required live decision");
                    if (Files.exists(abort) || Files.size(ready) != 10 ||
                        !"version=1\n".equals(new String(Files.readAllBytes(ready), java.nio.charset.StandardCharsets.US_ASCII)))
                        throw new IllegalArgumentException("invalid photo RAW handoff");
                    ApsSdkProbe.timing("photo-raw-ready");
                    nextFrames = ApsFrameInput.load(photoRawDirectory);
                    ApsFrameInput capturedFrame = nextFrames.get(0);
                    if (capturedFrame.captureStreams == 2)
                        nextShortFrames = ApsFrameInput.load(Paths.get(photoRawDirectory).resolve("dol").toString());
                    ApsRawCapture captured = new ApsRawCapture(Paths.get(photoRawDirectory), Paths.get(snapshot + ".vendor.tsv"),
                        nextFrames, nextShortFrames);
                    Path request = Paths.get(photoRawDirectory).resolve("capture-decision-request.tsv");
                    if (!ApsRawCapture.expectedDecision(decision, Paths.get(photoRawDirectory)).equals(captured.decision) ||
                        captured.night != "night".equals(captureMode) ||
                        !Files.isRegularFile(Paths.get(photoRawDirectory).resolve("request-decision-fields.tsv")) ||
                        Files.size(request) > 65536 || !Arrays.equals(Files.readAllBytes(request), Files.readAllBytes(expectedRequest)))
                        throw new IllegalArgumentException("RAW capture does not match this worker's decision and request");
                    if (outputs.get() != 0) throw new IllegalStateException("unexpected pixels before RAW submission");
                    inputWidth = capturedFrame.width; inputHeight = capturedFrame.height;
                    expectOutput(captured, capturedFrame);
                    identity = capturedFrame.timestamp;
                    rawProcessing = true;
                    ApsSdkProbe.timing("photo-inputs-validated");
                    processRaw(captured, nextFrames, !pipeline);
                    if (pipeline) {
                        PipelineShot shot = new PipelineShot(1, photoRawDirectory.substring(0, photoRawDirectory.length() - 4), output);
                        shot.own(frames); shot.own(nextFrames); shot.own(nextShortFrames);
                        frames.clear(); nextFrames.clear(); nextShortFrames.clear();
                        shot.captured = captured;
                        int shots = runPipeline(handler, captured, shot, refreshed, sessionFirst);
                        System.out.println("APS controlled session completed captures=" + shots);
                        break processing;
                    }
                    System.out.println("Stock decision and matched RAW processing completed in one APS session");
                    if (refreshed) System.out.println("Fresh decision and RAW capture used the same open HAL session");
                    if (sessionFirst) System.out.println("Capture completed from one HAL session without bootstrap preview");
                    if (livePair || earlyResult || controlledSession) publishCaptureReady(handler);
                    if (livePair) {
                        long lastTimestamp = nextFrames.get(nextFrames.size() - 1).timestamp;
                        processFollowup(snapshot, handler, captured, lastTimestamp,
                            photoRawDirectory.substring(0, photoRawDirectory.length() - 4) + ".next");
                        System.out.println("APS shared-client live pair returned two distinct capture identities with fresh decisions");
                    }
                    if (controlledSession) {
                        // Inputs are no longer referenced by stock at the checked
                        // result boundary. Keep no per-shot AHB owners in this loop.
                        for (ApsFrameInput input : frames) input.close();
                        frames.clear(); nextFrames.clear(); nextShortFrames.clear();
                        long lastTimestamp = captured.inputs.get(captured.inputs.size() - 1).timestamp;
                        int shot = 1;
                        while (waitSessionCommand()) {
                            ++shot;
                            lastTimestamp = processFollowup(snapshot, handler, captured, lastTimestamp,
                                photoRawDirectory.substring(0, photoRawDirectory.length() - 4) + ".shot-" + shot);
                        }
                        System.out.println("APS controlled session completed captures=" + shot);
                    }
                }
            } else if (rawProcessing) {
                processRaw(raw, frames);
                if (nextRawDirectory != null) {
                    // Drain callbacks already queued on the client's event loop
                    // before changing capture identity and output destination.
                    FutureTask<Void> barrier = new FutureTask<>(new Callable<Void>() {
                        public Void call() { return null; }
                    });
                    if (!handler.post(barrier)) throw new IllegalStateException("APS event loop stopped");
                    barrier.get(5, TimeUnit.SECONDS);
                    check();
                    if (outputs.get() != 1) throw new IllegalStateException("pair replay requires one output per capture");
                    ApsSdkProbe.timing("next-inputs-start");
                    nextFrames = ApsFrameInput.load(nextRawDirectory);
                    ApsFrameInput nextFrame = nextFrames.get(0);
                    if (nextFrame.captureStreams == 2)
                        nextShortFrames = ApsFrameInput.load(Paths.get(nextRawDirectory).resolve("dol").toString());
                    ApsRawCapture next = new ApsRawCapture(Paths.get(nextRawDirectory), Paths.get(snapshot + ".vendor.tsv"),
                        nextFrames, nextShortFrames);
                    if (next.night != raw.night || next.telephoto != raw.telephoto || next.aiHd || raw.aiHd ||
                        !next.algorithms.equals(raw.algorithms) || nextFrame.width != width || nextFrame.height != height ||
                        nextFrame.timestamp == identity)
                        throw new IllegalArgumentException("pair replay requires distinct compatible non-AI captures");
                    output = Files.createDirectory(output.resolve("next"));
                    identity = nextFrame.timestamp;
                    outputs.set(0); candidates.set(0); callbacks.set(0);
                    completed = new CountDownLatch(1);
                    ApsSdkProbe.timing("next-inputs-ready");
                    processRaw(next, nextFrames);
                    if (outputs.get() != 1) throw new IllegalStateException("pair replay requires one output per capture");
                    System.out.println("APS shared-client pair returned two distinct capture identities");
                }
            } else {
                // resultinfo_algoInterface_init_done belongs to APS's preview
                // pipeline notification. Capture-only init does not emit it.
                // Subsequent commands use APS's own ordered command queue.
                check();
                int[] layout = ApsFrameInput.yuvLayout(frame.buffer);
                System.out.println("APS input layout=" + Arrays.toString(layout));
                String[] params = {
                    "aps_module", "2", "capture_mode", "common", "camera_id", "0", "logic_camera_id", "0",
                    "capture_algo_list", ALGORITHM, "identity", Long.toString(frame.timestamp),
                    "mirror_open", "1", "mirror_enable", "1", "orientation", "0",
                    "time_stamp", Long.toString(frame.timestamp), "frameNumber", Integer.toString(frame.number),
                    "mergeNumber", "1", "captureStreamNumber", "1", "image_role", "0", "physical_id", "0",
                    "capture_frame_count", "1", "capture_request_num", "1", "meta_index", "1",
                    "capture_scene", "0", "capture_feature_type", "0", "burst_shot", "false",
                    "avai_memory", Long.toString(memoryBytes("MemAvailable")),
                    "total_memory", Long.toString(memoryBytes("MemTotal")),
                    "image_format", "35", "output_format", "35", "is_reprocess_frame", "false",
                    "buffer_input_width", Integer.toString(frame.width), "buffer_input_height", Integer.toString(frame.height),
                    "buffer_input_stride", Integer.toString(layout[2]), "buffer_input_scanline", Integer.toString(layout[3]),
                    "output_width", Integer.toString(frame.width), "output_height", Integer.toString(frame.height)
                };
                in.clear();
                in.put("startcapture_params_STRING_BASIC_ARRAYVALUE_", params);
                command(22, in, "startcapture_result_INT_BASIC_");
                if (stockPipeline) {
                    in.clear();
                    in.put("beforecapture_params_STRING_BASIC_ARRAYVALUE_", new String[] {
                        "capture_algo_list", "[" + ALGORITHM + "]", "capture_scene", "0",
                        "capture_feature_type", "0", "burst_shot", "false", "need_aps_process", "true"
                    });
                    // ProducerImpl.beforeCapture discards this result. Preserve
                    // it as evidence; do not confuse it with verified pixels.
                    Object before = command(20, in, null).get("beforecapture_result_INT_BASIC_");
                    if (!(before instanceof Integer)) throw new IllegalStateException("missing beforeCapture result");
                    System.out.println("Stock beforeCapture returned " + before + "; output still requires exact verification");
                }
                Class<?> imageBufferType = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.adapter.ApsResult$ImageBuffer");
                Object imageBuffer = imageBufferType.getConstructor(ImageReader.class, Image.class, HardwareBuffer.class,
                    long.class, int.class, String.class, String.class, int.class).newInstance(null, null, frame.buffer,
                        frame.timestamp, 0, null, null, 35);
                // Keep one Java owner until APS is destroyed, even if a native release
                // callback decrements the image wrapper's own reference meanwhile.
                imageBufferType.getMethod("addHardwareBufferRef").invoke(imageBuffer);
                in.clear();
                in.put("addframebuff_params_STRING_BASIC_ARRAYVALUE_", params);
                in.put("addframebuff_imagebufferobj_IMAGEBUFFER_OBJECT_", imageBuffer);
                in.put("addframebuff_hardwarebufferobj_HARDWAREBUFFER_OBJECT_", frame.buffer);
                in.put("addframebuff_logicmetaobj_CAMERAMETADATA_OBJECT_", frame.result);
                command(6, in, "addframebuff_result_INT_BASIC_");
                in.clear();
                in.put("processimages_params_STRING_BASIC_ARRAYVALUE_", params);
                // Code 7 returns the queued image memory estimate (MiB), not a
                // zero-only status. The stock Java wrapper ignores that value.
                // Require a nonnegative estimate and independently verify pixels.
                Object queued = command(7, in, null).get("processimages_result_INT_BASIC_");
                if (!(queued instanceof Integer) || ((Integer) queued) < 0)
                    throw new IllegalStateException("APS failed to queue image processing");
                if (!completed.await(10, TimeUnit.SECONDS)) throw new IllegalStateException("APS output callback timed out");
                check();
                if (outputs.get() == 0) throw new IllegalStateException("APS returned no pixels");
            }
        } finally {
            try {
                if (connected) {
                    try {
                        if (initAttempted) {
                            Map<String, Object> in = new HashMap<>(), out = new HashMap<>();
                            if (captureContext || (rawProcessing && outputs.get() == 0)) {
                                // APS 6 clear dispatches camApsCancelProcess.
                                // This probe opened a shutter context without
                                // supplying image buffers, so cancel it first.
                                int cleared = (Integer) transact.invoke(client, 15, in, out);
                                System.out.println("APS cancel capture context transport=" + cleared);
                                if (cleared != 0) throw new IllegalStateException("APS capture cancellation rejected");
                                out.clear();
                            }
                            in.put("unint_params_STRING_BASIC_ARRAYVALUE_", new String[] {"aps_module", "2", "capture_algo_list", initAlgorithms});
                            ApsSdkProbe.timing("uninit-start");
                            int rc = (Integer) transact.invoke(client, 5, in, out);
                            ApsSdkProbe.timing("uninit-end");
                            System.out.println("APS uninit transport=" + rc + " result=" + out);
                            if (rc != 0 || !Integer.valueOf(0).equals(out.get("unint_result_INT_BASIC_")))
                                throw new IllegalStateException("APS uninit failed");
                        }
                    } finally {
                        ApsSdkProbe.timing("destroy-start");
                        int rc = (Integer) clientType.getMethod("destroy", int.class).invoke(client, sdkVersion);
                        ApsSdkProbe.timing("destroy-end");
                        System.out.println("APS destroy=" + rc);
                        if (rc != 0) throw new IllegalStateException("APS destroy failed");
                    }
                }
            } finally {
                events.quitSafely();
                try { events.join(3000); }
                finally {
                    for (ApsFrameInput input : frames) input.close();
                    for (ApsFrameInput input : shortFrames) input.close();
                    for (ApsFrameInput input : nextFrames) input.close();
                    for (ApsFrameInput input : nextShortFrames) input.close();
                    for (ApsFrameInput input : liveDecisionFrames) input.close();
                    for (ApsFrameInput input : followupInputs) input.close();
                    for (ApsFrameInput input : pipelineInputs) input.close();
                }
                if (events.isAlive()) throw new IllegalStateException("APS event loop did not stop");
                ApsSdkProbe.timing("inputs-closed");
            }
        }
        check();
        if (idleClosed) {
            System.out.println("APS prewarm closed without capture");
            System.out.println("APS controlled session completed captures=0");
            return;
        }
        if (rawProcessing) {
            Files.write(output.resolve("output-unvalidated"), ("aps_version=" + sdkVersion +
                "\nwidth=" + width + "\nheight=" + height + "\ntimestamp=" + identity +
                "\nverified=structure_only\ncapture_plan_parity=unverified\nquality_parity=unverified\n")
                .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW);
            System.out.println("RAW transaction returned pixels; stock quality parity remains UNVERIFIED.");
            return;
        }
        if (decisionOnly) {
            System.out.println("APS decision responses saved for inspection; no capture-plan or HDR validation claimed.");
            return;
        }
        Files.write(output.resolve("complete"), ("aps_version=" + sdkVersion + "\nalgorithm=" + ALGORITHM + "\nwidth=" + width +
            "\nheight=" + height + "\ntimestamp=" + identity + "\nverified=exact_horizontal_mirror\n")
            .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
        System.out.println("Stock APS " + sdkVersion + " mirror processing PASS; HDR/night/SR and quality parity remain untested.");
    }

    private static void requireMarker(Path marker) throws Exception {
        if (Files.size(marker) != 10 || !"version=1\n".equals(new String(Files.readAllBytes(marker),
                java.nio.charset.StandardCharsets.US_ASCII)))
            throw new IllegalArgumentException("invalid photo marker: " + marker);
    }

    private void waitCaptureMarker(Path marker, Path nextAbort) throws Exception {
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(30);
        while (!Files.exists(marker)) {
            if (Files.exists(Paths.get(photoRawDirectory + ".abort")) || Files.exists(nextAbort))
                throw new IllegalStateException("live pair aborted");
            check();
            if (System.nanoTime() >= deadline) throw new IllegalStateException("live pair handoff timed out: " + marker);
            Thread.sleep(20);
        }
        if (Files.exists(Paths.get(photoRawDirectory + ".abort")) || Files.exists(nextAbort))
            throw new IllegalStateException("live pair aborted");
        requireMarker(marker);
    }

    private void publishCaptureReady(Handler handler) throws Exception {
        FutureTask<Void> barrier = new FutureTask<>(new Callable<Void>() {
            public Void call() { return null; }
        });
        if (!handler.post(barrier)) throw new IllegalStateException("APS event loop stopped");
        barrier.get(5, TimeUnit.SECONDS);
        check();
        if (outputs.get() != 1) throw new IllegalStateException("live pair requires one output per capture");
        // Stock ApsCaptureAdapterImpl closes the category's app reference
        // after addFrameBuff; return 2 adds a separate retained reference.
        // For the observed return-0 path, wait for the final output as well,
        // close that wrapper reference, then release our independent AHB owner.
        // Other return paths remain owned until destroy pending validation.
        if (rawWrappers.size() != rawAddResults.size() || rawWrappers.size() != rawWrapperInputs.size())
            throw new IllegalStateException("incomplete input ownership records");
        StringBuilder refs = new StringBuilder("wrapper\tadded\tstock_refs_before\tstock_refs_after\town_hardware_refs\tclosed\n");
        for (int i = 0; i < rawWrappers.size(); ++i) {
            Object wrapper = rawWrappers.get(i);
            java.lang.reflect.Field ref = wrapper.getClass().getDeclaredField("mRef");
            java.lang.reflect.Field hardware = wrapper.getClass().getDeclaredField("mHardwareBufferRef");
            ref.setAccessible(true); hardware.setAccessible(true);
            int count = ((AtomicInteger) ref.get(wrapper)).get();
            int own = ((AtomicInteger) hardware.get(wrapper)).get();
            if (count < 0 || own != 1) throw new IllegalStateException("unexpected input wrapper ownership");
            ApsFrameInput input = rawWrapperInputs.get(i);
            int added = rawAddResults.get(i);
            if (added == 0 && input.buffer != null) {
                if (count != 1) throw new IllegalStateException("unexpected app-owned input reference count");
                wrapper.getClass().getMethod("close").invoke(wrapper);
                if (((AtomicInteger) ref.get(wrapper)).get() != 0)
                    throw new IllegalStateException("input wrapper did not release its app reference");
                input.close();
            }
            refs.append(i).append('\t').append(added).append('\t').append(count).append('\t')
                .append(((AtomicInteger) ref.get(wrapper)).get()).append('\t').append(own).append('\t')
                .append(input.buffer == null ? 1 : 0).append('\n');
        }
        Files.write(output.resolve("input-wrapper-refs.tsv"), refs.toString().getBytes(java.nio.charset.StandardCharsets.US_ASCII),
            StandardOpenOption.CREATE_NEW);
        if (controlledSession) {
            for (int i = 0; i < rawWrappers.size(); ++i)
                if (rawAddResults.get(i) != 0 || rawWrapperInputs.get(i).buffer != null)
                    throw new IllegalStateException("controlled session cannot recycle retained stock inputs");
            rawWrappers.clear(); rawWrapperInputs.clear(); rawAddResults.clear();
        }
        Path pending = output.resolve("capture-ready.tmp");
        Files.write(pending, "version=1\n".getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
        Files.move(pending, output.resolve("capture-ready"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
        ApsSdkProbe.timing("photo-capture-ready");
    }

    private boolean waitSessionCommand() throws Exception {
        return waitSessionCommand(false);
    }

    // Idle decisions (fast shutter): while the preview idles the collector
    // sends its newest frames as <job>.idle/request-K; the decision goes back
    // as response-K, so the preview (and the next shot) already carries the
    // stock state. Requests come one at a time; the first is request-1.
    private int idleNext = 1;

    private boolean serviceIdleDecision() throws Exception {
        if (photoRawDirectory == null || !"1".equals(System.getenv("APS_FAST_SHUTTER"))) return false;
        String base = photoRawDirectory.substring(0, photoRawDirectory.length() - 4);
        Path idle = Paths.get(base + ".idle"), ready = idle.resolve("request-" + idleNext + ".ready");
        if (!Files.exists(ready)) return false;
        requireMarker(ready);
        Path request = idle.resolve("request-" + idleNext);
        Path configured = Paths.get(photoRawDirectory).resolve("session.metadata"), live = request.resolve("session.metadata");
        if (Files.size(configured) > 4 * 1024 * 1024 || Files.size(live) > 4 * 1024 * 1024 ||
            !Arrays.equals(Files.readAllBytes(configured), Files.readAllBytes(live)))
            throw new IllegalArgumentException("idle decision frames are not from the open capture session");
        Path carried = request.resolve("carried-decision.tsv");
        if (Files.exists(carried) && (Files.size(carried) > 65536 ||
                !ApsRawCapture.issued.contains(new String(Files.readAllBytes(carried), java.nio.charset.StandardCharsets.UTF_8))))
            throw new IllegalArgumentException("idle preview carries a decision this worker never issued");
        ArrayList<ApsFrameInput> frames = ApsFrameInput.load(request.toString());
        Path previous = output;
        try {
            output = Files.createDirectory(idle.resolve("output-" + idleNext));
            ApsSdkProbe.timing("idle-decision-start");
            decisions(frames, "");
            int number = frames.get(frames.size() - 1).number;
            Path response = idle.resolve("response-" + idleNext + ".tmp");
            Files.write(response, (output.resolve("decision-" + number + ".tsv") + "\n")
                .getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
            Files.move(response, idle.resolve("response-" + idleNext), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
            ApsSdkProbe.timing("idle-decision-ready");
        } finally {
            output = previous;
            for (ApsFrameInput frame : frames) frame.close();
        }
        ++idleNext;
        return true;
    }

    private boolean waitSessionCommand(boolean startup) throws Exception {
        // The app's resident session (APS_PIPELINE) waits as long as it is open.
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(pipeline ? 6 * 3600 : 90);
        Path next = output.resolve(startup ? "startup-capture" : "session-next"),
             stop = output.resolve(startup ? "startup-close" : "session-close");
        while (true) {
            check();
            if (serviceIdleDecision()) continue;
            if (Files.exists(Paths.get(photoRawDirectory + ".abort")))
                throw new IllegalStateException("controlled session aborted");
            boolean advancing = Files.exists(next), closing = Files.exists(stop);
            if (advancing && closing) throw new IllegalStateException("conflicting session commands");
            if (advancing || closing) { requireMarker(advancing ? next : stop); return advancing; }
            if (System.nanoTime() >= deadline) throw new IllegalStateException("session command timed out");
            Thread.sleep(20);
        }
    }

    private final class PipelineShot {
        final int number;
        final String stem;
        final Path destination;
        final ArrayList<ApsFrameInput> owned = new ArrayList<>();
        ApsRawCapture captured;
        ArrayList<ApsFrameInput> inputs;
        Map<String, String> decision;
        Path expectedRequest;

        PipelineShot(int number, String stem, Path destination) {
            this.number = number; this.stem = stem; this.destination = destination;
        }
        void own(ArrayList<ApsFrameInput> list) { owned.addAll(list); pipelineInputs.addAll(list); }
        void release() { for (ApsFrameInput input : owned) input.close(); owned.clear(); }
    }

    // One event loop for the rest of a controlled session: the processing
    // shot's result, the next shot's live decision and its RAW handoff, and
    // the close command after the last result. Same checks as processFollowup.
    // Live zoom stays within the session's lens and capture graph: ultrawide
    // 0.6-1x, main 1-3x, telephoto 3-60x, AI-HD 60-120x (as the collector).
    private static int zoomBand(float zoom) { return zoom < 1 ? 3 : zoom < 3 ? 0 : zoom < 60 ? 1 : 2; }

    private int runPipeline(Handler handler, ApsRawCapture first, PipelineShot processing,
                            boolean refreshed, boolean sessionFirst) throws Exception {
        String base = processing.stem;
        java.util.ArrayDeque<PipelineShot> queue = new java.util.ArrayDeque<>();
        PipelineShot deciding = null;
        int next = 2, finished = 0;
        long lastTimestamp = first.inputs.get(first.inputs.size() - 1).timestamp;
        long idleSince = System.nanoTime();
        while (true) {
            check();
            if (Files.exists(Paths.get(photoRawDirectory + ".abort")))
                throw new IllegalStateException("controlled session aborted");
            boolean progress = serviceIdleDecision();
            if (processing != null && completed.getCount() == 0) {
                check();
                output = processing.destination;
                publishCaptureReady(handler);
                processing.release();
                if (++finished == 1) {
                    System.out.println("Stock decision and matched RAW processing completed in one APS session");
                    if (refreshed) System.out.println("Fresh decision and RAW capture used the same open HAL session");
                    if (sessionFirst) System.out.println("Capture completed from one HAL session without bootstrap preview");
                }
                processing = null; progress = true;
            }
            String stem = base + ".shot-" + next;
            Path rawDirectory = Paths.get(stem + ".raw");
            if (deciding == null && Files.exists(rawDirectory.resolve("decision-preview-ready"))) {
                ApsSdkProbe.timing("followup-wait-start");
                requireMarker(rawDirectory.resolve("decision-preview-ready"));
                requireMarker(rawDirectory.resolve("session-first"));
                Path preview = rawDirectory.resolve("decision-preview");
                Path configured = rawDirectory.resolve("session.metadata"), live = preview.resolve("session.metadata");
                if (Files.size(configured) > 4 * 1024 * 1024 || Files.size(live) > 4 * 1024 * 1024 ||
                    !Arrays.equals(Files.readAllBytes(configured), Files.readAllBytes(live)))
                    throw new IllegalArgumentException("follow-up preview does not belong to its capture session");
                deciding = new PipelineShot(next, stem, Files.createDirectory(Paths.get(stem + ".processed")));
                ArrayList<ApsFrameInput> previews = ApsFrameInput.load(preview.toString());
                deciding.own(previews);
                if (previews.size() != 8 || previews.get(0).timestamp <= lastTimestamp)
                    throw new IllegalArgumentException("follow-up preview is not newer than the previous capture");
                Path initial = output;
                output = Files.createDirectory(deciding.destination.resolve("live-decision"));
                try { deciding.decision = decisions(previews, ""); }
                finally { output = initial; }
                int number = previews.get(previews.size() - 1).number;
                deciding.expectedRequest = deciding.destination.resolve("live-decision/decision-request-" + number + ".tsv");
                Path response = rawDirectory.resolve("refreshed-decision.tmp");
                Files.write(response, (deciding.destination.resolve("live-decision/decision-" + number + ".tsv") + "\n")
                    .getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
                Files.move(response, rawDirectory.resolve("refreshed-decision"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
                ApsSdkProbe.timing("followup-decision-ready");
                progress = true;
            }
            if (deciding != null && Files.exists(Paths.get(deciding.stem + ".raw.ready"))) {
                requireMarker(Paths.get(deciding.stem + ".raw.ready"));
                Path directory = Paths.get(deciding.stem + ".raw");
                ArrayList<ApsFrameInput> inputs = ApsFrameInput.load(directory.toString());
                deciding.own(inputs);
                ApsFrameInput firstInput = inputs.get(0);
                ArrayList<ApsFrameInput> shorts = new ArrayList<>();
                if (firstInput.captureStreams == 2) {
                    shorts = ApsFrameInput.load(directory.resolve("dol").toString());
                    deciding.own(shorts);
                }
                ApsRawCapture captured = new ApsRawCapture(directory, Paths.get(snapshotPath + ".vendor.tsv"), inputs, shorts);
                Path request = directory.resolve("capture-decision-request.tsv");
                // A rear session across all zooms (APS_ANY_LENS) changes lens with zoom.
                boolean lensFree = ApsRawCapture.anyLens() && !first.front && !first.night;
                if (!ApsRawCapture.expectedDecision(deciding.decision, directory).equals(captured.decision) ||
                    captured.night != first.night || captured.front != first.front ||
                    (!lensFree && (captured.telephoto != first.telephoto || captured.aiHd != first.aiHd ||
                        zoomBand(captured.zoom) != zoomBand(first.zoom))) ||
                    firstInput.timestamp <= lastTimestamp || !sameOutput(captured, firstInput) ||
                    !Files.isRegularFile(directory.resolve("request-decision-fields.tsv")) ||
                    Files.size(request) > 65536 || !Arrays.equals(Files.readAllBytes(request), Files.readAllBytes(deciding.expectedRequest)))
                    throw new IllegalArgumentException("follow-up RAW does not match its fresh decision and session");
                deciding.captured = captured; deciding.inputs = inputs;
                lastTimestamp = inputs.get(inputs.size() - 1).timestamp;
                ApsSdkProbe.timing("followup-inputs-ready");
                queue.add(deciding); deciding = null; ++next; progress = true;
            }
            if (processing == null && !queue.isEmpty()) {
                processing = queue.poll();
                output = processing.destination;
                outputs.set(0); candidates.set(0); callbacks.set(0);
                completed = new CountDownLatch(1);
                identity = processing.inputs.get(0).timestamp; rawProcessing = true;
                expectOutput(processing.captured, processing.inputs.get(0));
                processRaw(processing.captured, processing.inputs, false);
                progress = true;
            }
            if (processing == null && queue.isEmpty() && deciding == null) {
                Path close = Paths.get((next == 2 ? base : base + ".shot-" + (next - 1)) + ".processed").resolve("session-close");
                if (Files.exists(close)) { requireMarker(close); return next - 1; }
            }
            if (progress) idleSince = System.nanoTime();
            else if (System.nanoTime() - idleSince > TimeUnit.SECONDS.toNanos(processing != null ? 30 : 6 * 3600))
                throw new IllegalStateException(processing != null ? "APS RAW output callback timed out" : "session command timed out");
            else Thread.sleep(5);
        }
    }

    private long processFollowup(String snapshot, Handler handler, ApsRawCapture previous, long previousLastTimestamp,
                                 String stem) throws Exception {
        Path rawDirectory = Paths.get(stem + ".raw"), abort = Paths.get(stem + ".raw.abort");
        Path preview = rawDirectory.resolve("decision-preview");
        ApsSdkProbe.timing("followup-wait-start");
        waitCaptureMarker(rawDirectory.resolve("decision-preview-ready"), abort);
        requireMarker(rawDirectory.resolve("session-first"));
        Path configured = rawDirectory.resolve("session.metadata"), live = preview.resolve("session.metadata");
        if (Files.size(configured) > 4 * 1024 * 1024 || Files.size(live) > 4 * 1024 * 1024 ||
            !Arrays.equals(Files.readAllBytes(configured), Files.readAllBytes(live)))
            throw new IllegalArgumentException("follow-up preview does not belong to its capture session");
        ArrayList<ApsFrameInput> previews = ApsFrameInput.load(preview.toString());
        followupInputs.addAll(previews);
        if (previews.size() != 8 || previews.get(0).timestamp <= previousLastTimestamp)
            throw new IllegalArgumentException("follow-up preview is not newer than the previous capture");
        // The first output and its queued callbacks have already been checked
        // by publishCaptureReady. Late pixels still fail their identity check.
        outputs.set(0); candidates.set(0); callbacks.set(0);
        completed = new CountDownLatch(1);
        rawProcessing = false;
        Path destination = Files.createDirectory(Paths.get(stem + ".processed"));
        output = Files.createDirectory(destination.resolve("live-decision"));
        Map<String, String> decision;
        try { decision = decisions(previews, ""); }
        finally { output = destination; }
        int number = previews.get(previews.size() - 1).number;
        Path expectedRequest = destination.resolve("live-decision/decision-request-" + number + ".tsv");
        Path response = rawDirectory.resolve("refreshed-decision.tmp");
        Files.write(response, (destination.resolve("live-decision/decision-" + number + ".tsv") + "\n")
            .getBytes(java.nio.charset.StandardCharsets.US_ASCII), StandardOpenOption.CREATE_NEW);
        Files.move(response, rawDirectory.resolve("refreshed-decision"), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
        ApsSdkProbe.timing("followup-decision-ready");
        waitCaptureMarker(Paths.get(stem + ".raw.ready"), abort);
        ArrayList<ApsFrameInput> inputs = ApsFrameInput.load(rawDirectory.toString());
        followupInputs.addAll(inputs);
        ApsFrameInput first = inputs.get(0);
        ArrayList<ApsFrameInput> shorts = new ArrayList<>();
        if (first.captureStreams == 2) {
            shorts = ApsFrameInput.load(rawDirectory.resolve("dol").toString());
            followupInputs.addAll(shorts);
        }
        ApsRawCapture captured = new ApsRawCapture(rawDirectory, Paths.get(snapshot + ".vendor.tsv"), inputs, shorts);
        Path request = rawDirectory.resolve("capture-decision-request.tsv");
        boolean lensFree = ApsRawCapture.anyLens() && !previous.front && !previous.night;
        if (!ApsRawCapture.expectedDecision(decision, rawDirectory).equals(captured.decision) ||
            captured.night != previous.night || captured.front != previous.front ||
            (!lensFree && (captured.telephoto != previous.telephoto || captured.aiHd != previous.aiHd ||
                captured.zoom != previous.zoom)) ||
            first.timestamp <= previousLastTimestamp || !sameOutput(captured, first) ||
            !Files.isRegularFile(rawDirectory.resolve("request-decision-fields.tsv")) ||
            Files.size(request) > 65536 || !Arrays.equals(Files.readAllBytes(request), Files.readAllBytes(expectedRequest)))
            throw new IllegalArgumentException("follow-up RAW does not match its fresh decision and session");
        if (outputs.get() != 0) throw new IllegalStateException("unexpected pixels before follow-up submission");
        identity = first.timestamp; rawProcessing = true;
        expectOutput(captured, first);
        ApsSdkProbe.timing("followup-inputs-ready");
        processRaw(captured, inputs);
        publishCaptureReady(handler);
        long latest = inputs.get(inputs.size() - 1).timestamp;
        if (controlledSession) {
            for (ApsFrameInput input : followupInputs) input.close();
            followupInputs.clear();
        }
        return latest;
    }

    private void processRaw(ApsRawCapture raw, ArrayList<ApsFrameInput> frames) throws Exception {
        processRaw(raw, frames, true);
    }

    private void processRaw(ApsRawCapture raw, ArrayList<ApsFrameInput> frames, boolean await) throws Exception {
        resultOutput = output;
        if ("1".equals(System.getenv("APS_RAW_DUMP"))) {
            String[] registry = (String[]) clientType.getMethod("getCaptureDumpAlgoNames", int.class).invoke(client, 1);
            ArrayList<Integer> ids = new ArrayList<>();
            for (String wanted : new String[] {"algo_unpack_mipi_raw", "algo_turbo_hdr", "algo_raw2yuv",
                    "algo_post_proc", "algo_cfr", "algo_mask_refine"}) {
                Integer id = null;
                for (String entry : registry) {
                    String[] pair = entry.split(":", 2);
                    if (pair.length == 2 && wanted.equals(pair[1])) {
                        if (id != null) throw new IllegalStateException("duplicate dump algorithm " + wanted);
                        id = Integer.parseInt(pair[0]);
                    }
                }
                if (id == null) throw new IllegalStateException("missing dump algorithm " + wanted);
                ids.add(id);
            }
            int[] flags = new int[ids.size()];
            for (int i = 0; i < flags.length; ++i) flags[i] = ids.get(i);
            int rc = (Integer) clientType.getMethod("setCaptureDumpAlgoValues", int.class, int[].class)
                .invoke(client, 1, flags);
            if (rc != 0) throw new IllegalStateException("stock dump command rejected");
            System.out.println("Stock capture intermediate dump IDs=" + Arrays.toString(flags));
            // APS 6 dispatches sub-algorithms (IDs above 1000) in its capture
            // pipeline. Their dump mask is distinct from the main-algo mask.
            String[] subRegistry = (String[]) clientType.getMethod("getCaptureDumpAlgoNames", int.class).invoke(client, 2);
            System.out.println("Stock sub-algorithm dump registry=" + Arrays.toString(subRegistry));
            ids.clear();
            for (String entry : subRegistry) {
                String[] pair = entry.split(":", 2);
                if (pair.length != 2) throw new IllegalStateException("invalid sub-algorithm dump entry");
                String name = pair[1].toLowerCase(java.util.Locale.ROOT);
                int id = Integer.parseInt(pair[0]);
                // Mixing 1000- and 2000-series IDs in one stock command moves
                // the whole mask to category 3. Keep the category-2 stages here.
                if (id > 1000 && id < 2000 && (name.contains("turbo") || name.contains("ipe") ||
                        name.contains("cfr") || name.contains("mask") || name.contains("unpack") ||
                        (raw.hybridRaw && name.equals("hybridraw")))) ids.add(id);
            }
            if (ids.isEmpty()) throw new IllegalStateException("no matching stock sub-algorithm dumps");
            flags = new int[ids.size()];
            for (int i = 0; i < flags.length; ++i) flags[i] = ids.get(i);
            rc = (Integer) clientType.getMethod("setCaptureDumpAlgoValues", int.class, int[].class).invoke(client, 2, flags);
            if (rc != 0) throw new IllegalStateException("stock sub-algorithm dump command rejected");
            System.out.println("Stock capture sub-algorithm dump IDs=" + Arrays.toString(flags));
        }
        Map<String, String> params = raw.parameters(frames.get(0), memoryBytes("MemAvailable"), memoryBytes("MemTotal"));
        if (jpegOutput) {
            // CameraRequestTag defaults output_format to 0 for ordinary photos.
            // Request the SDK's byte[] JPEG callback instead of a hardware blob.
            params.put("output_format", "0");
            params.put("jpeg_callback_hardware_buf", "false");
        }
        StringBuilder evidence = new StringBuilder();
        for (Map.Entry<String, String> entry : params.entrySet())
            evidence.append(entry.getKey()).append('\t').append(entry.getValue()).append('\n');
        Files.write(output.resolve("processing-parameters.tsv"), evidence.toString()
            .getBytes(java.nio.charset.StandardCharsets.UTF_8), StandardOpenOption.CREATE_NEW);
        Map<String, Object> in = new HashMap<>();
        in.put("startcapture_params_STRING_BASIC_ARRAYVALUE_", ApsRawCapture.pairs(params));
        command(22, in, "startcapture_result_INT_BASIC_");
        in.clear();
        ArrayList<String> beforeParams = new ArrayList<>(Arrays.asList(new String[] {
            "capture_algo_list", "[" + raw.processingAlgorithms() + "]", "capture_scene", raw.get("scene_mode"),
            "capture_feature_type", raw.get("feature_type"), "burst_shot", "false", "need_aps_process", "true"
        }));
        if (raw.aiHd) {
            beforeParams.add("aiHd_sdsr_enable"); beforeParams.add("1");
            // The result checks count AI-HD's evidence for these shots.
            System.out.println("APS_AIHD_SHOT");
        }
        in.put("beforecapture_params_STRING_BASIC_ARRAYVALUE_", beforeParams.toArray(new String[0]));
        Object before = command(20, in, null).get("beforecapture_result_INT_BASIC_");
        if (!(before instanceof Integer)) throw new IllegalStateException("missing beforeCapture result");
        System.out.println("RAW beforeCapture=" + before + "; no quality validation implied");
        Class<?> imageBufferType = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.adapter.ApsResult$ImageBuffer");
        // Stock onPictureMetaStart keeps the first shutter timestamp as the
        // merge identity. addFrameBuff replaces identity with each timestamp;
        // processImages uses the original group identity after all inputs.
        for (ApsFrameInput frame : raw.inputs) {
            Map<String, String> perFrame = new java.util.LinkedHashMap<>(params);
            perFrame.put("identity", Long.toString(frame.timestamp));
            perFrame.put("time_stamp", Long.toString(frame.timestamp));
            perFrame.put("frameNumber", Integer.toString(frame.number));
            perFrame.put("hdr_type", Integer.toString(frame.exposureType));
            perFrame.putAll(raw.frameParameters(frame));
            Object wrapper = imageBufferType.getConstructor(ImageReader.class, Image.class, HardwareBuffer.class,
                long.class, int.class, String.class, String.class, int.class).newInstance(null, null, frame.buffer,
                    frame.timestamp, 0, null, null, frame.format);
            imageBufferType.getMethod("addHardwareBufferRef").invoke(wrapper);
            if (livePair || earlyResult || controlledSession) { rawWrappers.add(wrapper); rawWrapperInputs.add(frame); }
            in.clear();
            in.put("addframebuff_params_STRING_BASIC_ARRAYVALUE_", ApsRawCapture.pairs(perFrame));
            in.put("addframebuff_imagebufferobj_IMAGEBUFFER_OBJECT_", wrapper);
            in.put("addframebuff_hardwarebufferobj_HARDWAREBUFFER_OBJECT_", frame.buffer);
            in.put("addframebuff_logicmetaobj_CAMERAMETADATA_OBJECT_", frame.result);
            String physicalId = raw.telephoto ? "3" : "0";
            if (frame.physical.containsKey(physicalId))
                in.put("addframebuff_physicalmetaobj_CAMERAMETADATA_OBJECT_", frame.physical.get(physicalId));
            Object added = command(6, in, null).get("addframebuff_result_INT_BASIC_");
            // SDK: 1 means detach ImageReader image, 2 means retain wrapper.
            // This diagnostic owns independent HardwareBuffers until destroy.
            if (!(added instanceof Integer) || (Integer)added < 0 || (Integer)added > 2)
                throw new IllegalStateException("APS rejected RAW input: " + added);
            if (livePair || earlyResult || controlledSession) rawAddResults.add((Integer) added);
        }
        in.clear();
        in.put("processimages_params_STRING_BASIC_ARRAYVALUE_", ApsRawCapture.pairs(params));
        if (raw.aiHd) {
            byte[] tele = ApsRawCapture.aiHdScalar(raw.zoom), downscale = ApsRawCapture.aiHdScalar(16.0f);
            // Exact APSClientWrapper buildKey + byte[] suffix, independently
            // of the capture-algorithm list selected by the stock decision.
            in.put("processimages_aihd.telephoto_BYTE_BASIC_ARRAY_", tele);
            in.put("processimages_aihd.downscale_BYTE_BASIC_ARRAY_", downscale);
            Files.write(output.resolve("aihd.telephoto.bin"), tele, StandardOpenOption.CREATE_NEW);
            Files.write(output.resolve("aihd.downscale.bin"), downscale, StandardOpenOption.CREATE_NEW);
            System.out.println("AI-HD diagnostic objects supplied; execution and quality remain unverified");
        }
        Object queued = command(7, in, null).get("processimages_result_INT_BASIC_");
        if (!(queued instanceof Integer) || (Integer)queued < 0)
            throw new IllegalStateException("APS failed to queue RAW processing");
        if (!await) return;
        if (!completed.await(30, TimeUnit.SECONDS)) throw new IllegalStateException("APS RAW output callback timed out");
        check();
        if (outputs.get() == 0) throw new IllegalStateException("APS returned no RAW processing pixels");
    }
}

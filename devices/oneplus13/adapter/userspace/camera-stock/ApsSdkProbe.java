// SPDX-License-Identifier: MIT
package org.omarchy.camera;

import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.HardwareBuffer;
import android.os.Parcel;

/** Runs the genuine stock Java/JNI client. Does not claim image processing. */
public final class ApsSdkProbe {
    private static final long timingOrigin = System.nanoTime();

    // Process-local monotonic timings. These include diagnostic I/O and are
    // not shutter latency; ART startup before main needs an outer measurement.
    static synchronized void timing(String stage) {
        // Same CLOCK_BOOTTIME domain as APS_HAL_TIMING, so overlap between
        // the separate capture and processing processes can be measured.
        long bootTime = android.os.SystemClock.elapsedRealtimeNanos();
        System.out.println("APS_TIMING\t" + stage + "\t" + (System.nanoTime() - timingOrigin));
        System.out.println("APS_BOOTTIME\t" + stage + "\t" + bootTime);
    }

    private static native HardwareBuffer allocateTestBuffer(boolean yuv);
    private static native void verifyTestBuffer(HardwareBuffer buffer);
    private static native void awaitOdnnShutdown(int expectedUnloads);
    // Same-firmware diagnostic transport, not a portable serialization format.
    // AOSP frameworks/av/camera/CameraMetadata.cpp documents the blob + offset
    // layout. Native readFromParcel validates and copies the metadata.
    // APS_TEST_LUX=N (lab only): every metadata the worker reads reports lux
    // index N (AECLuxIndex, statsaec.AecLux, rawhdr.isp.luxindex), so APS
    // plans as in a darker or brighter room (Hi-Res's dim-light plan).
    private static void testLux(byte[] raw) {
        String value = System.getenv("APS_TEST_LUX");
        if (value == null || value.isEmpty()) return;
        float lux = Float.parseFloat(value);
        ByteBuffer b = ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN);
        int count = b.getInt(12), entries = b.getInt(20);
        for (int i = 0; i < count; i++) {
            int at = entries + i * 16, tag = b.getInt(at), n = b.getInt(at + 4);
            boolean luxTag = tag == 0x80040015 || tag == 0x80e50000 || tag == 0x8117017a;
            if (luxTag && n == 1 && raw[at + 12] == 2) b.putFloat(at + 8, lux);
        }
    }

    static Object readNativeMetadata(Path file) throws Exception {
        long size = Files.size(file);
        if (size < 48 || size > 4 * 1024 * 1024 || size % 8 != 0) {
            throw new IllegalArgumentException("invalid metadata size: " + file);
        }
        byte[] raw = Files.readAllBytes(file);
        if (raw.length != size || ByteBuffer.wrap(raw).order(ByteOrder.LITTLE_ENDIAN).getInt() != size) {
            throw new IllegalArgumentException("metadata size changed or header mismatch");
        }
        testLux(raw);
        ByteBuffer wire = ByteBuffer.allocate(raw.length + 20).order(ByteOrder.LITTLE_ENDIAN);
        wire.putInt(raw.length + 8).putInt(0).put(raw).putLong(0).putInt(0);
        Parcel parcel = Parcel.obtain();
        Class<?> type = Class.forName("android.hardware.camera2.impl.CameraMetadataNative");
        Object nativeMetadata = type.getConstructor().newInstance();
        try {
            parcel.unmarshall(wire.array(), 0, wire.capacity());
            parcel.setDataPosition(0);
            type.getMethod("readFromParcel", Parcel.class).invoke(nativeMetadata, parcel);
            return nativeMetadata;
        } catch (Throwable failure) {
            closeNativeMetadata(nativeMetadata);
            throw failure;
        } finally {
            parcel.recycle();
        }
    }

    static void closeNativeMetadata(Object value) throws Exception {
        Method close = value.getClass().getDeclaredMethod("close");
        close.setAccessible(true);
        close.invoke(value);
    }

    static CameraCharacteristics readMetadata(Path file) throws Exception {
        Object nativeMetadata = readNativeMetadata(file);
        try {
            CameraCharacteristics result = (CameraCharacteristics) CameraCharacteristics.class
                .getConstructor(nativeMetadata.getClass()).newInstance(nativeMetadata);
            if (result.get(CameraCharacteristics.SENSOR_INFO_PIXEL_ARRAY_SIZE) == null) {
                throw new IllegalStateException("imported camera has no pixel dimensions");
            }
            return result;
        } finally {
            // CameraCharacteristics moves the buffer; close is safe after that move.
            closeNativeMetadata(nativeMetadata);
        }
    }

    static String[] importSnapshot(String prefix) throws Exception {
        int logicalCameras = 0;
        HashSet<String> physicalIds = new HashSet<>();
        for (String line : Files.readAllLines(Paths.get(prefix + ".complete"))) {
            if (line.startsWith("camera=")) {
                if (++logicalCameras != 1 || line.length() == "camera=".length()) {
                    throw new IllegalArgumentException("invalid logical camera manifest");
                }
                CameraCharacteristics camera = readMetadata(Paths.get(prefix + ".metadata"));
                System.out.println(line + " pixels=" + camera.get(CameraCharacteristics.SENSOR_INFO_PIXEL_ARRAY_SIZE));
                android.hardware.camera2.params.StreamConfigurationMap streams =
                    camera.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP);
                if (streams != null) for (int format : new int[] {32, 37, 38}) {
                    if (streams.isOutputSupportedFor(format))
                        System.out.println("RAW format " + format + " outputs=" + Arrays.toString(streams.getOutputSizes(format)));
                }
            } else if (line.startsWith("physical=")) {
                String id = line.substring("physical=".length());
                if (!id.matches("[0-9]+") || !physicalIds.add(id)) {
                    throw new IllegalArgumentException("invalid or duplicate physical ID");
                }
                CameraCharacteristics camera = readMetadata(Paths.get(prefix + ".physical-" + id + ".metadata"));
                System.out.println(line + " pixels=" + camera.get(CameraCharacteristics.SENSOR_INFO_PIXEL_ARRAY_SIZE));
            } else {
                throw new IllegalArgumentException("unknown snapshot manifest entry");
            }
        }
        if (logicalCameras != 1) throw new IllegalArgumentException("incomplete snapshot manifest");
        HashSet<String> names = new HashSet<>();
        ArrayList<String> tags = new ArrayList<>();
        for (String line : Files.readAllLines(Paths.get(prefix + ".aps-tags.tsv"))) {
            String[] fields = line.split("\t", -1);
            if (fields.length != 2 || fields[0].isEmpty() || !names.add(fields[0])) {
                throw new IllegalArgumentException("invalid or duplicate APS tag name");
            }
            Integer.parseInt(fields[1]);
            tags.add(fields[0]);
            tags.add(fields[1]);
        }
        if (names.isEmpty()) throw new IllegalStateException("empty APS tag map");
        System.out.println("Metadata import PASS; APS vendor tags=" + names.size());
        return tags.toArray(new String[0]);
    }

    private static void print(Map<String, Object> values) {
        for (Map.Entry<String, Object> entry : values.entrySet()) {
            Object value = entry.getValue();
            System.out.println(entry.getKey() + "=" +
                (value instanceof Object[] ? Arrays.deepToString((Object[]) value) : value));
        }
    }

    public static void main(String[] args) throws Exception {
        timing("main-enter");
        // app_process's default uncaught handler expects Android system_server.
        // Print failures locally and use a reliable nonzero diagnostic exit.
        Throwable failure = null;
        try {
            run(args);
        } catch (Throwable error) {
            failure = error;
        }
        timing("run-return");
        try {
            String await = System.getenv("APS_AWAIT_ODNN");
            if (await != null) {
                System.load("/data/local/omarchy-aps/aps-worker-loader.so");
                timing("odnn-shutdown-start");
                awaitOdnnShutdown(Integer.parseInt(await));
                timing("odnn-shutdown-end");
            }
        } catch (Throwable error) {
            if (failure == null) failure = error;
            else failure.addSuppressed(error);
        }
        if (failure != null) {
            failure.printStackTrace(System.err);
            System.exit(1);
        }
        System.out.println("APS SDK diagnostic complete");
        timing("main-complete");
    }

    static org.json.JSONObject loadStockConfig(Path temporaryParent) throws Exception {
        org.json.JSONObject config = new org.json.JSONObject(decodeStockConfig(temporaryParent, "oplus_camera_algo_switch_config"));
        System.out.println("Stock configuration: APS version=" + config.getInt("aps_version") +
            " mode=" + config.getInt("aps_mode") + " capture modes=" +
            config.getJSONArray("aps_capture_configs").length());
        return config;
    }

    private static String decodeStockConfig(Path temporaryParent, String name) throws Exception {
        Class<?> utils = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.adapter.ApsUtils");
        utils.getMethod("setFromExtension", boolean.class).invoke(null, true);
        Class<?> helper = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.update.UpdateHelper");
        // The stock decoder requires getValidConfigData -> getConfigString
        // on its stack. Supply only the file context that this method uses.
        final Path files = Files.createTempDirectory(temporaryParent, "aps-config-");
        android.content.Context context = new android.content.ContextWrapper(null) {
            @Override public java.io.File getFilesDir() { return files.toFile(); }
        };
        String decoded;
        try {
            decoded = (String) helper.getMethod("getValidConfigData", android.content.Context.class, String.class)
                .invoke(null, context, "/odm/etc/camera/config/" + name);
        } finally {
            Files.delete(files);
        }
        return decoded;
    }

    private static void run(String[] args) throws Exception {
        if (args.length == 4 && "--aihd-object-probe".equals(args[0])) {
            // Execute only the extracted app's small parameter structs. Their
            // layout must be observed, not guessed from obfuscated decompilation.
            Path apk = Paths.get(args[1]);
            float zoom = Float.parseFloat(args[2]);
            if (!Files.isRegularFile(apk) || !Float.isFinite(zoom) || zoom < 60 || zoom > 120)
                throw new IllegalArgumentException("AI-HD object probe requires a stock APK and zoom 60..120");
            Path destination = Files.createDirectory(Paths.get(args[3]));
            ClassLoader loader = new dalvik.system.PathClassLoader(apk.toString(), ApsSdkProbe.class.getClassLoader());
            String[] names = {"y6.a$b", "y6.a$a"};
            String[] keys = {"aihd.telephoto", "aihd.downscale"};
            float[] values = {zoom, 16.0f};
            for (int i = 0; i < names.length; ++i) {
                Class<?> type = Class.forName(names[i], true, loader);
                Object value = type.getConstructor().newInstance();
                java.lang.reflect.Field scalar = null;
                for (java.lang.reflect.Field field : type.getDeclaredFields()) {
                    if ("lu.a$c".equals(field.getType().getName())) {
                        if (scalar != null) throw new IllegalStateException("ambiguous stock AI-HD scalar");
                        scalar = field;
                    }
                }
                if (scalar == null) throw new IllegalStateException("missing stock AI-HD scalar");
                scalar.setAccessible(true);
                ByteBuffer buffer = (ByteBuffer) type.getMethod("b").invoke(value);
                byte[] before = buffer.array().clone();
                Object member = scalar.get(value);
                member.getClass().getMethod("d", float.class).invoke(member, values[i]);
                byte[] after = ((ByteBuffer) type.getMethod("b").invoke(value)).array().clone();
                if (Arrays.equals(before, after)) throw new IllegalStateException("stock AI-HD setter changed no bytes");
                if (!Arrays.equals(after, ApsRawCapture.aiHdScalar(values[i])))
                    throw new IllegalStateException("replay AI-HD serialization differs from actual stock object");
                Files.write(destination.resolve(keys[i] + ".default.bin"), before, java.nio.file.StandardOpenOption.CREATE_NEW);
                Files.write(destination.resolve(keys[i] + ".bin"), after, java.nio.file.StandardOpenOption.CREATE_NEW);
                System.out.println(keys[i] + " class=" + names[i] + " scalar=" + values[i] +
                    " bytes=" + after.length + " default=" + Arrays.toString(before) + " value=" + Arrays.toString(after));
            }
            Files.write(destination.resolve("complete"), ("zoom=" + zoom + "\ndownscale=16.0\n").getBytes(java.nio.charset.StandardCharsets.UTF_8),
                java.nio.file.StandardOpenOption.CREATE_NEW);
            return;
        }
        if (args.length == 3 && "--decision-config".equals(args[0])) {
            String name = args[1];
            // oplus_camera_config: the camera unit's own settings (Hi-Res's
            // picture sizes among them); its file has no .json suffix.
            if (!"oplus_preview_decision_params".equals(name) &&
                !"oplus_camera_preview_decision_config".equals(name) &&
                !"oplus_camera_algo_traversal_config".equals(name) && !"oplus_camera_config".equals(name))
                throw new IllegalArgumentException("unsupported decision configuration");
            Path destination = Paths.get(args[2]);
            if (Files.exists(destination)) throw new IllegalArgumentException("output already exists");
            String decoded = decodeStockConfig(destination.toAbsolutePath().getParent(),
                "oplus_camera_config".equals(name) ? name : name + ".json");
            Object value = new org.json.JSONTokener(decoded).nextValue();
            String normalized;
            if (value instanceof org.json.JSONObject)
                normalized = ((org.json.JSONObject) value).toString(2);
            else if (value instanceof org.json.JSONArray)
                normalized = ((org.json.JSONArray) value).toString(2);
            else throw new IllegalStateException("stock decision configuration is not a JSON container");
            Files.write(destination, normalized.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                java.nio.file.StandardOpenOption.CREATE_NEW);
            System.out.println("Saved decoded stock decision configuration: " + name);
            return;
        }
        if (args.length == 4 && "--process-raw".equals(args[0])) {
            ApsProcessProbe.runRaw(args[1], args[2], args[3]);
            return;
        }
        if (args.length == 5 && "--process-raw-pair".equals(args[0])) {
            ApsProcessProbe.runRawPair(args[1], args[2], args[3], args[4]);
            return;
        }
        if (args.length == 6 && "--photo-worker".equals(args[0])) {
            ApsProcessProbe.runPhotoWorker(args[1], args[2], args[3], args[4], args[5]);
            return;
        }
        if (args.length == 4 && "--process-v6".equals(args[0])) {
            ApsProcessProbe.run(args[1], args[2], args[3]);
            return;
        }
        if (args.length == 4 && "--process-legacy".equals(args[0])) {
            ApsProcessProbe.runLegacy(args[1], args[2], args[3]);
            return;
        }
        if (args.length == 2 && ("--config".equals(args[0]) || "--device-config".equals(args[0]))) {
            Path destination = Paths.get(args[1]);
            if (Files.exists(destination)) throw new IllegalArgumentException("output already exists");
            String config = "--config".equals(args[0]) ?
                loadStockConfig(destination.toAbsolutePath().getParent()).toString(2) :
                new org.json.JSONArray(decodeStockConfig(destination.toAbsolutePath().getParent(), "oplus_camera_config")).toString(2);
            Files.write(destination, config.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                java.nio.file.StandardOpenOption.CREATE_NEW);
            return;
        }
        if (args.length == 4 && "--decision".equals(args[0])) {
            ApsProcessProbe.runDecision(args[1], args[2], args[3]);
            return;
        }
        if ((args.length == 5 || args.length == 6) && "--decision-mode".equals(args[0])) {
            if (args.length == 6 && !"rear_sat".equals(args[5]))
                throw new IllegalArgumentException("unsupported decision camera context");
            ApsProcessProbe.runDecisionMode(args[1], args[2], args[3], args[4], args.length == 6);
            return;
        }
        if (args.length == 4 && "--capture-context".equals(args[0])) {
            ApsProcessProbe.runCaptureContext(args[1], args[2], args[3]);
            return;
        }
        if (args.length == 4 && "--process".equals(args[0])) {
            ApsProcessProbe.run(args[1], args[2], args[3]);
            return;
        }
        if (args.length == 2 && "--frames".equals(args[0])) {
            ApsFrameInput.validate(args[1]);
            return;
        }
        if (args.length == 1 && "--buffers".equals(args[0])) {
            System.load("/data/local/omarchy-aps/aps-worker-loader.so");
            for (boolean yuv : new boolean[] { false, true }) {
                try (HardwareBuffer buffer = allocateTestBuffer(yuv)) {
                    if (buffer == null || buffer.getWidth() != 64 || buffer.getHeight() != 48 ||
                        buffer.getLayers() != 1 || buffer.getFormat() != (yuv ? 35 : 1)) {
                        throw new IllegalStateException("Java HardwareBuffer description mismatch");
                    }
                    verifyTestBuffer(buffer);
                    System.out.println("HardwareBuffer " + (yuv ? "YUV420" : "RGBA") +
                        " vendor → Java → vendor pixel verification PASS");
                }
            }
            return;
        }
        if (args.length == 2 && "--metadata".equals(args[0])) {
            importSnapshot(args[1]);
            return;
        }
        boolean init = args.length == 3 && "--init".equals(args[0]);
        if (!init && (args.length != 1 ||
                !("--lifecycle".equals(args[0]) || "--inventory".equals(args[0])))) {
            throw new IllegalArgumentException("expected --lifecycle, --inventory, --buffers, --frames DIRECTORY, --metadata PREFIX, --config NEW_FILE, --init PREFIX ALGORITHM, or --process/--process-legacy/--decision PREFIX FRAMES NEW_OUTPUT");
        }
        Class<?> utils = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.adapter.ApsUtils");
        utils.getMethod("setFromExtension", boolean.class).invoke(null, true);
        Class<?> type = Class.forName("com.oplus.ocs.camera.consumer.apsAdapter.APSClient");
        Object client = type.getConstructor(String.class).newInstance("V002.000.000");
        int connected = (Integer) type.getMethod("connect", int.class).invoke(client, 2);
        System.out.println("SDK connect=" + connected);
        if (connected != 0) throw new IllegalStateException("APS connect failed");
        try {
            Method transact = type.getMethod("transact", int.class, Map.class, Map.class);
            Map<String, Object> in = new HashMap<>(), out = new HashMap<>();
            int rc = (Integer) transact.invoke(client, 23, in, out);
            print(out);
            if (rc != 0 || !"V001.000.000".equals(out.get("getapsversion_result_STRING_BASIC_"))) {
                throw new IllegalStateException("unexpected APS command protocol");
            }
            if ("--inventory".equals(args[0])) {
                for (int which = 0; which < 2; ++which) {
                    in.put("getdumpalgolist_params_INT_BASIC_", which);
                    out.clear();
                    rc = (Integer) transact.invoke(client, 24, in, out);
                    System.out.println(which == 0 ? "Preview registry:" : "Capture registry:");
                    print(out);
                    Object entries = out.get("getdumpalgolist_result_STRING_BASIC_ARRAYVALUE_");
                    if (rc != 0 || !(entries instanceof String[]) || ((String[]) entries).length == 0) {
                        throw new IllegalStateException("empty APS inventory");
                    }
                    System.out.println("Registry entries=" + ((String[]) entries).length);
                }
            }
            if (init) {
                if (!args[2].startsWith("aps_algo_")) {
                    throw new IllegalArgumentException("capture names require aps_algo_ prefix; registry labels alone select no node");
                }
                // Validate the requested registry entry before submitting any init.
                in.put("getdumpalgolist_params_INT_BASIC_", 1);
                out.clear();
                rc = (Integer) transact.invoke(client, 24, in, out);
                Object entries = out.get("getdumpalgolist_result_STRING_BASIC_ARRAYVALUE_");
                boolean registered = false;
                if (entries instanceof String[]) {
                    for (String entry : (String[]) entries) {
                        // The registry encodes entries as "16:algo_rotate_mirror".
                        int colon = entry.indexOf(':');
                        if (colon > 0 && entry.substring(colon + 1).equals(args[2].substring(4))) registered = true;
                    }
                }
                if (rc != 0 || !registered) {
                    throw new IllegalArgumentException("not a registered capture algorithm: " + args[2]);
                }
                String[] tags = importSnapshot(args[1]);
                CameraCharacteristics staticMetadata = readMetadata(Paths.get(args[1] + ".metadata"));
                // This is the fallback method used by the genuine JNI after its
                // optional legacy CameraMetadataNativeWrapper class lookup fails.
                long pointer = (Long) type.getMethod("getMetadataPtr", Object.class).invoke(null, staticMetadata);
                if (pointer == 0) throw new IllegalStateException("SDK could not extract native metadata");
                System.out.println("SDK native metadata access verified");
                in.clear();
                out.clear();
                in.put("algoinit_params_STRING_BASIC_ARRAYVALUE_", new String[] {
                    "aps_module", "2", "capture_algo_list", args[2], "camera_id", "0", "capture_mode", "common"
                });
                in.put("algoinit_vendorTagIds_STRING_BASIC_ARRAYVALUE_", tags);
                in.put("algoinit_staticmetaobj_CAMERAMETADATA_OBJECT_", staticMetadata);
                try {
                    rc = (Integer) transact.invoke(client, 4, in, out);
                    print(out);
                    if (rc != 0 || !Integer.valueOf(0).equals(out.get("algoinit_result_INT_BASIC_"))) {
                        throw new IllegalStateException("APS rejected capture init");
                    }
                } finally {
                    in.clear();
                    out.clear();
                    in.put("unint_params_STRING_BASIC_ARRAYVALUE_", new String[] {
                        "aps_module", "2", "capture_algo_list", args[2]
                    });
                    rc = (Integer) transact.invoke(client, 5, in, out);
                    print(out);
                    if (rc != 0 || !Integer.valueOf(0).equals(out.get("unint_result_INT_BASIC_"))) {
                        throw new IllegalStateException("APS rejected capture uninit");
                    }
                }
            }
        } finally {
            int rc = (Integer) type.getMethod("destroy", int.class).invoke(client, 2);
            System.out.println("SDK destroy=" + rc);
            if (rc != 0) throw new IllegalStateException("APS destroy failed");
        }
        System.out.println(init ? "SDK init/uninit commands accepted; no image processed." :
            "SDK lifecycle PASS; image processing has not been tested.");
    }
}

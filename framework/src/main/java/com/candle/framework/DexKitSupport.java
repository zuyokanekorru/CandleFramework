package com.candle.framework;
import org.luckypray.dexkit.DexKitBridge;
import org.luckypray.dexkit.util.NativeReflect;
/** DexKit is loaded on request in the selected child, with explicit resource lifetime. */
public final class DexKitSupport {
    private static boolean loaded;
    private DexKitSupport() {}
    private static synchronized void ensureLoaded() {
        if (!loaded) {
            bind(DexKitBridge.class); bind(NativeReflect.class);
            loaded = true;
        }
    }
    private static void bind(Class<?> owner) {
        java.util.List<String> names = new java.util.ArrayList<>(), signatures = new java.util.ArrayList<>();
        for (java.lang.reflect.Method method : owner.getDeclaredMethods()) {
            if (!java.lang.reflect.Modifier.isNative(method.getModifiers())) continue;
            names.add(method.getName());
            StringBuilder sig = new StringBuilder("(");
            for (Class<?> parameter : method.getParameterTypes()) sig.append(descriptor(parameter));
            sig.append(')').append(descriptor(method.getReturnType())); signatures.add(sig.toString());
        }
        NativeBridge.loadDexKitNative(owner, names.toArray(new String[0]), signatures.toArray(new String[0]));
    }
    private static String descriptor(Class<?> type) {
        if (type.isArray()) return type.getName().replace('.', '/');
        if (!type.isPrimitive()) return "L" + type.getName().replace('.', '/') + ";";
        if (type == void.class) return "V"; if (type == boolean.class) return "Z";
        if (type == byte.class) return "B"; if (type == char.class) return "C";
        if (type == short.class) return "S"; if (type == int.class) return "I";
        if (type == long.class) return "J"; if (type == float.class) return "F"; return "D";
    }
    /** Uses DEX file paths by default; avoids depending on ART's private DexFile memory layout. */
    public static synchronized DexKitBridge open(ClassLoader targetClassLoader) {
        if (targetClassLoader == null) throw new IllegalArgumentException("targetClassLoader required");
        ensureLoaded();
        DexKitBridge bridge = DexKitBridge.create(targetClassLoader, false);
        bridge.setThreadNum(2); bridge.setMaxConcurrentQueries(1); return bridge;
    }
    public static synchronized DexKitBridge openApk(String apk) {
        if (apk == null) throw new IllegalArgumentException("apk required");
        ensureLoaded();
        DexKitBridge bridge = DexKitBridge.create(apk);
        bridge.setThreadNum(2); bridge.setMaxConcurrentQueries(1); return bridge;
    }
    /** Compatibility overload; the framework now contains the DexKit API and matching native library. */
    public static Object open(ClassLoader ignored, ClassLoader targetClassLoader) { return open(targetClassLoader); }
    public static void close(Object bridge) throws Exception { if (bridge != null) ((AutoCloseable) bridge).close(); }
}

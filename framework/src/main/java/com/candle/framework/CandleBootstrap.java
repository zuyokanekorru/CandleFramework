package com.candle.framework;
import android.util.Log;
import java.lang.reflect.Method;
/** Called after AndroidRuntime.startReg has registered the framework JNI methods. */
public final class CandleBootstrap {
    private static boolean initialized;
    private CandleBootstrap() {}
    public static boolean hasModules() { return ModuleRegistry.hasModules(); }
    public static synchronized void initialize() {
        if (initialized) return;
        initialized = true;
        if (!ModuleRegistry.hasModules()) return;
        if (!NativeBridge.initializeNative()) { logError("ART initialization failed; modules disabled", null); return; }
        if (ModuleRegistry.hasApplicationTargets()) ApplicationBindHook.install();
        if (ModuleRegistry.hasSystemServerTarget()) SystemServerHook.install();
    }
    static void deoptimizeNamed(Class<?> type, String name) {
        for (Method method : type.getDeclaredMethods()) if (method.getName().equals(name)) {
            if (!HookBridge.deoptimize(method)) logError("Could not deoptimize dispatch caller " + method, null);
        }
    }
    static void logError(String message, Throwable error) {
        try { Log.e("CandleFramework", message, error); }
        catch (Throwable ignored) { System.err.println("CandleFramework: " + message + ": " + error); }
    }
}

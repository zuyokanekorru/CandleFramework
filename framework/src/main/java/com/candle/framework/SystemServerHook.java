package com.candle.framework;
import java.lang.reflect.Method;
final class SystemServerHook {
    private SystemServerHook() {}
    static void install() {
        HookHandle installed = null;
        try {
            Class<?> runtime = Class.forName("com.android.internal.os.RuntimeInit");
            Method target = runtime.getDeclaredMethod("findStaticMain", String.class, String[].class, ClassLoader.class);
            installed = HookBridge.hook(target, call -> {
                Object result = call.invokeOriginal();
                if ("com.android.server.SystemServer".equals(call.args[0])) {
                    try { ModuleRegistry.dispatch(new ProcessInfo("system_server", "system_server", (ClassLoader) call.args[2], true)); }
                    catch (Throwable error) { CandleBootstrap.logError("System-server module dispatch failed", error); }
                }
                return result;
            });
            CandleBootstrap.deoptimizeNamed(runtime, "applicationInit");
        } catch (Throwable error) {
            if (installed != null) installed.close();
            CandleBootstrap.logError("System-server dispatch disabled", error);
        }
    }
}

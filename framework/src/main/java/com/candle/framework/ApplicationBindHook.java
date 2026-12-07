package com.candle.framework;
import android.content.pm.ApplicationInfo;
import android.os.Process;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.List;
/** Delivers the target loader before Application construction, attach, Providers and onCreate. */
final class ApplicationBindHook {
    private static final ThreadLocal<Binding> BINDING = new ThreadLocal<>();
    private static Field appInfo, info, processName, restrictedBackup;
    private static Method getClassLoader;
    private static final class Binding {
        Object bindData; String pkg, process; boolean delivered;
    }
    private ApplicationBindHook() {}
    static void install() {
        List<HookHandle> installed = new ArrayList<>();
        try {
            Class<?> thread = Class.forName("android.app.ActivityThread");
            Class<?> data = Class.forName("android.app.ActivityThread$AppBindData");
            Class<?> apk = Class.forName("android.app.LoadedApk");
            appInfo = field(data, "appInfo"); info = field(data, "info");
            processName = field(data, "processName"); restrictedBackup = field(data, "restrictedBackupMode");
            getClassLoader = apk.getDeclaredMethod("getClassLoader"); getClassLoader.setAccessible(true);
            int count = 0;
            for (Method method : apk.getDeclaredMethods()) if (method.getName().equals("makeApplicationInner")) {
                installed.add(HookBridge.hook(method, ApplicationBindHook::makeApplication)); count++;
            }
            if (count == 0) throw new NoSuchMethodException("LoadedApk.makeApplicationInner");
            Method bind = thread.getDeclaredMethod("handleBindApplication", data);
            installed.add(HookBridge.hook(bind, ApplicationBindHook::bind));
            // The original handleBindApplication can have an AOT-inlined makeApplicationInner call.
            if (!HookBridge.deoptimize(bind)) throw new IllegalStateException("cannot deoptimize handleBindApplication");
            CandleBootstrap.deoptimizeNamed(apk, "makeApplicationInner");
        } catch (Throwable error) {
            for (HookHandle handle : installed) handle.close();
            CandleBootstrap.logError("Application dispatch disabled", error);
        }
    }
    private static Field field(Class<?> type, String name) throws Exception {
        Field field = type.getDeclaredField(name); field.setAccessible(true); return field;
    }
    private static Object bind(HookBridge.Call call) throws Throwable {
        Binding previous = BINDING.get();
        try {
            try {
                Object data = call.args[1];
                ApplicationInfo ai = (ApplicationInfo) appInfo.get(data);
                String name = (String) processName.get(data);
                if (name == null && ai != null) name = ai.processName;
                int uid = Process.myUid() % 100000;
                if (ai != null && uid < 90000 && !restrictedBackup.getBoolean(data) &&
                    ModuleRegistry.matchesApplication(ai.packageName, name)) {
                    Binding current = new Binding(); current.pkg = ai.packageName;
                    current.process = name == null ? ai.processName : name;
                    // handleBindApplication assigns data.info later; keep the live bind data instead.
                    current.bindData = data; BINDING.set(current);
                } else BINDING.remove();
            } catch (Throwable error) { BINDING.remove(); CandleBootstrap.logError("Cannot prepare application dispatch", error); }
            return call.invokeOriginal();
        } finally { if (previous == null) BINDING.remove(); else BINDING.set(previous); }
    }
    private static Object makeApplication(HookBridge.Call call) throws Throwable {
        Binding current = BINDING.get();
        if (current != null && !current.delivered) {
            try {
                Object loadedApk = info.get(current.bindData);
                if (loadedApk != null && call.args[0] == loadedApk) {
                    current.delivered = true;
                    ClassLoader loader = (ClassLoader) getClassLoader.invoke(loadedApk);
                    if (loader != null) ModuleRegistry.dispatch(new ProcessInfo(current.pkg, current.process, loader, false));
                }
            } catch (Throwable error) { CandleBootstrap.logError("Application module dispatch failed", error); }
        }
        return call.invokeOriginal();
    }
}

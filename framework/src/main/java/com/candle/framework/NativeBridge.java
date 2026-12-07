package com.candle.framework;
import java.lang.reflect.Executable;
import java.lang.reflect.Method;
final class NativeBridge {
    private NativeBridge() {}
    static native boolean initializeNative();
    static native boolean loadModuleNative(String id, String pkg, String process, ClassLoader loader, boolean server);
    static native Object invokeModuleCallbackNative(long token, HookBridge.Call call) throws Throwable;
    static native Method hookNative(Executable target, Object owner, Method callback);
    static native boolean deoptimizeNative(Executable target);
    static native boolean trustLoaderNative(ClassLoader loader);
    static native void loadDexKitNative(Class<?> owner, String[] names, String[] signatures);
}

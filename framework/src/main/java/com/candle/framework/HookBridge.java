package com.candle.framework;
import java.lang.reflect.Executable;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.HashMap;
import java.util.Map;
/** Process-local LSPlant API. A target has one callback; duplicate active registrations are rejected. */
public final class HookBridge {
    private static final Map<Executable, HookHandle> HOOKS = new HashMap<>();
    private static final Method DISPATCH;
    static {
        try { DISPATCH = HookHandle.class.getDeclaredMethod("callback", Object[].class); }
        catch (ReflectiveOperationException e) { throw new ExceptionInInitializerError(e); }
    }
    private HookBridge() {}
    @FunctionalInterface public interface Callback { Object invoke(Call call) throws Throwable; }
    public static final class Call {
        public final Object[] args;
        private final HookHandle handle;
        Call(HookHandle handle, Object[] args) { this.handle = handle; this.args = args; }
        public Object invokeOriginal() throws Throwable { return handle.invokeOriginal(args); }
        public HookHandle getHandle() { return handle; }
    }
    /** Constructors receive the existing receiver at args[0]; original invocation returns void/null. */
    public static synchronized HookHandle hook(Executable target, Callback callback) {
        if (target == null || callback == null) throw new IllegalArgumentException("target and callback required");
        if (Modifier.isAbstract(target.getModifiers())) throw new IllegalArgumentException("abstract target");
        HookHandle existing = HOOKS.get(target);
        if (existing != null) {
            if (existing.isActive()) throw new IllegalStateException("target already hooked: " + target);
            existing.enable(callback); return existing;
        }
        target.setAccessible(true);
        HookHandle handle = new HookHandle(target, callback);
        // A concurrent ART invocation blocks on this monitor until backup publication completes.
        synchronized (handle) {
            Method backup = NativeBridge.hookNative(target, handle, DISPATCH);
            if (backup == null) throw new IllegalStateException("LSPlant hook failed: " + target);
            handle.publish(backup);
        }
        HOOKS.put(target, handle);
        return handle;
    }
    /** Compatibility API. New modules should use Callback so the handle is available during first invocation. */
    public static HookHandle hook(Method target, Object owner, Method callback) {
        if (owner == null || callback == null || Modifier.isStatic(callback.getModifiers()) ||
            callback.getReturnType() != Object.class || callback.getParameterTypes().length != 1 ||
            callback.getParameterTypes()[0] != Object[].class || !callback.getDeclaringClass().isInstance(owner))
            throw new IllegalArgumentException("callback must be Object callback(Object[] args) on owner");
        callback.setAccessible(true);
        return hook(target, call -> {
            try { return callback.invoke(owner, (Object) call.args); }
            catch (InvocationTargetException e) { throw e.getCause(); }
        });
    }
    /** Deoptimize only a known caller whose inlining bypasses a hook. No global deoptimization. */
    public static boolean deoptimize(Executable caller) {
        if (caller == null) throw new IllegalArgumentException("caller required");
        return NativeBridge.deoptimizeNative(caller);
    }
}

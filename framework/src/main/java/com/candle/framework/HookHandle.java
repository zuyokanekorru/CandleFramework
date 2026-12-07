package com.candle.framework;
import java.lang.reflect.Executable;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.Arrays;
/** A callback lease. Closing disables dispatch; the native backup stays valid for in-flight calls. */
public final class HookHandle implements AutoCloseable {
    private final Executable target;
    private final boolean isStatic;
    private final int argumentCount;
    private volatile HookBridge.Callback handler;
    private Method backup;
    HookHandle(Executable target, HookBridge.Callback handler) {
        this.target = target; this.handler = handler;
        isStatic = Modifier.isStatic(target.getModifiers());
        argumentCount = target.getParameterTypes().length + (isStatic ? 0 : 1);
    }
    synchronized void publish(Method method) { backup = method; backup.setAccessible(true); }
    synchronized void enable(HookBridge.Callback callback) { handler = callback; }
    public Executable getTarget() { return target; }
    public synchronized Method getBackup() { return backup; }
    public boolean isActive() { return handler != null; }
    /** Logical unhook avoids invalidating a backup or recycling a stub used by another thread. */
    @Override public void close() { handler = null; }
    public Object callback(Object[] args) throws Throwable {
        synchronized (this) { if (backup == null) throw new IllegalStateException("hook not published"); }
        HookBridge.Callback current = handler;
        return current == null ? invokeOriginal(args) : current.invoke(new HookBridge.Call(this, args));
    }
    public Object invokeOriginal(Object[] args) throws Throwable {
        if (args == null || args.length != argumentCount) throw new IllegalArgumentException("incorrect callback arguments");
        Method original;
        synchronized (this) { original = backup; }
        if (original == null) throw new IllegalStateException("hook not published");
        try { return original.invoke(isStatic ? null : args[0], isStatic ? args : Arrays.copyOfRange(args, 1, args.length)); }
        catch (InvocationTargetException e) { throw e.getCause(); }
    }
}

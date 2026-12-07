package com.candle.framework;

/** Immutable process context passed to a module after the target runtime is initialized. */
public final class ProcessInfo {
    private final String packageName;
    private final String processName;
    private final ClassLoader classLoader;
    private final boolean systemServer;

    ProcessInfo(String packageName, String processName, ClassLoader classLoader, boolean systemServer) {
        this.packageName = packageName == null ? "" : packageName;
        this.processName = processName == null ? "" : processName;
        this.classLoader = classLoader;
        this.systemServer = systemServer;
    }

    public String getPackageName() { return packageName; }
    public String getProcessName() { return processName; }
    public ClassLoader getClassLoader() { return classLoader; }
    public boolean isSystemServer() { return systemServer; }
}

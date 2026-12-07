package com.candle.framework;
/** Stable managed adapter only; business callbacks are function pointers inside module SOs. */
public final class NativeModuleHook implements HookBridge.Callback {
    private final long token;
    public NativeModuleHook(long token) { this.token = token; }
    @Override public Object invoke(HookBridge.Call call) throws Throwable {
        return NativeBridge.invokeModuleCallbackNative(token, call);
    }
}

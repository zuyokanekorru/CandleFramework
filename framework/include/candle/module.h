#ifndef CANDLE_MODULE_V1_H
#define CANDLE_MODULE_V1_H
#include <jni.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define CANDLE_MODULE_ABI_V1 1u
#define CANDLE_MODULE_EXPORT __attribute__((visibility("default")))
typedef struct CandleCallV1 {
    uint32_t struct_size;
    JNIEnv* env;
    jobjectArray args; /* instance: args[0] is receiver; static: no receiver slot */
    void* original_context; /* opaque, valid only during this callback */
    jobject (*invoke_original)(const struct CandleCallV1* call);
} CandleCallV1;
typedef jobject (*CandleJavaCallbackV1)(const CandleCallV1* call, void* user_data);
typedef struct CandleApiV1 {
    uint32_t abi_version;
    uint32_t struct_size;
    /* target: reflected Method/Constructor. Returns a process-lifetime opaque token, NULL on error. */
    void* (*hook_java)(JNIEnv*, jobject target, CandleJavaCallbackV1 callback, void* user_data);
    /* Logical disable: no DSO unload or token recycling. In-flight callbacks may finish. */
    int (*disable_hook)(JNIEnv*, void* token);
    int (*deoptimize)(JNIEnv*, jobject caller);
    /* Returns local DexKitBridge ref, or NULL with a Java exception. Caller must close it. */
    jobject (*open_dexkit)(JNIEnv*, jobject target_class_loader);
} CandleApiV1;
typedef struct CandleProcessV1 {
    uint32_t struct_size;
    JNIEnv* env;
    const char* package_name;
    const char* process_name;
    jobject class_loader; /* local JNI ref valid for init only; NewGlobalRef if retained */
    uint32_t is_system_server;
} CandleProcessV1;
/* Called once per matching child process after dlopen. 0=success. Do not throw C++ exceptions.
 * No unload lifecycle: callbacks, module globals and user_data must remain valid until process exit.
 * JNI pending exceptions propagate normally; don't call JNI arbitrarily with an exception pending.
 * Constructors/JNI_OnLoad are not module entrypoints. Do not create threads/hooks in ELF constructors. */
typedef int (*CandleModuleInitV1)(const CandleApiV1*, const CandleProcessV1*);
CANDLE_MODULE_EXPORT int candle_module_init_v1(const CandleApiV1*, const CandleProcessV1*);
#ifdef __cplusplus
}
#endif
#endif

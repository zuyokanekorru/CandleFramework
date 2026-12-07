#pragma once
#include <jni.h>
namespace candle {
bool InitializeModuleRuntime(JNIEnv*,jobject loader,jmethodID load_class);
jboolean LoadModule(JNIEnv*,jclass,jstring id,jstring pkg,jstring process,jobject loader,jboolean server);
jobject InvokeModuleCallback(JNIEnv*,jclass,jlong token,jobject call);
}

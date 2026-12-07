#include <candle/module.h>
#include <android/log.h>
#include <cstring>
namespace {
jobject Greeting(const CandleCallV1* call,void*) {
    jobject original=call->invoke_original(call);
    if(call->env->ExceptionCheck()) return nullptr;
    if(original) call->env->DeleteLocalRef(original);
    return call->env->NewStringUTF("Candle native SO hook is active!");
}
jclass Load(JNIEnv* env,jobject loader,const char* name) {
    auto cl=env->FindClass("java/lang/ClassLoader");if(!cl) return nullptr;
    auto method=env->GetMethodID(cl,"loadClass","(Ljava/lang/String;)Ljava/lang/Class;");
    env->DeleteLocalRef(cl);if(!method) return nullptr;
    auto text=env->NewStringUTF(name);if(!text) return nullptr;
    auto result=static_cast<jclass>(env->CallObjectMethod(loader,method,text));env->DeleteLocalRef(text);return result;
}
}
extern "C" CANDLE_MODULE_EXPORT int candle_module_init_v1(const CandleApiV1* api,const CandleProcessV1* process) {
    if(!api || api->abi_version!=CANDLE_MODULE_ABI_V1 || api->struct_size<sizeof(CandleApiV1) ||
       !process || process->struct_size<sizeof(CandleProcessV1) || !process->env) return 1;
    if(std::strcmp(process->package_name,"com.candle.demo")) return 0;
    auto env=process->env;
    jclass type=Load(env,process->class_loader,"com.candle.demo.Greeting");if(!type || env->ExceptionCheck()) return 2;
    auto method=env->GetMethodID(type,"message","()Ljava/lang/String;");if(!method) return 3;
    jobject target=env->ToReflectedMethod(type,method,JNI_FALSE);if(!target) return 4;
    void* token=api->hook_java(env,target,Greeting,nullptr);
    env->DeleteLocalRef(target);env->DeleteLocalRef(type);
    if(!token || env->ExceptionCheck()) return 5;
    jclass activity=Load(env,process->class_loader,"com.candle.demo.DemoActivity");if(!activity || env->ExceptionCheck()) return 6;
    auto on_create=env->GetMethodID(activity,"onCreate","(Landroid/os/Bundle;)V");if(!on_create) return 7;
    jobject caller=env->ToReflectedMethod(activity,on_create,JNI_FALSE);if(!caller) return 8;
    int ok=api->deoptimize(env,caller);env->DeleteLocalRef(caller);env->DeleteLocalRef(activity);
    if(!ok || env->ExceptionCheck()) return 9;
    __android_log_write(ANDROID_LOG_INFO,"CandleNativeHello","Native hook installed");
    return 0;
}

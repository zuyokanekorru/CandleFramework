#include "native_module_runtime.h"
#include "candle/module.h"
#include <android/dlext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <atomic>
#include <array>
#include <cctype>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
namespace candle {
namespace {
struct HookRecord { CandleJavaCallbackV1 callback; void* data; jobject handle=nullptr; };
struct ModuleRecord { std::vector<jlong> hooks; void* library=nullptr; };
std::mutex records_mutex;
std::array<std::atomic<HookRecord*>,4097> records{};
static_assert(std::atomic<HookRecord*>::is_always_lock_free);
std::unordered_map<std::string,std::unique_ptr<ModuleRecord>> modules;
jlong next_token=1;
thread_local ModuleRecord* initializing_module=nullptr;
pid_t zygote=0;
jclass hook_bridge=nullptr,hook_adapter=nullptr,dexkit=nullptr;
jmethodID hook_method=nullptr,adapter_ctor=nullptr,close_method=nullptr,original_method=nullptr,deopt_method=nullptr,open_dexkit=nullptr;
jfieldID args_field=nullptr;
void Throw(JNIEnv* env,const char* message) {
    if(env->ExceptionCheck()) return;
    auto type=env->FindClass("java/lang/IllegalStateException");
    if(type) { env->ThrowNew(type,message);env->DeleteLocalRef(type); }
}
std::string String(JNIEnv* env,jstring value) {
    if(!value) return {};
    const char* data=env->GetStringUTFChars(value,nullptr);if(!data) return {};
    std::string result(data);env->ReleaseStringUTFChars(value,data);return result;
}
bool Id(const std::string& id) {
    if(id.empty() || id.size()>64 || id[0]<'a' || id[0]>'z') return false;
    for(unsigned char c:id) if(!((c>='a'&&c<='z') || (c>='0'&&c<='9') || c=='_')) return false;
    return true;
}
HookRecord* Record(jlong token) {
    if(token<1 || token>4096) return nullptr;
    return records[static_cast<size_t>(token)].load(std::memory_order_acquire);
}
jobject Original(const CandleCallV1* call) {
    if(!call || !call->env) return nullptr;
    if(call->env->ExceptionCheck()) return nullptr;
    return call->env->CallObjectMethod(static_cast<jobject>(call->original_context),original_method);
}
void* Hook(JNIEnv* env,jobject target,CandleJavaCallbackV1 callback,void* data) {
    if(!env || env->ExceptionCheck()) return nullptr;
    if(getpid()==zygote || !initializing_module || !target || !callback) {
        Throw(env,"Native hooks may be registered only during module init in a selected child");return nullptr;
    }
    jlong token;
    {
        std::lock_guard guard(records_mutex);
        if(next_token>4096) { Throw(env,"Native module hook limit reached");return nullptr; }
        token=next_token++;
        auto record=std::make_unique<HookRecord>();record->callback=callback;record->data=data;
        records[static_cast<size_t>(token)].store(record.release(),std::memory_order_release);
    }
    jobject adapter=env->NewObject(hook_adapter,adapter_ctor,token);
    if(!adapter || env->ExceptionCheck()) return nullptr;
    // HookBridge serializes publication. A callback can begin before this call returns;
    // record callback/data already exist and remain valid until process exit.
    jobject handle=env->CallStaticObjectMethod(hook_bridge,hook_method,target,adapter);
    env->DeleteLocalRef(adapter);
    if(!handle || env->ExceptionCheck()) return nullptr;
    HookRecord* record=Record(token);
    record->handle=env->NewGlobalRef(handle);
    initializing_module->hooks.push_back(token);
    if(!record->handle) {
        jthrowable error=env->ExceptionOccurred();env->ExceptionClear();
        env->CallVoidMethod(handle,close_method);
        if(env->ExceptionCheck()) env->ExceptionClear();
        if(error) { env->Throw(error);env->DeleteLocalRef(error); }
        env->DeleteLocalRef(handle);return nullptr;
    }
    env->DeleteLocalRef(handle);
    return reinterpret_cast<void*>(static_cast<uintptr_t>(token));
}
int Disable(JNIEnv* env,void* token) {
    if(!env || env->ExceptionCheck()) return 0;
    auto* record=Record(static_cast<jlong>(reinterpret_cast<uintptr_t>(token)));
    if(!record || !record->handle) { Throw(env,"Invalid native hook token");return 0; }
    env->CallVoidMethod(record->handle,close_method);
    return !env->ExceptionCheck();
}
int Deoptimize(JNIEnv* env,jobject method) {
    if(!env || env->ExceptionCheck() || getpid()==zygote || !method) return 0;
    return env->CallStaticBooleanMethod(hook_bridge,deopt_method,method)==JNI_TRUE && !env->ExceptionCheck();
}
jobject OpenDexKit(JNIEnv* env,jobject loader) {
    if(!env || env->ExceptionCheck() || getpid()==zygote || !loader) return nullptr;
    return env->CallStaticObjectMethod(dexkit,open_dexkit,loader);
}
const CandleApiV1 api{CANDLE_MODULE_ABI_V1,sizeof(CandleApiV1),Hook,Disable,Deoptimize,OpenDexKit};
}
bool InitializeModuleRuntime(JNIEnv* env,jobject loader,jmethodID load_class) {
    zygote=getpid();
    auto klass=[&](const char* name)->jclass {
        if(env->ExceptionCheck()) return nullptr;
        jstring value=env->NewStringUTF(name);if(!value) return nullptr;
        auto local=static_cast<jclass>(env->CallObjectMethod(loader,load_class,value));env->DeleteLocalRef(value);
        if(!local || env->ExceptionCheck()) return nullptr;
        auto global=static_cast<jclass>(env->NewGlobalRef(local));env->DeleteLocalRef(local);return global;
    };
    hook_bridge=klass("com.candle.framework.HookBridge");if(!hook_bridge) return false;
    hook_adapter=klass("com.candle.framework.NativeModuleHook");if(!hook_adapter) return false;
    auto handle=klass("com.candle.framework.HookHandle");if(!handle) return false;
    auto call=klass("com.candle.framework.HookBridge$Call");if(!call) return false;
    dexkit=klass("com.candle.framework.DexKitSupport");if(!dexkit) return false;
    hook_method=env->GetStaticMethodID(hook_bridge,"hook","(Ljava/lang/reflect/Executable;Lcom/candle/framework/HookBridge$Callback;)Lcom/candle/framework/HookHandle;");if(!hook_method) return false;
    adapter_ctor=env->GetMethodID(hook_adapter,"<init>","(J)V");if(!adapter_ctor) return false;
    close_method=env->GetMethodID(handle,"close","()V");if(!close_method) return false;
    original_method=env->GetMethodID(call,"invokeOriginal","()Ljava/lang/Object;");if(!original_method) return false;
    args_field=env->GetFieldID(call,"args","[Ljava/lang/Object;");if(!args_field) return false;
    deopt_method=env->GetStaticMethodID(hook_bridge,"deoptimize","(Ljava/lang/reflect/Executable;)Z");if(!deopt_method) return false;
    open_dexkit=env->GetStaticMethodID(dexkit,"open","(Ljava/lang/ClassLoader;)Lorg/luckypray/dexkit/DexKitBridge;");if(!open_dexkit) return false;
    return !env->ExceptionCheck();
}
jobject InvokeModuleCallback(JNIEnv* env,jclass,jlong token,jobject original_call) {
    auto* record=Record(token);
    if(!record || !original_call) { Throw(env,"Invalid native callback");return nullptr; }
    auto args=static_cast<jobjectArray>(env->GetObjectField(original_call,args_field));
    if(env->ExceptionCheck()) return nullptr;
    CandleCallV1 call{sizeof(CandleCallV1),env,args,original_call,Original};
    jobject result=record->callback(&call,record->data);
    env->DeleteLocalRef(args);return result;
}
jboolean LoadModule(JNIEnv* env,jclass,jstring java_id,jstring java_pkg,jstring java_process,jobject loader,jboolean server) {
    if(!zygote || getpid()==zygote || !hook_method) { Throw(env,"Native module loading requires an initialized child process");return JNI_FALSE; }
    std::string id=String(env,java_id);if(env->ExceptionCheck()) return JNI_FALSE;
    std::string pkg=String(env,java_pkg);if(env->ExceptionCheck()) return JNI_FALSE;
    std::string process=String(env,java_process);if(env->ExceptionCheck()) return JNI_FALSE;
    if(!Id(id) || !loader) { Throw(env,"Invalid native module descriptor");return JNI_FALSE; }
    ModuleRecord* module;
    {
        std::lock_guard guard(records_mutex);
        if(modules.contains(id)) return JNI_FALSE;
        if(modules.size()>=256) { Throw(env,"Too many native modules");return JNI_FALSE; }
        auto value=std::make_unique<ModuleRecord>();module=value.get();modules.emplace(id,std::move(value));
    }
    const std::string filename="lib"+id+".so";
    int dir=open("/system/lib64/candle/modules",O_RDONLY|O_CLOEXEC|O_DIRECTORY|O_NOFOLLOW);
    if(dir<0) { Throw(env,"Native module directory cannot be opened");return JNI_FALSE; }
    int fd=openat(dir,filename.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW);close(dir);
    struct stat st{};
    if(fd<0) { Throw(env,"Native module SO not found");return JNI_FALSE; }
    unsigned char header[20]{};
    bool valid=fstat(fd,&st)==0 && S_ISREG(st.st_mode) && st.st_uid==0 && !(st.st_mode&0022) && st.st_size>=64 && st.st_size<=64*1024*1024 &&
        pread(fd,header,sizeof(header),0)==sizeof(header) && !std::memcmp(header,"\177ELF\002\001\001",7) && header[16]==3 && header[17]==0 && header[18]==183 && header[19]==0;
    if(!valid) { close(fd);Throw(env,"Invalid native module ELF/ownership/mode");return JNI_FALSE; }
    // Called from the system bootstrap namespace, never the app's restricted native namespace.
    android_dlextinfo ext{};ext.flags=ANDROID_DLEXT_USE_LIBRARY_FD;ext.library_fd=fd;
    std::string path="/system/lib64/candle/modules/"+filename;
    module->library=android_dlopen_ext(path.c_str(),RTLD_NOW|RTLD_LOCAL,&ext);close(fd);
    if(!module->library) { const char* error=dlerror();Throw(env,error?error:"Native module dlopen failed");return JNI_FALSE; }
    // Keep every successfully opened DSO loaded, even on init failure: constructors may publish state.
    auto entry=reinterpret_cast<CandleModuleInitV1>(dlsym(module->library,"candle_module_init_v1"));
    if(!entry) { Throw(env,"Missing candle_module_init_v1 export");return JNI_FALSE; }
    CandleProcessV1 info{sizeof(CandleProcessV1),env,pkg.c_str(),process.c_str(),loader,server==JNI_TRUE?1u:0u};
    ModuleRecord* previous=initializing_module;initializing_module=module;
    int result=entry(&api,&info);initializing_module=previous;
    if(result!=0 || env->ExceptionCheck()) {
        jthrowable error=env->ExceptionOccurred();env->ExceptionClear();
        for(jlong hook:module->hooks) {
            auto* record=Record(hook);if(record && record->handle) env->CallVoidMethod(record->handle,close_method);
            if(env->ExceptionCheck()) env->ExceptionClear();
        }
        if(error) { env->Throw(error);env->DeleteLocalRef(error); }
        else Throw(env,"Native module init returned failure; installed callbacks disabled");
        return JNI_FALSE;
    }
    return JNI_TRUE;
}
}

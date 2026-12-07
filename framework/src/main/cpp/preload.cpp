#include "art_symbol_resolver.h"
#include "trampoline_pool.h"
#include "native_module_runtime.h"
#include "lsplant.hpp"
#include <dobby.h>
#include <android/log.h>
#include <jni.h>
#include <dlfcn.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
namespace {
constexpr char kLibrary[]="/system/lib64/libcandlebootstrap.so";
constexpr char kEntry[]="_ZN7android14AndroidRuntime8startRegEP7_JNIEnv";
std::atomic<bool> attempted{false};
bool ready=false;
pid_t zygote_pid=0;
jobject framework_loader=nullptr;
jclass base_loader_class=nullptr;
jfieldID path_list=nullptr, dex_elements=nullptr, dex_file=nullptr, cookie=nullptr;
void Log(const char* message) { __android_log_write(ANDROID_LOG_ERROR,"CandleFramework",message); }
bool ClearException(JNIEnv* env,const char* operation) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe(); env->ExceptionClear(); Log(operation); return true;
}
void Throw(JNIEnv* env,const char* message) {
    if (env->ExceptionCheck()) return;
    jclass type=env->FindClass("java/lang/IllegalStateException");
    if (type) env->ThrowNew(type,message);
}
void* InlineHook(void* target,void* replacement) {
    void* backup=nullptr;
    return target && replacement && DobbyHook(target,replacement,&backup)==0 ? backup : nullptr;
}
bool InlineUnhook(void* target) { return target && DobbyDestroy(target)==0; }
jfieldID Field(JNIEnv* env,const char* owner,const char* name,const char* sig) {
    jclass type=env->FindClass(owner);
    if (!type) return nullptr;
    jfieldID field=env->GetFieldID(type,name,sig);
    env->DeleteLocalRef(type); return field;
}
bool CacheLoaderFields(JNIEnv* env) {
    jclass type=env->FindClass("dalvik/system/BaseDexClassLoader");
    if (!type) return false;
    base_loader_class=static_cast<jclass>(env->NewGlobalRef(type));
    env->DeleteLocalRef(type);
    if (!base_loader_class) return false;
    path_list=Field(env,"dalvik/system/BaseDexClassLoader","pathList","Ldalvik/system/DexPathList;");
    if (!path_list) return false;
    dex_elements=Field(env,"dalvik/system/DexPathList","dexElements","[Ldalvik/system/DexPathList$Element;");
    if (!dex_elements) return false;
    dex_file=Field(env,"dalvik/system/DexPathList$Element","dexFile","Ldalvik/system/DexFile;");
    if (!dex_file) return false;
    cookie=Field(env,"dalvik/system/DexFile","mCookie","Ljava/lang/Object;");
    return cookie;
}
jboolean TrustLoader(JNIEnv* env,jclass,jobject loader) {
    if (!ready || !loader || !path_list || !cookie || !base_loader_class || !env->IsInstanceOf(loader,base_loader_class)) return JNI_FALSE;
    jobject paths=env->GetObjectField(loader,path_list);
    if (env->ExceptionCheck() || !paths) return JNI_FALSE;
    auto elements=static_cast<jobjectArray>(env->GetObjectField(paths,dex_elements));
    env->DeleteLocalRef(paths);
    if (env->ExceptionCheck() || !elements) return JNI_FALSE;
    bool success=true; size_t count=0;
    for (jsize i=0;i<env->GetArrayLength(elements);++i) {
        if (env->PushLocalFrame(8)!=JNI_OK) { success=false; break; }
        jobject element=env->GetObjectArrayElement(elements,i);
        jobject dex=nullptr,value=nullptr;
        if (!env->ExceptionCheck() && element) dex=env->GetObjectField(element,dex_file);
        if (!env->ExceptionCheck() && dex) value=env->GetObjectField(dex,cookie);
        if (!env->ExceptionCheck() && value) { success=lsplant::MakeDexFileTrusted(env,value); ++count; }
        if (env->ExceptionCheck()) success=false;
        env->PopLocalFrame(nullptr);
        if (!success) break;
    }
    env->DeleteLocalRef(elements); return success && count ? JNI_TRUE : JNI_FALSE;
}
jboolean InitializeNative(JNIEnv*,jclass) { return ready ? JNI_TRUE : JNI_FALSE; }
jobject HookNative(JNIEnv* env,jclass,jobject target,jobject owner,jobject callback) {
    if (!ready) { Throw(env,"CandleFramework is not initialized"); return nullptr; }
    return lsplant::Hook(env,target,owner,callback);
}
jboolean Deoptimize(JNIEnv* env,jclass,jobject target) {
    return ready && target && lsplant::Deoptimize(env,target) ? JNI_TRUE : JNI_FALSE;
}
std::string String(JNIEnv* env,jstring value) {
    if (!value) return {};
    const char* chars=env->GetStringUTFChars(value,nullptr);
    if (!chars) return {};
    std::string result(chars); env->ReleaseStringUTFChars(value,chars); return result;
}
void LoadDexKit(JNIEnv* env,jclass,jclass owner,jobjectArray names,jobjectArray signatures) {
    if (!ready || getpid()==zygote_pid) { Throw(env,"DexKit is available only in selected child processes"); return; }
    if (!owner || !names || !signatures) { Throw(env,"Missing DexKit registration"); return; }
    jsize count=env->GetArrayLength(names);
    if (count<=0 || count>128 || count!=env->GetArrayLength(signatures)) { Throw(env,"Invalid DexKit registration"); return; }
    jclass cls=env->FindClass("java/lang/Class");
    if (!cls) return;
    jmethodID get_name=env->GetMethodID(cls,"getName","()Ljava/lang/String;");
    if (!get_name) return;
    auto class_name=static_cast<jstring>(env->CallObjectMethod(owner,get_name));
    if (env->ExceptionCheck()) return;
    std::string name=String(env,class_name);
    env->DeleteLocalRef(class_name); env->DeleteLocalRef(cls);
    if (name!="org.luckypray.dexkit.DexKitBridge" && name!="org.luckypray.dexkit.util.NativeReflect") {
        Throw(env,"Unsupported DexKit owner"); return;
    }
    static std::mutex lock;
    std::lock_guard guard(lock);
    // This DSO belongs to the default system namespace; app public.libraries lists need no changes.
    static void* library=dlopen("/system/lib64/libdexkit.so",RTLD_NOW|RTLD_LOCAL);
    if (!library) { Throw(env,dlerror()); return; }
    std::replace(name.begin(),name.end(),'.','_');
    std::vector<std::string> method_names,method_sigs;
    std::vector<JNINativeMethod> methods;
    method_names.reserve(count); method_sigs.reserve(count); methods.reserve(count);
    for (jsize i=0;i<count;++i) {
        auto n=static_cast<jstring>(env->GetObjectArrayElement(names,i));
        if (env->ExceptionCheck()) return;
        auto s=static_cast<jstring>(env->GetObjectArrayElement(signatures,i));
        if (env->ExceptionCheck()) return;
        method_names.push_back(String(env,n));
        if (env->ExceptionCheck()) return;
        method_sigs.push_back(String(env,s));
        env->DeleteLocalRef(n); env->DeleteLocalRef(s);
        if (env->ExceptionCheck()) return;
        const auto& method=method_names.back();
        if (method.empty() || !std::all_of(method.begin(),method.end(),[](unsigned char c){ return std::isalnum(c); })) {
            Throw(env,"Unsupported DexKit native name"); return;
        }
        void* symbol=dlsym(library,("Java_"+name+"_"+method).c_str());
        if (!symbol) { Throw(env,"Missing DexKit JNI export"); return; }
        methods.push_back({method_names.back().data(),method_sigs.back().data(),symbol});
    }
    if (env->RegisterNatives(owner,methods.data(),count)!=JNI_OK && !env->ExceptionCheck()) Throw(env,"DexKit JNI registration failed");
}
void RemoveEnvironment() {
    const char* before=getenv("LD_PRELOAD");
    if (before) {
        std::string remaining,token;
        for (const char* p=before;;++p) {
            if (!*p || *p==':' || *p==' ' || *p=='\t') {
                if (!token.empty() && token!=kLibrary) { if (!remaining.empty()) remaining+=':'; remaining+=token; }
                token.clear(); if (!*p) break;
            } else token+=*p;
        }
        if (remaining.empty()) unsetenv("LD_PRELOAD"); else setenv("LD_PRELOAD",remaining.c_str(),1);
    }
    unsetenv("CANDLE_ZYGOTE");
}
void LoadFramework(JNIEnv* env) {
    if (attempted.exchange(true)) return;
    zygote_pid=getpid(); candle::SetZygotePid();
    if (env->PushLocalFrame(64)!=JNI_OK) { ClearException(env,"JNI local frame failed"); return; }
    // Every failure exits through a local frame and clears only bootstrap exceptions.
    auto load=[&] {
        jclass cl=env->FindClass("java/lang/ClassLoader"); if (!cl) return;
        jmethodID parent_method=env->GetStaticMethodID(cl,"getSystemClassLoader","()Ljava/lang/ClassLoader;"); if (!parent_method) return;
        jmethodID load_class=env->GetMethodID(cl,"loadClass","(Ljava/lang/String;)Ljava/lang/Class;"); if (!load_class) return;
        jobject parent=env->CallStaticObjectMethod(cl,parent_method); if (env->ExceptionCheck()) return;
        jclass pl=env->FindClass("dalvik/system/PathClassLoader"); if (!pl) return;
        jmethodID ctor=env->GetMethodID(pl,"<init>","(Ljava/lang/String;Ljava/lang/ClassLoader;)V"); if (!ctor) return;
        jstring jar=env->NewStringUTF("/system/framework/candle-framework.jar"); if (!jar) return;
        jobject loader=env->NewObject(pl,ctor,jar,parent); if (!loader || env->ExceptionCheck()) return;
        auto klass=[&](const char* name)->jclass {
            jstring value=env->NewStringUTF(name); if (!value) return nullptr;
            auto result=static_cast<jclass>(env->CallObjectMethod(loader,load_class,value));
            env->DeleteLocalRef(value); return env->ExceptionCheck() ? nullptr : result;
        };
        jclass bootstrap=klass("com.candle.framework.CandleBootstrap"); if (!bootstrap) return;
        jmethodID has=env->GetStaticMethodID(bootstrap,"hasModules","()Z"); if (!has) return;
        jboolean modules=env->CallStaticBooleanMethod(bootstrap,has); if (env->ExceptionCheck() || !modules) return;
        // Cache hidden field IDs from native startup, before entering a managed application frame.
        if (!CacheLoaderFields(env)) return;
        lsplant::InitInfo info{
            .inline_hooker=InlineHook,.inline_unhooker=InlineUnhook,
            .art_symbol_resolver=candle::ResolveArtSymbol,.art_symbol_prefix_resolver=candle::ResolveArtSymbolPrefix,
            .executable_memory_allocator=candle::AllocateTrampoline,.executable_memory_recycler=candle::RetireTrampoline,
        };
        dobby_set_options(false,nullptr);
        const bool initialized=lsplant::Init(env,info);
        // HookHandler resolves all ART functions during Init; children need only the saved addresses.
        candle::ReleaseArtSymbolCache();
        if (!initialized) { Log("LSPlant init failed; dispatch not installed"); return; }
        ready=true;
        if (!TrustLoader(env,nullptr,loader)) { ready=false; Log("Cannot trust framework DEX"); return; }
        jclass bridge=klass("com.candle.framework.NativeBridge"); if (!bridge) return;
        JNINativeMethod natives[]={
            {const_cast<char*>("loadModuleNative"),const_cast<char*>("(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/ClassLoader;Z)Z"),reinterpret_cast<void*>(candle::LoadModule)},
            {const_cast<char*>("invokeModuleCallbackNative"),const_cast<char*>("(JLcom/candle/framework/HookBridge$Call;)Ljava/lang/Object;"),reinterpret_cast<void*>(candle::InvokeModuleCallback)},
            {const_cast<char*>("initializeNative"),const_cast<char*>("()Z"),reinterpret_cast<void*>(InitializeNative)},
            {const_cast<char*>("hookNative"),const_cast<char*>("(Ljava/lang/reflect/Executable;Ljava/lang/Object;Ljava/lang/reflect/Method;)Ljava/lang/reflect/Method;"),reinterpret_cast<void*>(HookNative)},
            {const_cast<char*>("deoptimizeNative"),const_cast<char*>("(Ljava/lang/reflect/Executable;)Z"),reinterpret_cast<void*>(Deoptimize)},
            {const_cast<char*>("trustLoaderNative"),const_cast<char*>("(Ljava/lang/ClassLoader;)Z"),reinterpret_cast<void*>(TrustLoader)},
            {const_cast<char*>("loadDexKitNative"),const_cast<char*>("(Ljava/lang/Class;[Ljava/lang/String;[Ljava/lang/String;)V"),reinterpret_cast<void*>(LoadDexKit)},
        };
        if (env->RegisterNatives(bridge,natives,sizeof(natives)/sizeof(natives[0]))!=JNI_OK || env->ExceptionCheck()) return;
        if (!candle::InitializeModuleRuntime(env,loader,load_class)) return;
        framework_loader=env->NewGlobalRef(loader); if (!framework_loader) return;
        jmethodID init=env->GetStaticMethodID(bootstrap,"initialize","()V"); if (!init) return;
        env->CallStaticVoidMethod(bootstrap,init);
    };
    load();
    ClearException(env,"Framework bootstrap failed; continuing original zygote startup");
    env->PopLocalFrame(nullptr);
}
}
// startReg is default-visible and has an actual PLT call in this ROM. JNI_CreateJavaVM is protected/local.
extern "C" __attribute__((visibility("default"))) int CandleStartReg(JNIEnv* env) __asm__("_ZN7android14AndroidRuntime8startRegEP7_JNIEnv");
extern "C" int CandleStartReg(JNIEnv* env) {
    using Original=int(*)(JNIEnv*);
    static auto original=reinterpret_cast<Original>(dlsym(RTLD_NEXT,kEntry));
    const char* flag=getenv("CANDLE_ZYGOTE");
    bool selected=flag && !std::strcmp(flag,"1");
    RemoveEnvironment();
    if (!original) { Log("Cannot resolve original AndroidRuntime.startReg"); return -1; }
    int result=original(env);
    if (result==0 && selected && env && !env->ExceptionCheck()) LoadFramework(env);
    return result;
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*,void*) { return JNI_VERSION_1_6; }

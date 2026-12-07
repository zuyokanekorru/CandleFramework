# 原生 SO 模块 ABI 1

行为逻辑写在 C/C++ 里，编译成真实 arm64-v8a ELF SO。没有把 DEX/JAR 加密后塞进 SO。业务 SO 仍可能被反汇编、复制或运行时分析；符号剥离、隐藏导出只是增加直接阅读门槛。

## 1. 两个文件

~~~text
libhello_native.so   业务实现
hello_native.conf   加载范围
~~~

描述内容：

~~~text
api=1
id=hello_native
packages=com.candle.demo
processes=com.candle.demo
~~~

ID 以小写字母开头，只含小写字母、数字、下划线，最长 64 字符。库名必须为 lib<ID>.so，安装后的描述名为 <ID>.conf。描述不含业务函数，只让 zygote 在不 dlopen 的情况下筛选目标。

packages 的 * 只覆盖应用，system_server 必须显式填写。processes 可为精确名称或 *。旧 JAR 模块不再扫描。

## 2. 对外接口

唯一模块入口：

~~~cpp
extern "C" CANDLE_MODULE_EXPORT int candle_module_init_v1(
    const CandleApiV1* api, const CandleProcessV1* process);
~~~

完整定义见 [module.h](../framework/include/candle/module.h)。先检查 abi_version 和 struct_size，返回 0 表示初始化成功，非 0 表示失败。不要抛出 C++ 异常，不使用 JNI_OnLoad 代替该入口。

api->hook_java(env, reflectedMethod, callback, userData) 安装 Java Hook。callback 内：

~~~cpp
jobject original = call->invoke_original(call);
if (call->env->ExceptionCheck()) return nullptr;
// 使用 JNI 处理参数或返回值；返回的对象必须符合目标函数类型。
return original;
~~~

实例方法/构造器 args[0] 是接收者，静态方法没有接收者占位。基本类型采用 Java 装箱值，void 返回 null。调用原方法后有 pending exception 时，应立即返回或明确处理异常，不继续随意调用 JNI。

其他 API：

- disable_hook：逻辑关闭回调；在途调用可能完成，已发布跳板和 SO 不回收。
- deoptimize：只去优化确定的调用者，避免内联绕过目标。
- open_dexkit：按需取得本地 DexKitBridge 引用，使用后通过 JNI 调用 close。不能在高频回调中反复创建扫描器。

hook_java 只允许在模块初始化线程、入口调用期间注册。不要在 ELF constructor 启线程、Hook 或做昂贵工作。失败初始化会关闭本次已注册回调，成功 dlopen 的库保留到进程退出。

process 的 JNIEnv、字符串和 ClassLoader 本地引用只在初始化调用中有效；需要保留对象时自行 NewGlobalRef。JNIEnv 不能跨线程保存复用，工作线程需要附加 VM。userData 和回调函数必须存活到进程结束。

## 3. 手动编译示例

[示例目录](../examples/native-hello) 只含 CMake、C++、导出表和描述。它修改旧教程自有演示应用 com.candle.demo 的 Greeting.message；公开精简包不再包含该 APK，未提供目标应用时示例不会执行。

从仓库根目录，在 PowerShell 设置实际 SDK 路径后：

~~~powershell
$Sdk = "D:\Android\Sdk"
$Cmake = "$Sdk/cmake/3.31.6/bin/cmake.exe"
$Ninja = "$Sdk/cmake/3.31.6/bin/ninja.exe"
$Ndk = "$Sdk/ndk/30.0.16248370"
& $Cmake -S examples/native-hello -B out/native-hello -G Ninja "-DCMAKE_MAKE_PROGRAM=$Ninja" "-DCMAKE_TOOLCHAIN_FILE=$Ndk/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=MinSizeRel
& $Cmake --build out/native-hello
& "$Ndk/toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe" --strip-unneeded out/native-hello/libhello_native.so
~~~

示例默认隐藏符号，并通过 exports.map 只公开 candle_module_init_v1。自有业务源码可留在独立开发目录，公开包只放此最小样例；模块自身的许可按实际采用代码处理。

SO 默认只依赖系统库，建议静态 C++ runtime；不要随意引入当前 ROM 没有的 libc++_shared.so 或 RPATH。工具检查 AArch64、16 KiB 段对齐和必要导出，不等于运行时 ABI 已验证。

## 4. 安装到 ROM 工程

先安装新版框架，再执行：

~~~powershell
python -B framework/tools/stage_module.py --rom-project "D:/MyROM/project-system_a" --module out/native-hello/libhello_native.so --descriptor examples/native-hello/module.conf
~~~

登记两个文件：

| 路径 | 权限 | UID:GID | SELinux |
|---|---|---|---|
| /system/lib64/candle/modules/libhello_native.so | 0644 | 0:0 | u:object_r:system_lib_file:s0 |
| /system/etc/candle/modules/hello_native.conf | 0644 | 0:0 | u:object_r:system_file:s0 |

目录均为 0755、0:0；lib64 下目录使用 system_lib_file，etc 下目录使用 system_file。工具同时更新 metadata.json、fs_config、file_contexts，并提供失败回滚。加载程序检查 SO 是 root 拥有、非组/其他可写的普通 ELF 文件。

移除时按模块 ID，不能传旧 JAR 文件名：

~~~powershell
python -B framework/tools/stage_module.py --rom-project "D:/MyROM/project-system_a" --remove hello_native
~~~

实际设备要使用更新后的 ROM 并完整重启，电脑上修改工程不会实时作用到手机。

## 5. 当前限制

每目标一个活动回调，4096 个跳板槽位。逻辑关闭不物理卸载，模块不能卸载后继续持有回调指针。不要在 onCreate/Provider 之前的初始化中依赖已经创建的 Application 或 Context。

Java/C ABI 桥接及样例已做构建与宿主检查，尚无真机 Hook 结果。SO 内部出现 SIGSEGV 等 native crash 时，目标进程仍可能崩溃。

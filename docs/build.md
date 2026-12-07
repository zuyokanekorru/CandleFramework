# 手动构建与 ROM 注入

此公开目录不带一键脚本、Gradle wrapper、工具链、第三方源码或预编译文件。下文在仓库根目录的 PowerShell 执行。原有开发工作区保留本地工具链，不在公开目录中分发。

## 1. 安装工具

JDK 21、Gradle 9.6.0、Python 3.10+，以及 Android SDK API 37、Build Tools 37.0.0、NDK 30.0.16248370、CMake 3.31.6。把 Gradle 的 bin 加入 PATH；cmake/ninja 使用 SDK 内对应版本。

~~~powershell
$Repo = (Get-Location).Path
$Sdk = "D:\Android\Sdk"
$env:JAVA_HOME = "D:\Java\jdk-21"
$env:ANDROID_HOME = $Sdk
$env:ANDROID_SDK_ROOT = $Sdk
$env:GRADLE_USER_HOME = "D:\CandleGradle"
$env:Path = "$env:JAVA_HOME\bin;$env:Path"
$env:PYTHONDONTWRITEBYTECODE = "1"
java -version
gradle --version
python --version
~~~

先把路径换成你的实际位置。源码和缓存尽量使用短路径。没有 ROM 也可以构建框架。

## 2. 取回固定的依赖

依赖记录见 [lock.json](../dependencies/lock.json)。下面是手动命令，不会包含在一个自动执行脚本中。

~~~powershell
git clone https://github.com/LSPosed/LSPlant.git .deps/lsplant
git -C .deps/lsplant checkout afa900775f9d3a39970b0d6b7c7d4202ded61042
git clone https://github.com/jmpews/Dobby.git .deps/dobby
git -C .deps/dobby checkout 5dfc8546954ce3b3198132ab13fddb89ee92cdd7
git clone https://github.com/LuckyPray/DexKit.git .deps/dexkit
git -C .deps/dexkit checkout 57701b7fb0c1d2c20e71c0e8d93ffadac393f145
git clone https://github.com/LSPosed/DexBuilder.git .deps/lsplant/lsplant/src/main/jni/external/dex_builder
git -C .deps/lsplant/lsplant/src/main/jni/external/dex_builder checkout ac7fb2230954ee311808bad469b0db501f31bfb8
git clone https://github.com/greg7mdp/parallel-hashmap.git .deps/lsplant/lsplant/src/main/jni/external/dex_builder/external/parallel_hashmap
git -C .deps/lsplant/lsplant/src/main/jni/external/dex_builder/external/parallel_hashmap checkout 2ec799017610ef831f4dc29c21fb3cce7e4a19b9
git clone https://github.com/tukaani-project/xz-embedded.git .deps/xz
git -C .deps/xz checkout 52f2742ffcc8e19ad8fed94c03b8b16337b28bd0
~~~

在已存在的非空依赖目录上不要重复 git clone。按当前固定提交操作，不用 master 的未来状态替代。

## 3. 应用必要补丁

~~~powershell
git -C .deps/lsplant apply "$Repo/dependencies/patches/lsplant.patch"
git -C .deps/dobby apply "$Repo/dependencies/patches/dobby.patch"
git -C .deps/lsplant/lsplant/src/main/jni/external/dex_builder/external/parallel_hashmap apply "$Repo/dependencies/patches/parallel_hashmap.patch"
git -C .deps/xz apply "$Repo/dependencies/patches/xz.patch"
~~~

每个命令都应成功退出。补丁重复应用会失败，不能忽略错误继续编译。补丁保存内存/ART 适配、无异常编译修复和 XZ 配置，不是可选装饰。

## 4. 构建框架

~~~powershell
gradle -p framework --no-daemon --console=plain "-PdobbyRoot=$Repo/.deps/dobby" "-PlsplantRoot=$Repo/.deps/lsplant/lsplant/src/main/jni" "-PdexkitRoot=$Repo/.deps/dexkit" "-PxzRoot=$Repo/.deps/xz" assembleRelease exportRuntimeJars
~~~

只构建 arm64-v8a。首次需要联网下载固定 Maven 依赖，已有缓存可自行加 --offline。

AAR 不是直接复制到系统的文件，接着执行正式打包：

~~~powershell
$NdkBin = "$Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt/windows-x86_64/bin"
$Platform = "$Sdk/platforms/android-37.0/android.jar"
if (-not (Test-Path $Platform)) { $Platform = "$Sdk/platforms/android-37/android.jar" }
$Launcher = Get-ChildItem framework/build/intermediates/cxx -Recurse -File -Filter candle-zygote64 | Where-Object { $_.FullName -like '*arm64-v8a*' } | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
python -B framework/tools/package_release.py --aar framework/build/outputs/aar/CandleFramework-release.aar --out framework/delivery/arm64-v8a --java "$env:JAVA_HOME/bin/java.exe" --d8 "$Sdk/build-tools/37.0.0/lib/d8.jar" --platform $Platform --readelf "$NdkBin/llvm-readelf.exe" --launcher $Launcher.FullName --runtime-jars framework/build/runtime-jars
~~~

输出的四项运行文件在 framework/delivery/arm64-v8a。这里的 candle-framework.jar 是内部 Java/JNI 桥接，不是行为模块。不要把编译 API 的 candle-api.jar 放进系统代替它。

## 5. 注入完整 ROM 工程

需要你自己提供以下格式：

~~~text
project-system_a/
  metadata.json
  config/fs_config
  config/file_contexts
  tree/system_a/system/...
~~~

工具不负责解包镜像；它不是对任意裸目录都通用的打包器。

~~~powershell
python -B framework/tools/stage_rom.py --rom-project "D:/MyROM/project-system_a" --artifacts framework/delivery/arm64-v8a --backup framework/delivery/native-upgrade-before.zip --report framework/delivery/native-rom-changes.json
python -B framework/tools/stage_rom.py --rom-project "D:/MyROM/project-system_a" --artifacts framework/delivery/arm64-v8a --verify
~~~

脚本登记文件大小、权限、属主、SELinux、目录/inode 计数及启动配置。Windows 文件属性或 chmod 不替代这套工程的元数据。

新增库目录 /system/lib64/candle/modules 使用 0755、0:0、u:object_r:system_lib_file:s0。模块 SO 放在此处，描述文件放 /system/etc/candle/modules；它们各用 0644 和正确标签，见 [模块说明](native-modules.md)。

旧的模块 JAR 不再加载，不能仅改后缀成 .so。不会自动删除用户以前安装的模块；迁移后由你决定何时移除旧文件并同步元数据。

检查通过后，将整个修改后的工程交回你自己的镜像打包流程。本工具不会重新打包 system_a.img，也不修改 product_a/system_ext_a。

## 6. 验证范围

交叉编译、DEX/ELF/JNI 和临时工程事务检查不能代替实际开机验证。真实内核映射、SELinux、ART Hook、模块行为和长期性能仍需设备测试。原生入口故障不能靠 Java try/catch 完全隔离。

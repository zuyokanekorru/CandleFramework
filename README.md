# CandleFramework

Android 17 / API 37、arm64-v8a 的 ROM 内置 Hook 框架，面向 Xiaomi HyperOS 4 做实验性适配。**行为模块使用原生 SO，不再使用模块 JAR。**

当前完成交叉编译、宿主测试、ELF/DEX/JNI 校验和 ROM 元数据验证；尚未完成真机启动、实际 Hook、功耗和长期稳定性测试。机型通用性仍是目标。

## 核心结构

~~~text
framework/
  src/                  内部 Java 桥接与 C++ 运行时
  include/candle/module.h  原生模块 C ABI
  CMakeLists.txt
  build.gradle
  tools/                产物校验、打包及 ROM 元数据工具
dependencies/
  lock.json             上游链接和固定提交
  patches/              必要的集成补丁
examples/native-hello/   最小原生模块源码
docs/                   手动构建与原生模块说明
~~~

公开目录没有第三方源码副本、预编译文件、ROM、工具链、缓存、一键构建/注入入口或 Gradle wrapper。LSPlant、Dobby、DexKit、DexBuilder、parallel-hashmap、XZ 通过[外部依赖记录](dependencies/README.md)获取。

## 原生模块

一个模块包含：

- lib<id>.so：Hook 回调与业务逻辑。导出 candle_module_init_v1，其他符号默认隐藏。
- <id>.conf：API 版本、ID、包名和进程范围，仅用于加载前筛选，不包含行为代码。

框架只在匹配的子进程中加载对应 SO。C ABI 支持 Hook Java Method/Constructor、调用原方法、逻辑关闭 Hook、定点去优化，以及按需取得 DexKit bridge。失败初始化会逻辑关闭该模块已经安装的回调，SO 保留到进程退出。

框架自身仍生成 candle-framework.jar 作为内部桥接；它不是业务模块。旧模块 JAR 不再被扫描，原有业务需移植成原生模块。

**SO 能提高直接反编译 Java 业务逻辑的门槛，但仍可被复制、反汇编或运行时分析，不提供防复制保证。**

## 手动构建

- [准备外部依赖、构建框架、打包与注入](docs/build.md)
- [编写、编译并安装 SO 模块](docs/native-modules.md)
- [C ABI 头文件](framework/include/candle/module.h)

工具链固定为 JDK 21、Gradle 9.6.0、AGP 9.5.0、SDK API 37 / Build Tools 37.0.0、NDK 30.0.16248370、CMake 3.31.6、Python 3.10+。手动执行 Gradle 与 CMake，不提供一键脚本。

## ROM 属性

| 文件/目录 | 权限 | UID:GID | SELinux 类型 |
|---|---|---|---|
| /system/bin/candle-zygote64 | 0755 | 0:2000 | zygote_exec |
| /system/framework/candle-framework.jar | 0644 | 0:0 | system_file |
| /system/lib64/libcandlebootstrap.so | 0644 | 0:0 | system_lib_file |
| /system/lib64/libdexkit.so | 0644 | 0:0 | system_lib_file |
| /system/etc/candle、modules 子目录 | 0755 | 0:0 | system_file |
| /system/etc/candle/modules/<id>.conf | 0644 | 0:0 | system_file |
| /system/lib64/candle、modules 子目录 | 0755 | 0:0 | system_lib_file |
| /system/lib64/candle/modules/lib<id>.so | 0644 | 0:0 | system_lib_file |

类型对应完整标签 u:object_r:<类型>:s0。SO 放在系统库路径，避免把代码库当作 etc 配置文件加载。

工具处理指定 project-system_a 工程的 metadata.json、fs_config、file_contexts 与启动配置，不重打包镜像。未匹配启动入口的 ROM 会拒绝注入。空模块目录下直接执行原厂 app_process64。

## 边界

同一 Java 目标只允许一个活动回调；每进程跳板槽位上限 4096。关闭是逻辑关闭，不回收已发布跳板，也不卸载模块库。原生 API 的 Hook 注册限模块初始化阶段。错误的原生代码可能直接导致目标进程崩溃，框架不承诺隔离 native crash。

## 许可

新增代码使用 LGPL-3.0-or-later，见 [LICENSE](LICENSE)、[COPYING.LESSER](COPYING.LESSER) 和 [COPYING](COPYING)。第三方代码、补丁沿用原声明，见 [NOTICE.md](NOTICE.md)。保留本地适配补丁，便于按固定上游版本复现。

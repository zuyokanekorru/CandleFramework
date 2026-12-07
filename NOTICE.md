# 依赖及修改说明

本仓库不再直接存放 LSPlant、Dobby、DexKit、DexBuilder、parallel-hashmap 或 XZ 完整源码。来源链接、固定提交及补丁见 dependencies/README.md 和 dependencies/lock.json。

- LSPlant / DexBuilder：上游 LGPLv3 及各源码原声明。
- Dobby：上游 Apache-2.0。
- DexKit：上游 LICENSE 与各源码头部原声明保持有效，不由本仓库统一重新授权。
- parallel-hashmap：上游 Apache-2.0 及文件声明。
- XZ Embedded：上游 0BSD。
- Maven 的 libcxx、Kotlin、FlatBuffers 保留各自上游许可。

patches 只保留本框架需要的集成差异，不是源码镜像。编译前先取回固定版本并应用补丁。若再发布组合二进制，应同时保留对应许可证和可复现的修改记录；本核心仓库不直接发布二进制。

新增原生模块 ABI、JNI 桥接、描述筛选和权限登记使用项目 LGPL-3.0-or-later。原生模块没有混入 Java DEX 或以 SO 后缀包装 JAR。

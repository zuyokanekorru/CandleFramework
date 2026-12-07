# 外部依赖

此目录仅保留链接、固定提交和少量适配补丁，不携带上游完整源码。版本以 [lock.json](lock.json) 为准。

| 依赖 | 上游 | 固定提交 | 本地补丁 |
|---|---|---|---|
| LSPlant | [LSPosed/LSPlant](https://github.com/LSPosed/LSPlant) | afa900775f9d3a39970b0d6b7c7d4202ded61042 | patches/lsplant.patch |
| Dobby | [jmpews/Dobby](https://github.com/jmpews/Dobby) | 5dfc8546954ce3b3198132ab13fddb89ee92cdd7 | patches/dobby.patch |
| DexKit | [LuckyPray/DexKit](https://github.com/LuckyPray/DexKit) | 57701b7fb0c1d2c20e71c0e8d93ffadac393f145 | 无 |
| DexBuilder | [LSPosed/DexBuilder](https://github.com/LSPosed/DexBuilder) | ac7fb2230954ee311808bad469b0db501f31bfb8 | 无 |
| parallel-hashmap | [greg7mdp/parallel-hashmap](https://github.com/greg7mdp/parallel-hashmap) | 2ec799017610ef831f4dc29c21fb3cce7e4a19b9 | patches/parallel_hashmap.patch |
| XZ Embedded | [tukaani-project/xz-embedded](https://github.com/tukaani-project/xz-embedded) | 52f2742ffcc8e19ad8fed94c03b8b16337b28bd0 | patches/xz.patch |

LSPlant 补丁保留跳板分配失败策略和 ART 适配；Dobby 补丁保留内存映射、失败传播和编译修复；parallel-hashmap 补丁补充无异常构建需要的头文件；XZ 补丁开启 CRC64/ARM64 BCJ。不能只克隆原版就省略补丁。

补丁只包含集成差异，原许可证和版权声明继续适用。它们不是第三方完整源码镜像。

构建时另由 Maven 获取 org.lsposed.libcxx:libcxx:30.0.16248370、Kotlin stdlib 2.2.10 和 flatbuffers-java 23.5.26。

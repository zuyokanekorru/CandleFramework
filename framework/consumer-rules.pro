# Bootstrap and module-facing names are part of the ROM/JNI protocol.
-keep class com.candle.framework.** { *; }
-keep class org.luckypray.dexkit.** { *; }
-keepclasseswithmembernames,includedescriptorclasses class * { native <methods>; }

package com.candle.framework;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
/** Zygote reads only bounded .conf metadata; dlopen and behavior code run in selected children. */
final class ModuleRegistry {
    private static final List<ModuleSpec> SPECS=scanModules(new File("/system/etc/candle/modules"));
    private static final Set<String> ATTEMPTED=new HashSet<>();
    private ModuleRegistry() {}
    static boolean hasModules() { return !SPECS.isEmpty(); }
    static boolean hasApplicationTargets() { for(ModuleSpec s:SPECS) if(s.hasApplications()) return true; return false; }
    static boolean hasSystemServerTarget() { for(ModuleSpec s:SPECS) if(s.packages.contains("system_server")) return true; return false; }
    static boolean matchesApplication(String pkg,String process) {
        for(ModuleSpec s:SPECS) if(s.matches(pkg,process,false)) return true; return false;
    }
    static void dispatch(ProcessInfo process) { dispatch(SPECS,process); }
    static void dispatch(List<ModuleSpec> specs,ProcessInfo process) {
        if(process==null || process.getClassLoader()==null) return;
        for(ModuleSpec spec:specs) {
            if(!spec.matches(process.getPackageName(),process.getProcessName(),process.isSystemServer())) continue;
            synchronized(ModuleRegistry.class) { if(!ATTEMPTED.add(spec.id)) continue; }
            try {
                if(!NativeBridge.loadModuleNative(spec.id,process.getPackageName(),process.getProcessName(),process.getClassLoader(),process.isSystemServer()))
                    CandleBootstrap.logError("Native module init failed: "+spec.id,null);
            } catch(Throwable error) { CandleBootstrap.logError("Native module failed: "+spec.id,error); }
        }
    }
    static List<ModuleSpec> scanModules(File dir) {
        if(new File(dir.getParentFile(),"disabled").exists()) return Collections.emptyList();
        File[] files=dir.listFiles((parent,name)->name.endsWith(".conf"));
        if(files==null) return Collections.emptyList();
        Arrays.sort(files,(a,b)->a.getName().compareTo(b.getName()));
        List<ModuleSpec> result=new ArrayList<>();
        for(File file:files) {
            if(!Files.isRegularFile(file.toPath(),LinkOption.NOFOLLOW_LINKS) || file.length()<1 || file.length()>16384) continue;
            try(java.io.InputStream input=Files.newInputStream(file.toPath())) {
                byte[] bytes=input.readNBytes(16385);if(bytes.length>16384) continue;
                boolean ascii=true;for(byte b:bytes) if(b<=0) ascii=false;
                if(!ascii) continue;
                String id=file.getName().substring(0,file.getName().length()-5);
                if(!id.matches("[a-z][a-z0-9_]{0,63}")) continue;
                java.util.Map<String,String> fields=new java.util.HashMap<>();
                for(String line:new String(bytes,StandardCharsets.US_ASCII).split("\r?\n")) {
                    line=line.trim();if(line.isEmpty() || line.startsWith("#")) continue;
                    int split=line.indexOf('=');if(split<1) throw new IllegalArgumentException("bad descriptor line");
                    String key=line.substring(0,split).trim(),value=line.substring(split+1).trim();
                    if(!java.util.Arrays.asList("api","id","packages","processes").contains(key) || fields.put(key,value)!=null)
                        throw new IllegalArgumentException("unknown/duplicate field");
                }
                if(!"1".equals(fields.get("api")) || !id.equals(fields.get("id"))) continue;
                Set<String> packages=values(fields.get("packages")),processes=values(fields.getOrDefault("processes","*"));
                if(packages.isEmpty() || processes.isEmpty()) continue;
                boolean valid=true;
                for(String pkg:packages) if(!pkg.equals("*") && !pkg.equals("system_server") && !pkg.matches("[A-Za-z0-9_]+(\\.[A-Za-z0-9_]+)+")) valid=false;
                for(String proc:processes) if(!proc.equals("*") && !proc.matches("[A-Za-z0-9_.:]+")) valid=false;
                if(valid) result.add(new ModuleSpec(id,packages,processes));
            } catch(Throwable error) { CandleBootstrap.logError("Ignoring native module descriptor "+file.getName(),error); }
        }
        return Collections.unmodifiableList(result);
    }
    private static Set<String> values(String input) {
        Set<String> values=new HashSet<>();
        if(input!=null) for(String part:input.split(",",-1)) {
            String value=part.trim();if(value.isEmpty()) return Collections.emptySet();values.add(value);
        }
        return values;
    }
}

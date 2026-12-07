package com.candle.framework;
import java.util.Collections;
import java.util.HashSet;
import java.util.Set;
final class ModuleSpec {
    final String id;
    final Set<String> packages, processes;
    ModuleSpec(String id, Set<String> packages, Set<String> processes) {
        this.id=id;this.packages=Collections.unmodifiableSet(new HashSet<>(packages));
        this.processes=Collections.unmodifiableSet(new HashSet<>(processes));
    }
    boolean matches(String pkg,String process,boolean server) {
        if (server ? !packages.contains("system_server") : !(packages.contains("*") || packages.contains(pkg))) return false;
        return processes.contains("*") || processes.contains(process);
    }
    boolean hasApplications() { for(String pkg:packages) if(!pkg.equals("system_server")) return true; return false; }
}

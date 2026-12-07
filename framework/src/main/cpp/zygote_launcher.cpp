#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
namespace {
bool HasDescriptors() {
    if (access("/system/etc/candle/disabled", F_OK)==0) return false;
    DIR* dir=opendir("/system/etc/candle/modules");
    if (!dir) return false;
    bool found=false;
    while (auto* item=readdir(dir)) {
        size_t n=std::strlen(item->d_name);
        if (n<6 || std::strcmp(item->d_name+n-5,".conf")) continue;
        struct stat st{};
        if (!fstatat(dirfd(dir),item->d_name,&st,AT_SYMLINK_NOFOLLOW) &&
            S_ISREG(st.st_mode) && st.st_uid==0 && !(st.st_mode&0022) && st.st_size>0 && st.st_size<=16384) {
            found=true; break;
        }
    }
    closedir(dir); return found;
}
}
int main(int argc,char** argv) {
    bool zygote=false;
    for (int i=1;i<argc;++i) if (!std::strcmp(argv[i],"--zygote")) zygote=true;
    if (zygote && HasDescriptors()) {
        const char* before=getenv("LD_PRELOAD");
        std::string preload="/system/lib64/libcandlebootstrap.so";
        if (before && *before) { preload+=':'; preload+=before; }
        if (setenv("LD_PRELOAD",preload.c_str(),1) || setenv("CANDLE_ZYGOTE","1",1)) {
            std::fprintf(stderr,"CandleFramework: cannot configure preload (%s)\n",std::strerror(errno));
            unsetenv("CANDLE_ZYGOTE");
            unsetenv("LD_PRELOAD");
        }
    }
    argv[0]=const_cast<char*>("/system/bin/app_process64");
    execv(argv[0],argv);
    std::fprintf(stderr,"CandleFramework: exec app_process64 failed (%s)\n",std::strerror(errno));
    return 127;
}

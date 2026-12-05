// MinGW workarounds that exist only to keep the release a single file.
//
// The static OpenMP runtime (libgomp.a) carries objects for its OpenACC/offload
// target support, and those objects reference dlopen/dlsym/dlclose/dlerror —
// which MinGW's libdl.a does not export. Without definitions the link fails,
// and the alternative is shipping libgomp-1.dll beside the exe, which this
// project promises not to do.
//
// This app never uses OpenACC or device offload through OpenMP: ggml only uses
// plain `#pragma omp parallel for`. Reporting "no plugin available" is therefore
// the truthful answer for every one of these calls.

#ifdef __cplusplus
extern "C" {
#endif

void * dlopen(const char * file, int mode) {
    (void)file; (void)mode;
    return 0;
}

void * dlsym(void * handle, const char * name) {
    (void)handle; (void)name;
    return 0;
}

int dlclose(void * handle) {
    (void)handle;
    return -1;
}

char * dlerror(void) {
    return 0;
}

#ifdef __cplusplus
}
#endif

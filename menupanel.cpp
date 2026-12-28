// Starter UI hook: draws a panel over menus. Only for the libnba2k20_clean_opt.so you uploaded.
#include <android/log.h>
#include <cstdarg>
#include <cstdio>
#include <dlfcn.h>
#include <link.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <atomic>
#include <cstdint>

// Logs to logcat and to Download/menupanel_log.txt
static void LOG(const char* fmt, ...) {
    char line[256];
    va_list args; va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    __android_log_print(ANDROID_LOG_INFO, "menupanel", "%s", line);
    if (FILE* f = fopen("/sdcard/Download/menupanel_log.txt", "a")) {
        fprintf(f, "%s\n", line);
        fclose(f);
    }
}

// Offsets from the uploaded lib (readelf -rW / nm -D). Recheck them if the lib changes.
static const uintptr_t FN_MENU_DRAW  = 0xf3462c;   // Menu_CommonDraw
static const uintptr_t GOT_MENU_DRAW = 0x2601e38;
static const uintptr_t GOT_SWAP      = 0x26188c0;  // eglSwapBuffers

// The few GL/EGL calls we need, so no headers are required.
extern "C" {
void glEnable(unsigned); void glDisable(unsigned); unsigned char glIsEnabled(unsigned);
void glScissor(int, int, int, int); void glClear(unsigned);
void glClearColor(float, float, float, float);
void glColorMask(unsigned char, unsigned char, unsigned char, unsigned char);
void glGetIntegerv(unsigned, int*); void glGetFloatv(unsigned, float*);
void glGetBooleanv(unsigned, unsigned char*); void glBindFramebuffer(unsigned, unsigned);
unsigned eglQuerySurface(void*, void*, int, int*);
}

static long (*orig_menu_draw)(void*);
static unsigned (*orig_swap)(void*, void*);
static std::atomic<long long> last_menu_ms{0};

static long long now_ms() {
    timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static long my_menu_draw(void* process) {
    long r = orig_menu_draw(process);       // keep the original menu
    last_menu_ms = now_ms();                // tell the render side a menu is up
    return r;
}

static void rect(int x, int y, int w, int h, float r, float g, float b) {
    glScissor(x, y, w, h);
    glClearColor(r, g, b, 1.0f);
    glClear(0x4000);                        // GL_COLOR_BUFFER_BIT
}

static unsigned my_swap(void* dpy, void* surf) {
    int w = 0, h = 0;
    eglQuerySurface(dpy, surf, 0x3057, &w); // EGL_WIDTH
    eglQuerySurface(dpy, surf, 0x3056, &h); // EGL_HEIGHT
    if (w > 0 && h > 0 && now_ms() - last_menu_ms < 200) {
        int fbo, box[4]; float color[4]; unsigned char mask[4];
        unsigned char scissor = glIsEnabled(0x0C11);    // GL_SCISSOR_TEST
        glGetIntegerv(0x8CA6, &fbo);                    // draw framebuffer
        glGetIntegerv(0x0C10, box);
        glGetFloatv(0x0C22, color);
        glGetBooleanv(0x0C23, mask);

        glBindFramebuffer(0x8CA9, 0);
        glEnable(0x0C11);
        glColorMask(1, 1, 1, 1);
        // y = 0 is the bottom of the screen
        rect(w / 30, h / 12, w / 4, h / 8, 0.05f, 0.07f, 0.12f);   // panel
        rect(w / 30, h / 12, w / 160, h / 8, 0.90f, 0.10f, 0.15f); // red accent

        glBindFramebuffer(0x8CA9, fbo);
        glScissor(box[0], box[1], box[2], box[3]);
        glClearColor(color[0], color[1], color[2], color[3]);
        glColorMask(mask[0], mask[1], mask[2], mask[3]);
        if (!scissor) glDisable(0x0C11);
    }
    return orig_swap(dpy, surf);
}

static int find_lib(dl_phdr_info* info, size_t, void* out) {
    if (info->dlpi_name && strstr(info->dlpi_name, "libnba2k20_clean_opt.so")) {
        *static_cast<uintptr_t*>(out) = info->dlpi_addr;
        return 1;
    }
    return 0;
}

static bool patch(void** slot, void* hook) {
    uintptr_t page = sysconf(_SC_PAGESIZE);
    void* start = reinterpret_cast<void*>(reinterpret_cast<uintptr_t>(slot) & ~(page - 1));
    if (mprotect(start, page, PROT_READ | PROT_WRITE) != 0) return false;
    __atomic_store_n(slot, hook, __ATOMIC_SEQ_CST);
    return true;
}

static void* install(void*) {
    LOG("menupanel loaded");
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* real_swap = egl ? dlsym(egl, "eglSwapBuffers") : nullptr;
    for (int i = 0; i < 600; i++, usleep(100000)) {     // wait up to 60 s
        uintptr_t base = 0;
        dl_iterate_phdr(find_lib, &base);
        if (!base) continue;
        void** menu = reinterpret_cast<void**>(base + GOT_MENU_DRAW);
        void** swap = reinterpret_cast<void**>(base + GOT_SWAP);
        // Only patch once the slots hold exactly what we expect.
        if (*menu != reinterpret_cast<void*>(base + FN_MENU_DRAW) || *swap != real_swap) continue;
        orig_menu_draw = reinterpret_cast<long (*)(void*)>(*menu);
        orig_swap = reinterpret_cast<unsigned (*)(void*, void*)>(*swap);
        bool a = patch(menu, reinterpret_cast<void*>(my_menu_draw));
        bool b = a && patch(swap, reinterpret_cast<void*>(my_swap));
        LOG("hooks: menu=%d swap=%d", a, b);
        return nullptr;
    }
    LOG("not hooked: lib not found or slots did not match");
    return nullptr;
}

__attribute__((constructor)) static void start() {
    pthread_t t;
    if (pthread_create(&t, nullptr, install, nullptr) == 0) pthread_detach(t);
}

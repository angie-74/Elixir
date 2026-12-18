#include <jni.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>
#include <dlfcn.h>
#include <math.h>

static _Thread_local uint64_t value = 37;
static int initialized;
__attribute__((constructor)) static void start(void) {
    initialized = getpid() > 0;
    value += 5;
}

static pthread_key_t thread_key;

static void* worker(void* p) {
    if (pthread_getspecific(thread_key) || pthread_setspecific(thread_key, p)) return 0;
    for (unsigned i = 0; i < 4096; ++i) if (pthread_getspecific(thread_key) != p) return 0;
    *((uint64_t*)p) = value;
    value += 9;
    return (void*)(uintptr_t)value;
}

__attribute__((visibility("default"))) uint64_t test_threads(void) {
    uint64_t seed = 0;
    pthread_t thread;
    void* returned = 0;
    if (pthread_key_create(&thread_key, 0) || pthread_setspecific(thread_key, &value)) return 0;
    if (pthread_create(&thread, 0, worker, &seed) || pthread_join(thread, &returned)) return 0;
    if (pthread_getspecific(thread_key) != &value || pthread_key_delete(thread_key)) return 0;
    return initialized && seed == 37 && (uintptr_t)returned == 46 && value == 42;
}

__attribute__((visibility("default"))) uint64_t test_storage(void) {
    const char* folder = "/data/user/0/com.elixir.fixture/custom";
    if (mkdir(folder, 0700) != 0) return 1;
    const char* name = "/data/data/com.elixir.fixture/custom/check.txt";
    FILE* writer = fopen(name, "wb");
    if (!writer) return 2;
    fputs("arm64", writer);
    if (fclose(writer)) return 3;
    struct stat info;
    if (stat(name, &info) || info.st_size != 5 || !S_ISREG(info.st_mode)) return 4;
    if (unlink(name) || rmdir(folder)) return 5;
    return 0;
}

__attribute__((visibility("default"))) double test_mixed(double x, float y, uint64_t n) {
    void* m = dlopen("libm.so", RTLD_NOW);
    double (*f)(double) = (double(*)(double))dlsym(m, "cos");
    if (!m || !f) return -1;
    double result = f(x) + y + n;
    dlclose(m);
    return result;
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {
    JNIEnv* env = 0;
    if ((*vm)->GetEnv(vm, (void**)&env, JNI_VERSION_1_6) != JNI_OK || !env) return JNI_ERR;
    JavaVM* same = 0;
    if ((*env)->GetJavaVM(env, &same) || same != vm) return JNI_ERR;
    jstring string = (*env)->NewStringUTF(env, "ARM64");
    if (!string || (*env)->GetStringUTFLength(env, string) != 5) return JNI_ERR;
    (*env)->DeleteLocalRef(env, string);
    jclass context_type = (*env)->FindClass(env, "android/content/Context");
    jobject context = (*env)->AllocObject(env, context_type);
    jmethodID data = (*env)->GetMethodID(env, context_type, "getDir", "(Ljava/lang/String;I)Ljava/io/File;");
    jstring name = (*env)->NewStringUTF(env, "translated");
    jobject folder = (*env)->CallObjectMethod(env, context, data, name, 0);
    if (!folder) return JNI_ERR;
    jclass file_type = (*env)->FindClass(env, "java/io/File");
    jmethodID constructor = (*env)->GetMethodID(env, file_type, "<init>", "(Ljava/io/File;Ljava/lang/String;)V");
    jstring child = (*env)->NewStringUTF(env, "created/by/guest");
    jobject leaf = (*env)->NewObject(env, file_type, constructor, folder, child);
    jmethodID mkdirs = (*env)->GetMethodID(env, file_type, "mkdirs", "()Z");
    jmethodID is_dir = (*env)->GetMethodID(env, file_type, "isDirectory", "()Z");
    if (!(*env)->CallBooleanMethod(env, leaf, mkdirs)) return JNI_ERR;
    if ((*env)->CallBooleanMethod(env, leaf, mkdirs)) return JNI_ERR;
    if (!(*env)->CallBooleanMethod(env, leaf, is_dir)) return JNI_ERR;
    return JNI_VERSION_1_6;
}

__attribute__((visibility("default"))) int test_scan(void) {
    unsigned inputs[52] = {0};
    int count = sscanf("1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25 26 27 28 29 30 31 32 33 34 35 36 37 38 39 40 41 42 43 44 45 46 47 48 49 50 51 52",
                       "%u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u",
                       &inputs[0], &inputs[1], &inputs[2], &inputs[3], &inputs[4], &inputs[5],
                       &inputs[6], &inputs[7], &inputs[8], &inputs[9], &inputs[10], &inputs[11],
                       &inputs[12], &inputs[13], &inputs[14], &inputs[15], &inputs[16], &inputs[17],
                       &inputs[18], &inputs[19], &inputs[20], &inputs[21], &inputs[22], &inputs[23],
                       &inputs[24], &inputs[25], &inputs[26], &inputs[27], &inputs[28], &inputs[29],
                       &inputs[30], &inputs[31], &inputs[32], &inputs[33], &inputs[34], &inputs[35],
                       &inputs[36], &inputs[37], &inputs[38], &inputs[39], &inputs[40], &inputs[41],
                       &inputs[42], &inputs[43], &inputs[44], &inputs[45], &inputs[46], &inputs[47],
                       &inputs[48], &inputs[49], &inputs[50], &inputs[51]);
    if (count != 52) return 0;
    for (unsigned i = 0; i < 52; ++i) if (inputs[i] != i + 1) return 0;
    return 1;
}

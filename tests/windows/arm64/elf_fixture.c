#include <stdint.h>

#if defined(PROVIDER)
__thread int dep_tls = 29;
int dep_data = 17;
int dep_fn(int x) { return x + dep_data; }
#else
extern int dep_fn(int);
extern int dep_data;
extern __thread int dep_tls;
extern int host_fn(int);
extern int weak_fn(int) __attribute__((weak));

__thread int tls_value = 73;
__thread int tls_empty[31];
__thread int tls_fast __attribute__((tls_model("initial-exec"))) = 42;
int read_tls(void) { return tls_value + tls_empty[5] + tls_fast + dep_tls; }
int *dep_address = &dep_data;
int (*host_address)(int) = host_fn;
int (*weak_address)(int) = weak_fn;
volatile int value;
int call(int x) { return dep_fn(host_fn(x)) + dep_data + value; }
static int local_value = 37;
#define SLOT8 &local_value, &local_value, &local_value, &local_value, &local_value, &local_value, &local_value, &local_value
int* addresses[] = {SLOT8, SLOT8, SLOT8, SLOT8, SLOT8, SLOT8, SLOT8, SLOT8, SLOT8, SLOT8};
__attribute__((constructor(120))) static void init1(void) { value += 5; }
__attribute__((constructor(130))) static void init2(void) { value *= 2; }
__attribute__((destructor(120))) static void fini1(void) { value -= 5; }
__attribute__((destructor(130))) static void fini2(void) { value /= 2; }
#endif

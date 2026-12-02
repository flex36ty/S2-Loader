// Names of POSIX's that the console's C library hasn't, declared for Eden's code that calls them: given in build/eden-glue.
#pragma once
#ifdef __cplusplus
#include <pthread.h>
#include <sched.h>
extern "C" {
int sched_get_priority_max(int policy);
int sched_get_priority_min(int policy);
int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param *param);
int pthread_setname_np(pthread_t thread, const char *name);
}
#endif

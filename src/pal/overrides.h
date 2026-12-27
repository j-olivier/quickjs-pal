#pragma once
typedef JSPalThread pthread_t;
typedef JSPalMutex pthread_mutex_t;
typedef JSPalCond pthread_cond_t;
typedef struct pthread_attr_t
{
    size_t stackSize;
} pthread_attr_t;
#define pthread_attr_init(attribute) memset((attribute), 0, sizeof(*(attribute)))
#define pthread_attr_destroy(attribute)
#define pthread_attr_setstacksize(attribute, size) (attribute)->stackSize = (size)
#define pthread_create(thread, attribute, start, argument) jspal_thread_create(pal, (thread), (start), (argument), ((pthread_attr_t*)(attribute))!=NULL ? ((pthread_attr_t*)(attribute))->stackSize : 0)
#define pthread_join(thread, unusedReturnValue) jspal_thread_join(pal, &(thread))
#define pthread_detach(thread) jspal_thread_detach(pal, (thread))
#define pthread_mutex_init(mutex, unusedAttribute) jspal_mutex_init(pal, (mutex))
#define pthread_mutex_destroy(mutex) jspal_mutex_destroy(pal, (mutex))
#define pthread_mutex_lock(mutex) jspal_mutex_lock(pal, (mutex))
#define pthread_mutex_unlock(mutex) jspal_mutex_unlock(pal, (mutex))
#define pthread_cond_init(condition, attribute) jspal_cond_init(pal, (condition))
#define pthread_cond_destroy(condition) jspal_cond_destroy(pal, (condition))
#define pthread_cond_wait(condition, mutex) jspal_cond_wait(pal, (condition), (mutex))
#define pthread_cond_timedwait(condition, mutex, time) jspal_cond_timedwait(pal, (condition), (mutex), (time))
#define pthread_cond_signal(condition) jspal_cond_signal(pal, (condition))
#define pthread_cond_broadcast(condition) jspal_cond_broadcast(pal, (condition))
#define _Atomic

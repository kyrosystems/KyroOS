#include "waitqueue.h"
#include "scheduler.h"
#include <stddef.h>

void waitqueue_init(wait_queue_t *wq) {
  wq->head = NULL;
  spinlock_init(&wq->lock);
}

void waitqueue_add(wait_queue_t *wq, thread_t *thread) {
  uint64_t flags = spinlock_acquire_irqsave(&wq->lock);
  if (!thread->waiting_on) {
    thread->waiting_on = wq;
    thread->wait_next = wq->head;
    wq->head = thread;
  }
  thread->state = THREAD_BLOCKED;
  spinlock_release_irqrestore(&wq->lock,flags);
}

thread_t *waitqueue_remove_first(wait_queue_t *wq) {
  uint64_t flags = spinlock_acquire_irqsave(&wq->lock);
  thread_t *thread = wq->head;
  if (thread) {
    wq->head = thread->wait_next;
    thread->waiting_on = NULL;
    thread->wait_next = NULL;
  }
  spinlock_release_irqrestore(&wq->lock,flags);
  return thread;
}

void waitqueue_cancel(wait_queue_t *wq, thread_t *thread) {
  uint64_t flags = spinlock_acquire_irqsave(&wq->lock);
  thread_t **link = &wq->head;
  while (*link && *link != thread) link = &(*link)->wait_next;
  if (*link) {
    *link = thread->wait_next;
    thread->waiting_on = NULL;
    thread->wait_next = NULL;
  }
  spinlock_release_irqrestore(&wq->lock,flags);
}

void waitqueue_wakeup_one(wait_queue_t *wq) {
  thread_t *thread = waitqueue_remove_first(wq);
  if (thread) {
    thread->state = THREAD_READY;
  }
}

void waitqueue_wakeup_all(wait_queue_t *wq) {
  thread_t *thread;
  while ((thread = waitqueue_remove_first(wq)) != NULL) {
    thread->state = THREAD_READY;
  }
}

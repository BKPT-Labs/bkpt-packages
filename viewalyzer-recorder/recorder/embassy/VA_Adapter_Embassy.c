/*
 * Copyright 2025-2026 BKPT, Inc.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "VA_Internal.h"
#include <string.h>

#if VA_ENABLED && VA_RTOS_SELECT == VA_RTOS_EMBASSY
#if !VA_TRACE_TASKS || !VA_TRACE_TASK_STATES || VA_TRACE_STACK_USAGE || VA_TRACE_MUTEX_CONTENTION
#error "Embassy requires task/state tracing and does not supply stack scans or an RTOS mutex-owner hook. Use VA_EmbassyConfig.h."
#endif
/* Keep the Rust FFI discriminants checked against the C recorder vocabulary. */
_Static_assert(VA_OBJECT_TYPE_QUEUE == 0 && VA_OBJECT_TYPE_MUTEX == 1 &&
               VA_OBJECT_TYPE_COUNTING_SEM == 2 && VA_WAIT_MUTEX == 1 &&
               VA_WAIT_SEMAPHORE == 2 && VA_WAIT_QUEUE_SEND == 3 &&
               VA_WAIT_QUEUE_RECEIVE == 4 && VA_WAIT_TIMER == 13, "Embassy FFI mapping");
/* One selected thread-mode executor. Wake hooks may run from interrupts. */
static uintptr_t executor;
static void *running;
/* An IRQ can re-enqueue the dequeued task even before its begin hook. */
static uint8_t queued[VA_MAX_TASKS];
static bool ended;
static uint8_t poll_event;

static void finish_task(void *task)
{
    va_logTaskState(task, VA_TASK_DELETED);
    va_taskswitchedout(task);
    va_taskdeleted(task);
    running = NULL;
}

void va_embassy_init(uintptr_t selected, uint32_t clock_hz, uint8_t event_id,
                     VA_TimestampFn clock, uint32_t tick_hz)
{
    VA_CS_ENTER();
    if (!executor && selected) {
#if VA_TS_IS_CUSTOM
        VA_Init(clock_hz, clock, tick_hz);
#else
        (void)clock;
        (void)tick_hz;
        VA_Init(clock_hz);
#endif
        executor = selected;
        poll_event = event_id;
        VA_RegisterUserEvent(event_id, "Executor poll");
#ifdef VA_EMBASSY_SELF_WAKE_TRACE_ID
        VA_RegisterUserTrace(VA_EMBASSY_SELF_WAKE_TRACE_ID, "Poll self-wake", VA_USER_TYPE_TABLE);
        VA_RegisterUserTrace(VA_EMBASSY_IRQ_WAKE_TRACE_ID, "Poll IRQ wake", VA_USER_TYPE_TABLE);
#endif
#ifdef VA_EMBASSY_IDLE_TRACE_ID
        VA_RegisterUserTrace(VA_EMBASSY_IDLE_TRACE_ID, "Before WFE", VA_USER_TYPE_TABLE);
#endif
#ifdef VA_EMBASSY_DEADLINE_TRACE_ID
        VA_RegisterUserTrace(VA_EMBASSY_DEADLINE_TRACE_ID, "Deadline in us", VA_USER_TYPE_TABLE);
#endif
    }
    VA_CS_EXIT();
}

void va_embassy_poll(uintptr_t id, bool start)
{
    if (id != executor) return;
    if (start) {
        VA_TickOverflowCheck();
        VA_EVENT_START(poll_event);
    } else {
        VA_EVENT_END(poll_event);
    }
}

void va_embassy_new(uintptr_t id, void *task)
{
    VA_CS_ENTER();
    if (id == executor) {
        /* The slot becomes available just before Embassy's task_end callback.
           An ISR can already have respawned it during that narrow interval. */
        if (running == task) finish_task(task);
        va_taskcreated(task, "Embassy task");
        int index = _va_find_task_index(task);
        if (index >= 0) queued[index] = 0;
    }
    VA_CS_EXIT();
}

void va_embassy_rename(uintptr_t id, void *task, const char *name)
{
    if (id == executor) va_taskrenamed(task, name);
}

/* Rust metadata supplies a byte slice without a C terminator. */
void va_embassy_name(uintptr_t id, void *task, const uint8_t *name, size_t len)
{
    if (id != executor) return;
    char text[VA_MAX_TASK_NAME_LEN];
    if (len >= sizeof(text)) {
        len = sizeof(text) - 1;
        while (len && (name[len] & 0xc0) == 0x80) --len;
    }
    memcpy(text, name, len);
    text[len] = '\0';
    va_taskrenamed(task, text);
}

void va_embassy_idle(void)
{
#ifdef VA_EMBASSY_IDLE_TRACE_ID
    if (executor) VA_LogTrace(VA_EMBASSY_IDLE_TRACE_ID, 1);
#endif
}

void va_embassy_priority(uintptr_t id, void *task, uint8_t priority)
{
    if (id == executor) va_logTaskPriority(task, priority, priority, 0);
}

void va_embassy_deadline(uintptr_t id, void *task, int32_t remaining_us)
{
#ifdef VA_EMBASSY_DEADLINE_TRACE_ID
    /* The numeric sample uses its enclosing task poll for attribution. */
    if (id == executor && running == task && !__get_IPSR())
        VA_LogTrace(VA_EMBASSY_DEADLINE_TRACE_ID, remaining_us);
#else
    VA_DISCARD_3(id, task, remaining_us);
#endif
}

void va_embassy_ready(uintptr_t id, void *task)
{
    VA_CS_ENTER();
    if (id == executor) {
        int index = _va_find_task_index(task);
        if (index >= 0 && queued[index] < UINT8_MAX) ++queued[index];
        if (task != running) {
            va_logTaskState(task, VA_TASK_READY);
        }
#ifdef VA_EMBASSY_SELF_WAKE_TRACE_ID
        else if (index >= 0) {
            /* The poll continues executing. Record its re-enqueue as a point,
               independently of the READY state recorded when the poll ends. */
            uint8_t channel = __get_IPSR() ? VA_EMBASSY_IRQ_WAKE_TRACE_ID : VA_EMBASSY_SELF_WAKE_TRACE_ID;
            VA_LogTrace(channel, taskMap[index].id);
        }
#endif
    }
    VA_CS_EXIT();
}

void va_embassy_begin(uintptr_t id, void *task)
{
    VA_CS_ENTER();
    /* Embassy may poll a despawned slot to consume a stale wake. */
    int index = id == executor ? _va_find_task_index(task) : -1;
    if (index >= 0) {
        running = task;
        ended = false;
        if (queued[index]) --queued[index];
        va_taskswitchedin(task);
    }
    VA_CS_EXIT();
}

void va_embassy_end(uintptr_t id, void *task)
{
    VA_CS_ENTER();
    if (id == executor && running == task) ended = true;
    VA_CS_EXIT();
}

void va_embassy_finish(uintptr_t id, void *task)
{
    VA_CS_ENTER();
    if (id == executor && running == task) {
        int index = _va_find_task_index(task);
        if (ended) {
            finish_task(task);
        } else {
            VA_TaskState_t state = VA_TASK_BLOCKED;
            if (index >= 0 && queued[index]) state = VA_TASK_READY;
            else if (index >= 0 && taskMap[index].waitReason == VA_WAIT_TIMER) state = VA_TASK_SLEEPING;
            va_logTaskState(task, state);
            va_taskswitchedout(task);
            running = NULL;
        }
    }
    VA_CS_EXIT();
}

void va_embassy_register(void *object, const char *name, uint8_t type,
                         uint32_t capacity, uint32_t item_size)
{
    va_logQueueObjectCreateTyped(object, name, type);
    if (type == VA_OBJECT_TYPE_QUEUE)
        va_logRtosObjectInfo(object, type, capacity, item_size);
}

void va_embassy_operation(void *object, uint8_t type, bool give, uint32_t used)
{
    if (!running || __get_IPSR()) return;
    if (give) va_logQueueObjectGiveTyped(object, type);
    else va_logQueueObjectTakeTyped(object, type);
#if VA_HAS_QUEUE_DETAILS
    if (type == VA_OBJECT_TYPE_QUEUE)
        _va_logRtosOperationId(_va_find_queue_object_id(object), type, VA_EVENT_QUEUE_DETAILS,
            give ? VA_QUEUE_BACK : VA_QUEUE_RECEIVE, used, 1, running, 0);
#else
    (void)used;
#endif
}

uintptr_t va_embassy_wait(void *object, uint8_t type, uint8_t reason)
{
    if (!running || __get_IPSR()) return 0;
    va_logTaskWait(running, reason, object, type, 0);
    if (reason == VA_WAIT_TIMER) va_logSleepEnter(running);
    return (uintptr_t)running;
}

void va_embassy_resume(uintptr_t task, bool timer)
{
    if (!task) return;
    if (timer) va_logSleepExit((void *)task);
    va_clearTaskWait((void *)task);
}

#if VA_NEEDS_OBJECT_REGISTRY
VA_QueueObjectType_t va_adapter_get_queue_object_type(void *handle)
{
    (void)handle;
    return VA_OBJECT_TYPE_QUEUE; /* All Embassy operations use the typed API. */
}
#endif
#elif !VA_ENABLED && VA_RTOS_SELECT == VA_RTOS_EMBASSY
/* The Rust executor links every hook even in a recorder-disabled build. */
void va_embassy_init(uintptr_t e, uint32_t h, uint8_t i, VA_TimestampFn c, uint32_t t)
{ VA_DISCARD_3(e, h, i); VA_DISCARD_2(c, t); }
void va_embassy_poll(uintptr_t e, bool s) { VA_DISCARD_2(e, s); }
void va_embassy_new(uintptr_t e, void *t) { VA_DISCARD_2(e, t); }
void va_embassy_rename(uintptr_t e, void *t, const char *n) { VA_DISCARD_3(e, t, n); }
void va_embassy_name(uintptr_t e, void *t, const uint8_t *n, size_t l)
{ VA_DISCARD_2(e, t); VA_DISCARD_2(n, l); }
void va_embassy_idle(void) {}
void va_embassy_priority(uintptr_t e, void *t, uint8_t p) { VA_DISCARD_3(e, t, p); }
void va_embassy_deadline(uintptr_t e, void *t, int32_t d) { VA_DISCARD_3(e, t, d); }
void va_embassy_ready(uintptr_t e, void *t) { VA_DISCARD_2(e, t); }
void va_embassy_begin(uintptr_t e, void *t) { VA_DISCARD_2(e, t); }
void va_embassy_end(uintptr_t e, void *t) { VA_DISCARD_2(e, t); }
void va_embassy_finish(uintptr_t e, void *t) { VA_DISCARD_2(e, t); }
void va_embassy_register(void *o, const char *n, uint8_t k, uint32_t c, uint32_t s)
{ VA_DISCARD_3(o, n, k); VA_DISCARD_2(c, s); }
void va_embassy_operation(void *o, uint8_t k, bool g, uint32_t u)
{ VA_DISCARD_2(o, k); VA_DISCARD_2(g, u); }
uintptr_t va_embassy_wait(void *o, uint8_t k, uint8_t r) { VA_DISCARD_3(o, k, r); return 0; }
void va_embassy_resume(uintptr_t t, bool s) { VA_DISCARD_2(t, s); }
#endif

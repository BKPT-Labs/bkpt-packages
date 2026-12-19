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
#pragma once

/* Define overrides before including this profile in the project's va_config.h. */
#ifndef VA_RTOS_SELECT
#define VA_RTOS_SELECT VA_RTOS_EMBASSY
#endif
#ifndef VA_TIMESTAMP_SOURCE
#define VA_TIMESTAMP_SOURCE CUSTOM_TIMER
#endif
#ifndef VA_TRACE_DEFAULT
#define VA_TRACE_DEFAULT 0
#endif
#ifndef VA_TRACE_TASKS
#define VA_TRACE_TASKS 1
#endif
#ifndef VA_TRACE_TASK_STATES
#define VA_TRACE_TASK_STATES 1
#endif
#ifndef VA_TRACE_QUEUES
#define VA_TRACE_QUEUES 1
#endif
#ifndef VA_TRACE_QUEUE_DETAILS
#define VA_TRACE_QUEUE_DETAILS 1
#endif
#ifndef VA_TRACE_MUTEXES
#define VA_TRACE_MUTEXES 1
#endif
#ifndef VA_TRACE_SEMAPHORES
#define VA_TRACE_SEMAPHORES 1
#endif
#ifndef VA_TRACE_SLEEP
#define VA_TRACE_SLEEP 1
#endif
#ifndef VA_TRACE_USER_EVENTS
#define VA_TRACE_USER_EVENTS 1
#endif

/* Reserve two numeric user-trace channels to timestamp re-enqueues during a
   poll. Leave both undefined when the application does not reserve channels. */
#if defined(VA_EMBASSY_SELF_WAKE_TRACE_ID) || defined(VA_EMBASSY_IRQ_WAKE_TRACE_ID)
#if !defined(VA_EMBASSY_SELF_WAKE_TRACE_ID) || !defined(VA_EMBASSY_IRQ_WAKE_TRACE_ID)
#error "Reserve both Embassy poll-wake trace IDs"
#endif
#if VA_EMBASSY_SELF_WAKE_TRACE_ID < 1 || VA_EMBASSY_SELF_WAKE_TRACE_ID > 255 || \
    VA_EMBASSY_IRQ_WAKE_TRACE_ID < 1 || VA_EMBASSY_IRQ_WAKE_TRACE_ID > 255 || \
    VA_EMBASSY_SELF_WAKE_TRACE_ID == VA_EMBASSY_IRQ_WAKE_TRACE_ID
#error "Embassy poll-wake trace IDs must be distinct user-trace IDs in 1..255"
#endif
#endif

/* Optional user-value channels share the same recorder namespace. */
#ifdef VA_EMBASSY_IDLE_TRACE_ID
#if VA_EMBASSY_IDLE_TRACE_ID < 1 || VA_EMBASSY_IDLE_TRACE_ID > 255 || \
    (defined(VA_EMBASSY_SELF_WAKE_TRACE_ID) && VA_EMBASSY_IDLE_TRACE_ID == VA_EMBASSY_SELF_WAKE_TRACE_ID) || \
    (defined(VA_EMBASSY_IRQ_WAKE_TRACE_ID) && VA_EMBASSY_IDLE_TRACE_ID == VA_EMBASSY_IRQ_WAKE_TRACE_ID)
#error "Reserve a distinct Embassy idle user-trace ID in 1..255"
#endif
#endif
#ifdef VA_EMBASSY_DEADLINE_TRACE_ID
#if VA_EMBASSY_DEADLINE_TRACE_ID < 1 || VA_EMBASSY_DEADLINE_TRACE_ID > 255 || \
    (defined(VA_EMBASSY_SELF_WAKE_TRACE_ID) && VA_EMBASSY_DEADLINE_TRACE_ID == VA_EMBASSY_SELF_WAKE_TRACE_ID) || \
    (defined(VA_EMBASSY_IRQ_WAKE_TRACE_ID) && VA_EMBASSY_DEADLINE_TRACE_ID == VA_EMBASSY_IRQ_WAKE_TRACE_ID) || \
    (defined(VA_EMBASSY_IDLE_TRACE_ID) && VA_EMBASSY_DEADLINE_TRACE_ID == VA_EMBASSY_IDLE_TRACE_ID)
#error "Reserve a distinct Embassy deadline user-trace ID in 1..255"
#endif
#endif
#if defined(VA_EMBASSY_SELF_WAKE_TRACE_ID) || defined(VA_EMBASSY_IDLE_TRACE_ID) || defined(VA_EMBASSY_DEADLINE_TRACE_ID)
#ifndef VA_TRACE_USER_VALUES
#define VA_TRACE_USER_VALUES 1
#elif !VA_TRACE_USER_VALUES
#error "Embassy user-trace channels require VA_TRACE_USER_VALUES"
#endif
#endif

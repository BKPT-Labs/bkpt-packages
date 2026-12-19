// SPDX-License-Identifier: LicenseRef-BKPT-Proprietary
#![no_std]

//! Embassy thread-mode executor adapter for the C ViewAlyzer Recorder.
//! Object wrappers are for direct awaits on the selected executor.

use core::ffi::{CStr, c_char};
use core::future::{Future, poll_fn};
use core::ops::{Deref, DerefMut};
use core::pin::pin;
use core::task::Poll;
use embassy_executor::{
    ExecutorId, SpawnToken, Spawner,
    raw::{TaskRef, trace::Trace},
};
use embassy_sync::{
    blocking_mutex::raw::RawMutex,
    channel::Channel,
    mutex::{Mutex, MutexGuard},
    semaphore::{GreedySemaphore, Semaphore, SemaphoreReleaser},
};
use embassy_time::{Duration, Timer};

unsafe extern "C" {
    fn va_embassy_init(
        executor: usize,
        hz: u32,
        event: u8,
        clock: extern "C" fn() -> u32,
        tick_hz: u32,
    );
    fn va_embassy_poll(executor: usize, start: bool);
    fn va_embassy_new(executor: usize, task: usize);
    fn va_embassy_rename(executor: usize, task: usize, name: *const c_char);
    fn va_embassy_name(id: usize, task: usize, bytes: *const u8, len: usize);
    fn va_embassy_idle();
    fn va_embassy_priority(id: usize, task: usize, priority: u8);
    fn va_embassy_deadline(id: usize, task: usize, remaining_us: i32);
    fn va_embassy_ready(executor: usize, task: usize);
    fn va_embassy_begin(executor: usize, task: usize);
    fn va_embassy_finish(executor: usize, task: usize);
    fn va_embassy_end(executor: usize, task: usize);
    fn va_embassy_register(object: usize, name: *const c_char, kind: u8, capacity: u32, size: u32);
    fn va_embassy_operation(object: usize, kind: u8, give: bool, used: u32);
    fn va_embassy_wait(object: usize, kind: u8, reason: u8) -> usize;
    fn va_embassy_resume(task: usize, timer: bool);
}

/// Call in Executor::run's startup closure before spawning any tasks.
/// Reserve poll_event in the recorder's user-event namespace.
pub fn init(spawner: Spawner, core_hz: u32, poll_event: u8) {
    extern "C" fn clock() -> u32 {
        embassy_time::Instant::now().as_ticks() as u32
    }
    unsafe {
        va_embassy_init(
            spawner.executor_id().get(),
            core_hz,
            poll_event,
            clock,
            embassy_time::TICK_HZ as u32,
        )
    }
}

pub fn spawn_named<S>(spawner: Spawner, task: SpawnToken<S>, name: &'static CStr) {
    let id = task.id().get();
    let metadata = task.metadata();
    spawner.spawn(task);
    if let Ok(text) = name.to_str() {
        metadata.set_name(text);
    } else {
        unsafe { va_embassy_rename(spawner.executor_id().get(), id, name.as_ptr()) }
    }
}

struct ViewAlyzerTrace;
embassy_executor::trace_impl!(ViewAlyzerTrace);

impl Trace for ViewAlyzerTrace {
    fn poll_start(executor: ExecutorId) {
        unsafe { va_embassy_poll(executor.get(), true) }
    }
    fn executor_idle(executor: ExecutorId) {
        unsafe { va_embassy_poll(executor.get(), false) }
    }
    fn idle() {
        unsafe { va_embassy_idle() }
    }
    fn task_new(executor: ExecutorId, task: TaskRef) {
        unsafe { va_embassy_new(executor.get(), task.id().get()) }
        if let Some(name) = task.metadata().name() {
            Self::task_name_set(task, name);
        }
    }
    fn task_ready_begin(executor: ExecutorId, task: TaskRef) {
        unsafe { va_embassy_ready(executor.get(), task.id().get()) }
    }
    fn task_exec_begin(executor: ExecutorId, task: TaskRef) {
        unsafe { va_embassy_begin(executor.get(), task.id().get()) }
    }
    fn task_exec_end(executor: ExecutorId, task: TaskRef) {
        unsafe { va_embassy_finish(executor.get(), task.id().get()) }
    }
    fn task_end(executor: ExecutorId, task: TaskRef) {
        unsafe { va_embassy_end(executor.get(), task.id().get()) }
    }
    fn task_name_set(task: TaskRef, name: &'static str) {
        if let Some(executor) = task.executor_id() {
            unsafe { va_embassy_name(executor.get(), task.id().get(), name.as_ptr(), name.len()) }
        }
    }
    fn task_priority_set(task: TaskRef, priority: u8) {
        if let Some(executor) = task.executor_id() {
            unsafe { va_embassy_priority(executor.get(), task.id().get(), priority) }
        }
    }
    fn task_deadline_set(task: TaskRef, deadline: u64) {
        if let Some(executor) = task.executor_id() {
            // Embassy clears a deadline by setting it to u64::MAX.
            if deadline != u64::MAX {
                let ticks =
                    i128::from(deadline) - i128::from(embassy_time::Instant::now().as_ticks());
                let micros = ticks * 1_000_000 / i128::from(embassy_time::TICK_HZ);
                let sample = micros.clamp(i32::MIN.into(), i32::MAX.into()) as i32;
                unsafe { va_embassy_deadline(executor.get(), task.id().get(), sample) }
            }
        }
    }
}

// These values mirror VA_QueueObjectType_t and VA_WaitReason_t.
const QUEUE: u8 = 0;
const MUTEX: u8 = 1;
const SEMAPHORE: u8 = 2;
const WAIT_MUTEX: u8 = 1;
const WAIT_SEMAPHORE: u8 = 2;
const WAIT_SEND: u8 = 3;
const WAIT_RECEIVE: u8 = 4;
const WAIT_TIMER: u8 = 13;

struct Wait {
    task: usize,
    timer: bool,
}

impl Drop for Wait {
    fn drop(&mut self) {
        unsafe { va_embassy_resume(self.task, self.timer) }
    }
}

async fn observed<F: Future>(future: F, object: usize, kind: u8, reason: u8) -> F::Output {
    let mut future = pin!(future);
    let mut wait = None;
    poll_fn(|cx| match future.as_mut().poll(cx) {
        Poll::Ready(value) => Poll::Ready(value),
        Poll::Pending => {
            wait.get_or_insert_with(|| Wait {
                task: unsafe { va_embassy_wait(object, kind, reason) },
                timer: reason == WAIT_TIMER,
            });
            Poll::Pending
        }
    })
    .await
}

pub async fn sleep(duration: Duration) {
    observed(Timer::after(duration), 0, 0, WAIT_TIMER).await;
}

/// A named recorder object backed by the application's static Embassy primitive.
pub struct Traced<T: 'static>(&'static T);

impl<T> Copy for Traced<T> {}
impl<T> Clone for Traced<T> {
    fn clone(&self) -> Self {
        *self
    }
}

impl<T> Traced<T> {
    fn new(object: &'static T, name: &CStr, kind: u8, capacity: u32, size: u32) -> Self {
        let traced = Self(object);
        unsafe { va_embassy_register(traced.id(), name.as_ptr(), kind, capacity, size) }
        traced
    }

    fn id(&self) -> usize {
        core::ptr::from_ref(self.0) as usize
    }
}

impl<M: RawMutex, T, const N: usize> Traced<Channel<M, T, N>> {
    pub fn channel(object: &'static Channel<M, T, N>, name: &CStr) -> Self {
        Self::new(object, name, QUEUE, N as u32, size_of::<T>() as u32)
    }
    pub async fn send(&self, value: T) {
        observed(self.0.send(value), self.id(), QUEUE, WAIT_SEND).await;
        unsafe { va_embassy_operation(self.id(), QUEUE, true, self.0.len() as u32) }
    }
    pub async fn receive(&self) -> T {
        let value = observed(self.0.receive(), self.id(), QUEUE, WAIT_RECEIVE).await;
        unsafe { va_embassy_operation(self.id(), QUEUE, false, self.0.len() as u32) }
        value
    }
}

struct Release {
    object: usize,
    kind: u8,
}
impl Drop for Release {
    fn drop(&mut self) {
        unsafe { va_embassy_operation(self.object, self.kind, true, 0) }
    }
}

/// Field drop order releases the native guard before recording the give.
pub struct Held<G> {
    guard: G,
    _release: Release,
}
impl<G: Deref> Deref for Held<G> {
    type Target = G::Target;
    fn deref(&self) -> &Self::Target {
        &self.guard
    }
}
impl<G: DerefMut> DerefMut for Held<G> {
    fn deref_mut(&mut self) -> &mut Self::Target {
        &mut self.guard
    }
}

impl<M: RawMutex, T> Traced<Mutex<M, T>> {
    pub fn mutex(object: &'static Mutex<M, T>, name: &CStr) -> Self {
        Self::new(object, name, MUTEX, 0, 0)
    }
    pub async fn lock(&self) -> Held<MutexGuard<'_, M, T>> {
        let guard = observed(self.0.lock(), self.id(), MUTEX, WAIT_MUTEX).await;
        unsafe { va_embassy_operation(self.id(), MUTEX, false, 0) }
        Held {
            guard,
            _release: Release {
                object: self.id(),
                kind: MUTEX,
            },
        }
    }
}

impl<M: RawMutex> Traced<GreedySemaphore<M>> {
    pub fn semaphore(object: &'static GreedySemaphore<M>, name: &CStr) -> Self {
        Self::new(object, name, SEMAPHORE, 0, 0)
    }
    /// Take one permit and give it back when the returned guard is dropped.
    pub async fn acquire(&self) -> Held<SemaphoreReleaser<'_, GreedySemaphore<M>>> {
        let guard = observed(self.0.acquire(1), self.id(), SEMAPHORE, WAIT_SEMAPHORE)
            .await
            .unwrap_or_else(|never| match never {});
        unsafe { va_embassy_operation(self.id(), SEMAPHORE, false, 0) }
        Held {
            guard,
            _release: Release {
                object: self.id(),
                kind: SEMAPHORE,
            },
        }
    }
}

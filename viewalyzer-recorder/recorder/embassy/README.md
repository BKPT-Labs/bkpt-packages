# Embassy executor adapter

The adapter records one Cortex-M thread-mode executor using upstream Embassy's `raw::trace::Trace` trait and `trace_impl!`. A task switch-in/out pair brackets one poll of a future. A wake while polling leaves the task Ready at poll exit. A pending future with no queued wake becomes Blocked or Sleeping. A completed future releases its recorder identity, so a new task in the same pool slot gets a new timeline lane.

## Integration

1. Add this directory as a Cargo path dependency. Use the same upstream Embassy Git revision as the adapter for the firmware's Embassy dependencies. The adapter enables the executor's `trace` and `metadata-name` features. The final firmware must link exactly one implementation of those callbacks.
2. Compile `core/ViewAlyzer.c` and `embassy/VA_Adapter_Embassy.c` with the same project configuration, CMSIS device header and Arm ABI. Include the `core` and `embassy` directories. Use `VA_CONFIG_HEADER=va_config.h` and include `VA_EmbassyConfig.h` from that header. Select the transport and ring size there.
3. Initialize the HAL and time driver. In the thread executor's startup closure call `viewalyzer_embassy::init(spawner, core_hz, poll_event_id)` before spawning tasks. Reserve a nonzero user-event ID for the executor poll span. The default profile timestamps events with the Embassy monotonic clock across idle sleep. Its low 32 bits must be sampled at least once per wrap. If an application can stay idle for an entire wrap, arrange periodic recorder service.
4. Use `spawn_named` to assign readable task names. Ordinary spawns are also traced. Register each static resource once with `Traced::channel`, `Traced::mutex` or `Traced::semaphore` and share the returned handle. Use `viewalyzer_embassy::sleep` for timed waits.

| Source | What ViewAlyzer receives |
| --- | --- |
| Executor hooks | Task creation and completion, ready transitions, poll slices, and executor poll batches. The end of a batch marks entry into executor idle. |
| Bounded channel | FIFO send and receive, capacity, element size, observed occupancy, task attribution, and send/receive waits. |
| Async mutex | Acquire and guard release, plus the waiting task and mutex identity. |
| Greedy semaphore | Single-permit acquisition and release, plus the waiting task and semaphore identity. |
| Timer future | Sleep span and sleeping task state. Resumption includes any scheduling delay after the timer wakes the task. |

To timestamp a re-enqueue during a poll, reserve two unused numeric user-trace IDs by defining `VA_EMBASSY_SELF_WAKE_TRACE_ID` and `VA_EMBASSY_IRQ_WAKE_TRACE_ID` before including `VA_EmbassyConfig.h`. Reserve these IDs across all user traces, including registered ISR names. User events such as the executor poll span have a separate ID space. In the Event Table, **Poll self-wake** means the selected thread-mode executor's running task was re-enqueued from thread mode. **Poll IRQ wake** means it was re-enqueued from exception context. The sample value is the target task's recorder wire ID. The poll remains running until its normal end. Embassy coalesces repeated wake requests for an already queued task.

The adapter reads the default task name at creation and records explicit renames and priority changes made after the task is spawned. For a single thread-mode executor, define `VA_EMBASSY_IDLE_TRACE_ID` to mark each visit to the Cortex-M sleep instruction. Define `VA_EMBASSY_DEADLINE_TRACE_ID` to sample a running task setting its own finite deadline, in signed microseconds remaining at assignment (clamped to the 32-bit sample range). Each optional channel needs a unique numeric user-trace ID. Deadline samples measure time remaining at assignment. The idle marker records a point in time.

The resource wrappers observe real Embassy operations. A wait begins on the first pending poll, and dropping the future closes it. The recorder can represent one wait reason per task. Use these wrappers for direct awaits on the selected executor. For `join` or `select` over multiple waits, use the native primitives and rely on executor-level task tracing.

Interrupts can wake the selected executor. Interrupt executors, multicore scheduling, per-task stack watermarks, timer-driver callbacks, and unwrapped synchronization internals are outside this adapter's coverage. Time between executor polls can include interrupt service and other uninstrumented work. The host reports it as unobserved CPU time.
